#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STAGE_DIR="$REPO_ROOT/third_party/soundfonts"
TARGET_SF2="$STAGE_DIR/TimGM6mb.sf2"
LICENSE_OUT="$STAGE_DIR/TimGM6mb.COPYING"
INFO_FILE="$STAGE_DIR/.soundfont_info"

ARCHIVE_NAME="timgm6mb-soundfont_1.3.orig.tar.gz"
ARCHIVE_SHA256="af8f3a00e416dfb262bcaa904a1c84df04a51b72bbc1313aed012bc754bdf99b"
SF2_SHA256="c5378b62028c920cb11e4803327983fee2f2cdff5dc89c708e39da417e51c854"

PRIMARY_URL="https://deb.debian.org/debian/pool/main/t/timgm6mb-soundfont/$ARCHIVE_NAME"
FALLBACK_URL="https://snapshot.debian.org/archive/debian/20230101T000000Z/pool/main/t/timgm6mb-soundfont/$ARCHIVE_NAME"

sha256_check() {
  local file="$1"
  local expected="$2"
  local actual=""
  if command -v sha256sum >/dev/null 2>&1; then
    actual="$(sha256sum "$file" | awk '{print $1}')"
  elif command -v shasum >/dev/null 2>&1; then
    actual="$(shasum -a 256 "$file" | awk '{print $1}')"
  else
    echo "Error: neither sha256sum nor shasum is available." >&2
    return 1
  fi
  if [[ "$actual" != "$expected" ]]; then
    echo "SHA-256 mismatch for $file: expected $expected, got $actual" >&2
    return 1
  fi
  return 0
}

FORCE_DOWNLOAD=0
if [[ "${1:-}" == "--force" ]]; then
  FORCE_DOWNLOAD=1
fi

if [[ $FORCE_DOWNLOAD -eq 0 && -f "$TARGET_SF2" && -f "$INFO_FILE" ]]; then
  if sha256_check "$TARGET_SF2" "$SF2_SHA256" 2>/dev/null; then
    echo "TimGM6mb.sf2 already staged and verified (use --force to refresh)."
    exit 0
  fi
fi

# Select temporary workspace safely (enforce /Volumes/S8T/tmp on macOS)
if [[ "$(uname -s)" == "Darwin" ]]; then
  if mount | grep -Fq ' on /Volumes/S8T ('; then
    BASE_TMP="/Volumes/S8T/tmp"
  elif mount | grep -Fq ' on /Volumes/PRO-BLADE ('; then
    BASE_TMP="/Volumes/PRO-BLADE/tmp"
  else
    echo "Error: neither /Volumes/S8T nor /Volumes/PRO-BLADE is mounted on macOS." >&2
    exit 1
  fi
  mkdir -p "$BASE_TMP"
  TMP_DIR="$(mktemp -d "$BASE_TMP/ck-soundfont.XXXXXXXX")"
else
  BASE_TMP="${TMPDIR:-/var/tmp}"
  mkdir -p "$BASE_TMP"
  TMP_DIR="$(mktemp -d "$BASE_TMP/ck-soundfont.XXXXXXXX")"
fi
export TMPDIR="$TMP_DIR"
trap 'rm -rf "$TMP_DIR"' EXIT

ARCHIVE_PATH="$TMP_DIR/$ARCHIVE_NAME"
echo "Downloading $ARCHIVE_NAME..."
if ! curl -fsSL "$PRIMARY_URL" -o "$ARCHIVE_PATH"; then
  echo "Primary mirror failed, trying Debian snapshot archive..." >&2
  curl -fsSL "$FALLBACK_URL" -o "$ARCHIVE_PATH"
fi

sha256_check "$ARCHIVE_PATH" "$ARCHIVE_SHA256"

tar -xzf "$ARCHIVE_PATH" -C "$TMP_DIR"
EXTRACTED_SF2="$TMP_DIR/timgm6mb-soundfont_1.3/TimGM6mb.sf2"
if [[ ! -f "$EXTRACTED_SF2" ]]; then
  echo "Error: TimGM6mb.sf2 not found inside $ARCHIVE_NAME" >&2
  exit 1
fi

sha256_check "$EXTRACTED_SF2" "$SF2_SHA256"

mkdir -p "$STAGE_DIR"
cp "$EXTRACTED_SF2" "$TARGET_SF2.tmp"
mv "$TARGET_SF2.tmp" "$TARGET_SF2"

cat >"$LICENSE_OUT" <<'EOF'
TimGM6mb.sf2 — General MIDI SoundFont (v1.3)
Copyright (C) 2004 Tim Brechbill
License: GNU General Public License, version 2 (GPL-2.0)
Upstream source: Debian timgm6mb-soundfont_1.3.orig.tar.gz
See the root LICENSE file in ck-core-apps for the full GPL-2.0 text.
EOF

cat >"$INFO_FILE" <<EOF
name=TimGM6mb.sf2
version=1.3
license=GPL-2.0
archive=$ARCHIVE_NAME
archive_sha256=$ARCHIVE_SHA256
sf2_sha256=$SF2_SHA256
staged_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)
EOF

echo "Staged verified TimGM6mb.sf2 at $TARGET_SF2"
