#!/bin/sh

set -eu

script_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output_path=${1:-"$script_root/dist/PSP-BookReader-Go.zip"}

if [ ! -f "$script_root/EBOOT.PBP" ]; then
  echo "package error: EBOOT.PBP is missing; run make with PSPdev first" >&2
  exit 1
fi
if [ ! -f "$script_root/fonts/Inter-Regular.ttf" ] ||
   [ ! -f "$script_root/fonts/DroidSansFallback.ttf" ]; then
  echo "package error: required font assets are missing" >&2
  exit 1
fi

mkdir -p "$(dirname -- "$output_path")"
temporary_root=$(mktemp -d "${TMPDIR:-/tmp}/pspepub-package.XXXXXX")
trap 'rm -rf "$temporary_root"' EXIT HUP INT TERM

package_root="$temporary_root/PSP-BookReader"
mkdir -p "$package_root/fonts" "$package_root/books"
cp "$script_root/EBOOT.PBP" "$package_root/EBOOT.PBP"
cp "$script_root/fonts/Inter-Regular.ttf" "$package_root/fonts/Inter-Regular.ttf"
cp "$script_root/fonts/DroidSansFallback.ttf" \
  "$package_root/fonts/DroidSansFallback.ttf"
if [ -f "$script_root/ICON0.PNG" ]; then
  cp "$script_root/ICON0.PNG" "$package_root/ICON0.PNG"
fi
if [ -f "$script_root/RELEASE_PACKAGE_README.txt" ]; then
  cp "$script_root/RELEASE_PACKAGE_README.txt" \
    "$package_root/RELEASE_PACKAGE_README.txt"
fi

archive_path="$temporary_root/PSP-BookReader-Go.zip"
(cd "$temporary_root" && zip -qr "$archive_path" PSP-BookReader)
mv "$archive_path" "$output_path"
echo "created $output_path"
