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

if [[ ! "$VERSION" =~ ^[A-Za-z0-9._-]+$ ]]; then
  echo "Invalid version: $VERSION" >&2
  exit 1
fi

for required in \
  "$SOURCE/EBOOT.PBP" \
  "$SOURCE/fonts/Inter-Regular.ttf" \
  "$SOURCE/fonts/DroidSansFallback.ttf"; do
  if [[ ! -f "$required" ]]; then
    echo "Missing required release file: $required" >&2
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
mkdir -p "$STAGE/PSP-BookReader/fonts"
cp "$SOURCE/EBOOT.PBP" "$STAGE/PSP-BookReader/EBOOT.PBP"
cp "$SOURCE/fonts/Inter-Regular.ttf" "$STAGE/PSP-BookReader/fonts/Inter-Regular.ttf"
cp "$SOURCE/fonts/DroidSansFallback.ttf" "$STAGE/PSP-BookReader/fonts/DroidSansFallback.ttf"
cp "$ROOT/RELEASE_PACKAGE_README.txt" "$STAGE/PSP-BookReader/README.txt"

mkdir -p "$(dirname "$OUTPUT")"
OUTPUT=$(cd "$(dirname "$OUTPUT")" && pwd)/$(basename "$OUTPUT")
# Always build a fresh archive. Updating an existing zip with `zip -r`
# would preserve stale entries from earlier packaging runs.
TMP_DIR=$(mktemp -d "$(dirname "$OUTPUT")/.psp-package.XXXXXX")
(
  cd "$STAGE"
  zip -q -r "$TMP_DIR/package.zip" PSP-BookReader
)
mv -f "$TMP_DIR/package.zip" "$OUTPUT"

echo "Created $OUTPUT"
