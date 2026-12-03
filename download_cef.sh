#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
THIRD_PARTY_DIR="$REPO_ROOT/third_party/cef"
INCLUDE_DIR="$THIRD_PARTY_DIR/include"
LIB_DIR="$THIRD_PARTY_DIR/lib"
RESOURCES_DIR="$THIRD_PARTY_DIR/resources"
LOCALES_DIR="$THIRD_PARTY_DIR/locales"
INFO_FILE="$THIRD_PARTY_DIR/.cef_package_info"

FORCE_DOWNLOAD=0
TARGET_VERSION="${CEF_VERSION:-}"

usage() {
  cat <<'EOF'
Usage: download_cef.sh [--force] [--version <ver>]

Options:
  --force            Re-download and re-stage even if the target CEF package is already present.
  --version <ver>    Pin a specific CEF or Chromium version substring (or set CEF_VERSION env var).
  -h, --help         Show this help message.
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --force)
      FORCE_DOWNLOAD=1
      shift
      ;;
    --version)
      if [[ $# -lt 2 ]]; then
        echo "Error: --version requires an argument" >&2
        exit 1
      fi
      TARGET_VERSION="$2"
      shift 2
      ;;
    --version=*)
      TARGET_VERSION="${1#--version=}"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

LIBCEF_DLL_DIR="$THIRD_PARTY_DIR/libcef_dll"

case "$(uname -m)" in
  aarch64|arm64) PLATFORM="linuxarm64" ;;
  x86_64) PLATFORM="linux64" ;;
  *)
    echo "Unsupported architecture: $(uname -m)" >&2
    exit 1
    ;;
esac

INDEX_URL="https://cef-builds.spotifycdn.com/index.json"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

curl -fsSL "$INDEX_URL" -o "$TMP_DIR/index.json"

RESOLVED_LINE="$(python3 - "$PLATFORM" "$TMP_DIR/index.json" "$TARGET_VERSION" <<'PY'
import json
import sys

platform = sys.argv[1]
index_path = sys.argv[2]
target_version = sys.argv[3].strip()

with open(index_path, "r", encoding="utf-8") as fh:
    data = json.load(fh)

platform_entry = data.get(platform)
if not platform_entry:
    raise SystemExit(f"No builds published for platform {platform}")

allow_beta = ("beta" in target_version.lower())

for build in platform_entry.get("versions", []):
    files = build.get("files", [])
    if not allow_beta and any("_beta" in entry.get("name", "") for entry in files):
        continue
    cef_ver = str(build.get("cef_version", ""))
    chr_ver = str(build.get("chromium_version", ""))
    for entry in files:
        if entry.get("type") != "standard":
            continue
        name = entry.get("name", "")
        if target_version:
            if (target_version not in cef_ver and
                target_version not in chr_ver and
                target_version not in name):
                continue
        sha1 = entry.get("sha1", "")
        print(f"{name}\t{sha1}")
        sys.exit(0)

if target_version:
    raise SystemExit(f"No standard CEF build matching version '{target_version}' found for {platform}")
raise SystemExit(f"No stable standard distribution found for {platform}")
PY
)"

PACKAGE_NAME="${RESOLVED_LINE%%$'\t'*}"
PACKAGE_SHA1="${RESOLVED_LINE#*$'\t'}"
if [[ "$PACKAGE_SHA1" == "$PACKAGE_NAME" ]]; then
  PACKAGE_SHA1=""
fi

if [[ -z "$PACKAGE_NAME" ]]; then
  echo "Unable to determine CEF package name for $PLATFORM" >&2
  exit 1
fi

if [[ -f "$INFO_FILE" && $FORCE_DOWNLOAD -eq 0 ]]; then
  PREV_NAME="$(grep -E '^CEF_PACKAGE_NAME=' "$INFO_FILE" | cut -d= -f2- || true)"
  if [[ "$PREV_NAME" == "$PACKAGE_NAME" && -d "$INCLUDE_DIR/include" && -f "$LIB_DIR/libcef.so" && -f "$LIB_DIR/libvk_swiftshader.so" && -d "$LIBCEF_DLL_DIR" && -d "$RESOURCES_DIR" && -d "$LOCALES_DIR" ]]; then
    echo "CEF package $PACKAGE_NAME already staged, skipping download."
    exit 0
  fi
fi

PACKAGE_URL="https://cef-builds.spotifycdn.com/$PACKAGE_NAME"
PACKAGE_PATH="$TMP_DIR/$PACKAGE_NAME"

echo "Downloading $PACKAGE_NAME..."
curl -fsSL "$PACKAGE_URL" -o "$PACKAGE_PATH"

