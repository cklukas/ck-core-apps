#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
THIRD_PARTY_DIR="${CEF_STAGE_DIR:-$REPO_ROOT/third_party/cef}"
INCLUDE_DIR="$THIRD_PARTY_DIR/include"
LIB_DIR="$THIRD_PARTY_DIR/lib"
RESOURCES_DIR="$THIRD_PARTY_DIR/resources"
LOCALES_DIR="$THIRD_PARTY_DIR/locales"
INFO_FILE="$THIRD_PARTY_DIR/.cef_package_info"

FORCE_DOWNLOAD=0
DRY_RUN=0
TARGET_VERSION="${CEF_VERSION:-}"

usage() {
  cat <<'EOF'
Usage: download_cef.sh [--force] [--version <ver>] [--dry-run]

Options:
  --force            Re-download and re-stage even if the target CEF package is already present.
  --version <ver>    Pin a specific CEF or Chromium version substring (or set CEF_VERSION env var).
  --dry-run          Resolve and print the selected CEF package without downloading or staging it.
  -h, --help         Show this help message.
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --force)
      FORCE_DOWNLOAD=1
      shift
      ;;
    --dry-run)
      DRY_RUN=1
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

if [[ -n "${CEF_PLATFORM:-}" ]]; then
  PLATFORM="$CEF_PLATFORM"
else
  case "$(uname -m)" in
    aarch64|arm64) PLATFORM="linuxarm64" ;;
    x86_64) PLATFORM="linux64" ;;
    *)
      echo "Unsupported architecture: $(uname -m)" >&2
      exit 1
      ;;
  esac
fi

INDEX_URL="https://cef-builds.spotifycdn.com/index.json"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if [[ -n "${CEF_INDEX_FILE:-}" ]]; then
  INDEX_PATH="$CEF_INDEX_FILE"
else
  INDEX_PATH="$TMP_DIR/index.json"
  curl -fsSL "$INDEX_URL" -o "$INDEX_PATH"
fi

RESOLVED_LINE="$(python3 - "$PLATFORM" "$INDEX_PATH" "$TARGET_VERSION" <<'PY'
import json
import re
import sys

platform = sys.argv[1]
index_path = sys.argv[2]
target_version = sys.argv[3].strip()

with open(index_path, "r", encoding="utf-8") as fh:
    data = json.load(fh)

platform_entry = data.get(platform)
if not platform_entry:
    raise SystemExit(f"No builds published for platform {platform}")

def parse_version_tuple(raw):
    m = re.match(r"^(\d+(?:\.\d+)*)", str(raw or "").strip())
    if not m:
        return ()
    return tuple(int(part) for part in m.group(1).split("."))

def extract_chromium_tuple(chr_ver, cef_ver, name):
    key = parse_version_tuple(chr_ver)
    if key:
        return key
    for text in (cef_ver, name):
        m = re.search(r"chromium-(\d+(?:\.\d+)*)", text)
        if m:
            return tuple(int(part) for part in m.group(1).split("."))
    return ()

allow_beta = ("beta" in target_version.lower())
target_is_numeric = bool(re.fullmatch(r"\d+(?:\.\d+)*", target_version))
target_tuple = parse_version_tuple(target_version) if target_is_numeric else ()
candidates = []

for idx, build in enumerate(platform_entry.get("versions") or []):
    files = build.get("files") or []
    channel = str(build.get("channel") or "").strip().lower()
    is_beta = (channel == "beta") or any("_beta" in str(entry.get("name") or "") for entry in files)
    if not allow_beta:
        if is_beta or (channel and channel != "stable"):
            continue
    cef_ver = str(build.get("cef_version") or "")
    chr_ver = str(build.get("chromium_version") or "")
    cef_key = parse_version_tuple(cef_ver)
    for entry in files:
        if entry.get("type") != "standard":
            continue
        name = str(entry.get("name") or "")
        if not name:
            continue
        chr_key = extract_chromium_tuple(chr_ver, cef_ver, name)
        if target_version:
            if target_is_numeric:
                n = len(target_tuple)
                if cef_key[:n] != target_tuple and chr_key[:n] != target_tuple:
                    continue
            else:
                if (target_version not in cef_ver and
                    target_version not in chr_ver and
                    target_version not in name and
                    target_version.lower() != channel):
                    continue
        sha1 = str(entry.get("sha1") or "")
        # Prefer highest semantic Chromium version, then CEF version, then
        # earliest index entry (most recently published build) on ties.
        candidates.append((chr_key, cef_key, -idx, name, sha1))

if candidates:
    candidates.sort(reverse=True)
    _, _, _, name, sha1 = candidates[0]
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

if [[ $DRY_RUN -eq 1 ]]; then
  printf '%s\t%s\n' "$PACKAGE_NAME" "$PACKAGE_SHA1"
  exit 0
fi

if [[ -f "$INFO_FILE" && $FORCE_DOWNLOAD -eq 0 ]]; then
  PREV_NAME="$(grep -E '^CEF_PACKAGE_NAME=' "$INFO_FILE" | cut -d= -f2- || true)"
  if [[ "$PREV_NAME" == "$PACKAGE_NAME" && -d "$INCLUDE_DIR/include" && -f "$LIB_DIR/libcef.so" && -f "$LIB_DIR/libvk_swiftshader.so" && -d "$LIBCEF_DLL_DIR" && -d "$RESOURCES_DIR" && -d "$LOCALES_DIR" ]]; then
    echo "CEF package $PACKAGE_NAME already staged, skipping download."
    exit 0
  fi
fi

BASE_URL="${CEF_BASE_URL:-https://cef-builds.spotifycdn.com}"
BASE_URL="${BASE_URL%/}"
PACKAGE_URL="$BASE_URL/$PACKAGE_NAME"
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

case "$PACKAGE_NAME" in
  *.tar.xz)       tar -xJf "$PACKAGE_PATH" -C "$TMP_DIR" --exclude='*/Debug' ;;
  *.tar.bz2)      tar -xjf "$PACKAGE_PATH" -C "$TMP_DIR" --exclude='*/Debug' ;;
  *.tar.gz|*.tgz) tar -xzf "$PACKAGE_PATH" -C "$TMP_DIR" --exclude='*/Debug' ;;
  *)              tar -xf  "$PACKAGE_PATH" -C "$TMP_DIR" --exclude='*/Debug' ;;
esac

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
