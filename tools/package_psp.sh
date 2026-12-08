#!/usr/bin/env bash
# Build the user-facing PSP release archive.
#
# Usage:
#   tools/package_psp.sh [version] [source-dir] [output-zip]
#
# Defaults: version from git describe, source-dir = repository root,
# output = PSP-BookReader-v<version>.zip in the repository root.
# source-dir must contain EBOOT.PBP and fonts/Inter-Regular.ttf plus
# fonts/DroidSansFallback.ttf. RELEASE_PACKAGE_README.txt is packaged
# as PSP-BookReader/README.txt.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
VERSION=${1:-$(git -C "$ROOT" describe --tags --always --dirty)}
SOURCE=${2:-$ROOT}
OUTPUT=${3:-$ROOT/PSP-BookReader-v${VERSION#v}.zip}
VERSION=${VERSION#v}

if [[ ! "$VERSION" =~ ^[A-Za-z0-9._-]+$ || ${#VERSION} -gt 64 ]]; then
  echo "Invalid version: $VERSION" >&2
  exit 1
fi

file_size() {
  stat -c%s "$1" 2>/dev/null || stat -f%z "$1"
}

validate_file() {
  local path=$1 max_bytes=$2 kind=$3 size signature
  if [[ ! -f "$path" || -L "$path" ]]; then
    echo "Missing or non-regular release file: $path" >&2
    exit 1
  fi
  size=$(file_size "$path")
  if (( size <= 0 || size > max_bytes )); then
    echo "Release file out of size bounds: $path ($size bytes)" >&2
    exit 1
  fi
  signature=$(od -An -tx1 -N4 "$path" | tr -d ' \n')
  case "$kind" in
    pbp)
      if [[ "$signature" != "00504250" ]]; then
        echo "Invalid PBP signature: $path" >&2
        exit 1
      fi
      ;;
    ttf)
      if [[ "$signature" != "00010000" && "$signature" != "74727565" &&
            "$signature" != "74797031" ]]; then
        echo "Invalid TTF signature: $path" >&2
        exit 1
      fi
      ;;
  esac
}

# Hard bounds keep a malformed release input from exhausting disk or
# producing an unbootable package. The bundled files are far below
# these limits (EBOOT ~6 MiB, Droid ~4 MiB).
validate_file "$SOURCE/EBOOT.PBP" $((16 * 1024 * 1024)) pbp
validate_file "$SOURCE/fonts/Inter-Regular.ttf" $((8 * 1024 * 1024)) ttf
validate_file "$SOURCE/fonts/DroidSansFallback.ttf" $((8 * 1024 * 1024)) ttf

TOTAL_BYTES=$(( $(file_size "$SOURCE/EBOOT.PBP") +
                $(file_size "$SOURCE/fonts/Inter-Regular.ttf") +
                $(file_size "$SOURCE/fonts/DroidSansFallback.ttf") ))
if (( TOTAL_BYTES > 32 * 1024 * 1024 )); then
  echo "Release inputs exceed total size bound: $TOTAL_BYTES bytes" >&2
  exit 1
fi

for license in \
  "$ROOT/fonts/LICENSE-Inter-OFL.txt" \
  "$ROOT/fonts/LICENSE-DroidSansFallback-Apache-2.0.txt"; do
  if [[ ! -f "$license" ]]; then
    echo "Missing required font license: $license" >&2
    exit 1
  fi
done

STAGE=$(mktemp -d)
TMP_DIR=""
cleanup() {
  rm -rf "$STAGE"
  if [[ -n "$TMP_DIR" ]]; then
    rm -rf "$TMP_DIR"
  fi
}
trap cleanup EXIT
mkdir -p "$STAGE/PSP-BookReader/fonts" "$STAGE/PSP-BookReader/books"
cp "$SOURCE/EBOOT.PBP" "$STAGE/PSP-BookReader/EBOOT.PBP"
cp "$SOURCE/fonts/Inter-Regular.ttf" "$STAGE/PSP-BookReader/fonts/Inter-Regular.ttf"
cp "$SOURCE/fonts/DroidSansFallback.ttf" "$STAGE/PSP-BookReader/fonts/DroidSansFallback.ttf"
cp "$ROOT/fonts/LICENSE-Inter-OFL.txt" "$STAGE/PSP-BookReader/fonts/LICENSE-Inter-OFL.txt"
cp "$ROOT/fonts/LICENSE-DroidSansFallback-Apache-2.0.txt" "$STAGE/PSP-BookReader/fonts/LICENSE-DroidSansFallback-Apache-2.0.txt"
cp "$ROOT/RELEASE_PACKAGE_README.txt" "$STAGE/PSP-BookReader/README.txt"

mkdir -p "$(dirname "$OUTPUT")"
OUTPUT=$(cd "$(dirname "$OUTPUT")" && pwd)/$(basename "$OUTPUT")
if [[ -d "$OUTPUT" ]]; then
  echo "Output path is a directory: $OUTPUT" >&2
  exit 1
fi
# Always build a fresh archive. Updating an existing zip with `zip -r`
# would preserve stale entries from earlier packaging runs.
TMP_DIR=$(mktemp -d "$(dirname "$OUTPUT")/.psp-package.XXXXXX")
(
  cd "$STAGE"
  zip -q -r "$TMP_DIR/package.zip" PSP-BookReader
)
mv -f "$TMP_DIR/package.zip" "$OUTPUT"

echo "Created $OUTPUT"