if [[ -n "$PACKAGE_SHA1" ]]; then
  if command -v sha1sum >/dev/null 2>&1; then
    ACTUAL_SHA1="$(sha1sum "$PACKAGE_PATH" | awk '{print $1}')"
  elif command -v shasum >/dev/null 2>&1; then
    ACTUAL_SHA1="$(shasum -a 1 "$PACKAGE_PATH" | awk '{print $1}')"
  else
    echo "Warning: neither sha1sum nor shasum found; skipping SHA-1 verification" >&2
    ACTUAL_SHA1="$PACKAGE_SHA1"
  fi
  if [[ "$ACTUAL_SHA1" != "$PACKAGE_SHA1" ]]; then
    echo "SHA-1 checksum mismatch for $PACKAGE_NAME: expected $PACKAGE_SHA1, got $ACTUAL_SHA1" >&2
    exit 1
  fi
  echo "Verified SHA-1: $ACTUAL_SHA1"
fi

tar -xjf "$PACKAGE_PATH" -C "$TMP_DIR" --exclude='*/Debug'

EXTRACTED_DIR="$(find "$TMP_DIR" -maxdepth 1 -type d -name 'cef_binary_*' | head -n 1)"
if [[ -z "$EXTRACTED_DIR" || ! -d "$EXTRACTED_DIR" ]]; then
  echo "CEF archive did not expand to the expected directory" >&2
  exit 1
fi

rm -rf "$INCLUDE_DIR" "$LIB_DIR" "$RESOURCES_DIR" "$LOCALES_DIR"
mkdir -p "$INCLUDE_DIR" "$LIB_DIR" "$RESOURCES_DIR" "$LOCALES_DIR"

cp -r "$EXTRACTED_DIR/include" "$INCLUDE_DIR"
for pattern in 'libcef.so*' 'libEGL.so*' 'libGLESv2.so*' 'libvk_swiftshader.so*' 'vk_swiftshader_icd.json' 'libvulkan.so*'; do
  find "$EXTRACTED_DIR/Release" -maxdepth 1 \( -type f -o -type l \) -name "$pattern" -exec cp -a {} "$LIB_DIR" \;
done

if [[ -d "$EXTRACTED_DIR/Resources" ]]; then
  cp -a "$EXTRACTED_DIR/Resources/." "$RESOURCES_DIR"
elif [[ -d "$EXTRACTED_DIR/resources" ]]; then
  cp -a "$EXTRACTED_DIR/resources/." "$RESOURCES_DIR"
elif [[ -d "$EXTRACTED_DIR/Release/resources" ]]; then
  cp -a "$EXTRACTED_DIR/Release/resources/." "$RESOURCES_DIR"
elif [[ -d "$EXTRACTED_DIR/Release/Resources" ]]; then
  cp -a "$EXTRACTED_DIR/Release/Resources/." "$RESOURCES_DIR"
else
  for resource_file in icudtl.dat chrome_*.pak resources.pak *.pak v8_context_snapshot.bin snapshot_blob.bin; do
    if [[ -f "$EXTRACTED_DIR/Release/$resource_file" ]]; then
      cp -a "$EXTRACTED_DIR/Release/$resource_file" "$RESOURCES_DIR" 2>/dev/null || true
    fi
  done
fi

if [[ -d "$EXTRACTED_DIR/Release/locales" ]]; then
  cp -a "$EXTRACTED_DIR/Release/locales/." "$LOCALES_DIR"
elif [[ -d "$EXTRACTED_DIR/locales" ]]; then
  cp -a "$EXTRACTED_DIR/locales/." "$LOCALES_DIR"
fi

if [[ ! -f "$RESOURCES_DIR/v8_context_snapshot.bin" && -f "$EXTRACTED_DIR/Release/v8_context_snapshot.bin" ]]; then
  cp -a "$EXTRACTED_DIR/Release/v8_context_snapshot.bin" "$RESOURCES_DIR"/
fi

if [[ -f "$RESOURCES_DIR/icudtl.dat" ]]; then
  cp -a "$RESOURCES_DIR/icudtl.dat" "$LIB_DIR"/
fi
for resource_file in chrome_100_percent.pak chrome_200_percent.pak resources.pak v8_context_snapshot.bin snapshot_blob.bin; do
  if [[ -f "$RESOURCES_DIR/$resource_file" ]]; then
    cp -a "$RESOURCES_DIR/$resource_file" "$LIB_DIR"/
  fi
done

rm -rf "$LIBCEF_DLL_DIR"
if [[ -d "$EXTRACTED_DIR/libcef_dll" ]]; then
  cp -a "$EXTRACTED_DIR/libcef_dll" "$LIBCEF_DLL_DIR"
else
  echo "CEF archive does not include libcef_dll, skipping wrapper sources."
fi

printf 'CEF_PACKAGE_NAME=%s\nCEF_PACKAGE_URL=%s\nCEF_PACKAGE_SHA1=%s\n' "$PACKAGE_NAME" "$PACKAGE_URL" "$PACKAGE_SHA1" > "$INFO_FILE"

echo "CEF sources staged under $INCLUDE_DIR, $LIB_DIR, $RESOURCES_DIR, $LOCALES_DIR, and $LIBCEF_DLL_DIR"
