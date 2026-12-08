#!/usr/bin/env bash
# Integration tests for tools/package_psp.sh and the make package target.
# Uses fixture EBOOT/font files, so it runs on any host without PSPDEV.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SCRIPT="$ROOT/tools/package_psp.sh"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_failure() {
  if "$@" >"$TMP/expected-failure.log" 2>&1; then
    fail "command unexpectedly succeeded: $*"
  fi
}

pass() {
  echo "PASS: $*"
}

SRC="$TMP/source dir"
mkdir -p "$SRC/fonts"
printf 'fixture eboot\n' > "$SRC/EBOOT.PBP"
printf 'fixture inter\n' > "$SRC/fonts/Inter-Regular.ttf"
printf 'fixture droid\n' > "$SRC/fonts/DroidSansFallback.ttf"

# Absolute paths with spaces, exact manifest, and byte-for-byte contents.
OUT="$TMP/out dir/package.zip"
bash "$SCRIPT" v1.2.3 "$SRC" "$OUT"
[[ -f "$OUT" ]] || fail "archive was not created"
unzip -t "$OUT" >/dev/null
cat > "$TMP/expected-manifest" <<'EOF'
PSP-BookReader/
PSP-BookReader/README.txt
PSP-BookReader/EBOOT.PBP
PSP-BookReader/fonts/
PSP-BookReader/fonts/DroidSansFallback.ttf
PSP-BookReader/fonts/Inter-Regular.ttf
EOF
unzip -Z1 "$OUT" | sort > "$TMP/actual-manifest"
sort "$TMP/expected-manifest" > "$TMP/expected-manifest.sorted"
cmp "$TMP/expected-manifest.sorted" "$TMP/actual-manifest" || fail "archive manifest differs"
mkdir "$TMP/extracted"
unzip -q "$OUT" -d "$TMP/extracted"
cmp "$SRC/EBOOT.PBP" "$TMP/extracted/PSP-BookReader/EBOOT.PBP"
cmp "$SRC/fonts/Inter-Regular.ttf" "$TMP/extracted/PSP-BookReader/fonts/Inter-Regular.ttf"
cmp "$SRC/fonts/DroidSansFallback.ttf" "$TMP/extracted/PSP-BookReader/fonts/DroidSansFallback.ttf"
cmp "$ROOT/RELEASE_PACKAGE_README.txt" "$TMP/extracted/PSP-BookReader/README.txt"
pass "absolute paths, spaces, exact manifest, and packaged bytes"

# Re-running packaging must replace, not update, an existing archive.
mkdir -p "$TMP/stale/PSP-BookReader"
printf 'stale\n' > "$TMP/stale/PSP-BookReader/stale.txt"
(cd "$TMP/stale" && zip -q "$OUT" PSP-BookReader/stale.txt)
bash "$SCRIPT" v1.2.3 "$SRC" "$OUT"
if unzip -Z1 "$OUT" | grep -Fxq 'PSP-BookReader/stale.txt'; then
  fail "stale archive entry survived repackaging"
fi
pass "repackaging removes stale entries"

# Relative paths and invocation from outside the repository.
(cd "$TMP" && bash "$SCRIPT" v2.0.0 "source dir" "out dir/relative.zip")
[[ -f "$TMP/out dir/relative.zip" ]] || fail "relative output path failed"
pass "relative paths from outside the repository"

# Missing required files fail without producing an archive.
for required in EBOOT.PBP fonts/Inter-Regular.ttf fonts/DroidSansFallback.ttf; do
  rm -rf "$TMP/missing"
  cp -R "$SRC" "$TMP/missing"
  rm "$TMP/missing/$required"
  expect_failure bash "$SCRIPT" 1.0.0 "$TMP/missing" "$TMP/missing.zip"
  [[ ! -e "$TMP/missing.zip" ]] || fail "missing $required produced an archive"
done
pass "missing required files fail cleanly"

# Unsafe versions are rejected before any output is written.
for version in 'bad version' '../escape' 'v1.2.3";printf INJECTED;#'; do
  expect_failure bash "$SCRIPT" "$version" "$SRC" "$TMP/invalid.zip"
  [[ ! -e "$TMP/invalid.zip" ]] || fail "invalid version produced an archive"
done
pass "invalid versions are rejected"

# An unwritable output parent fails instead of reporting success.
printf 'not a directory\n' > "$TMP/not-a-dir"
expect_failure bash "$SCRIPT" 1.0.0 "$SRC" "$TMP/not-a-dir/out.zip"
pass "output write failure is reported"

# Default version comes from git describe and the default archive name
# is PSP-BookReader-v<version>.zip.
GITROOT="$TMP/git repo"
mkdir -p "$GITROOT/tools" "$GITROOT/fonts"
cp "$SCRIPT" "$GITROOT/tools/package_psp.sh"
cp "$ROOT/RELEASE_PACKAGE_README.txt" "$GITROOT/RELEASE_PACKAGE_README.txt"
cp "$SRC/EBOOT.PBP" "$GITROOT/EBOOT.PBP"
cp "$SRC/fonts/Inter-Regular.ttf" "$SRC/fonts/DroidSansFallback.ttf" "$GITROOT/fonts/"
git -C "$GITROOT" init -q
git -C "$GITROOT" config user.email 'package-test@example.invalid'
git -C "$GITROOT" config user.name 'Package Test'
git -C "$GITROOT" add .
git -C "$GITROOT" commit -qm init
git -C "$GITROOT" tag v3.0.0
bash "$GITROOT/tools/package_psp.sh"
[[ -f "$GITROOT/PSP-BookReader-v3.0.0.zip" ]] || fail "git describe default naming failed"
pass "default git describe version and archive name"

# The public make target works against a fixture source and cannot be
# shell-injected through PACKAGE_VERSION.
MAKEROOT="$TMP/make root"
mkdir -p "$MAKEROOT/tools" "$MAKEROOT/fonts"
cp "$ROOT/Makefile" "$MAKEROOT/Makefile"
cp "$SCRIPT" "$MAKEROOT/tools/package_psp.sh"
cp "$ROOT/RELEASE_PACKAGE_README.txt" "$MAKEROOT/RELEASE_PACKAGE_README.txt"
cp "$SRC/EBOOT.PBP" "$MAKEROOT/EBOOT.PBP"
cp "$SRC/fonts/Inter-Regular.ttf" "$SRC/fonts/DroidSansFallback.ttf" "$MAKEROOT/fonts/"
make -s -C "$MAKEROOT" package PACKAGE_VERSION=v4.0.0 PACKAGE_OUTPUT="$TMP/make package.zip"
[[ -f "$TMP/make package.zip" ]] || fail "make package target failed"
expect_failure make -s -C "$MAKEROOT" package \
  'PACKAGE_VERSION=v4.0.0";touch pwned;#' PACKAGE_OUTPUT="$TMP/injected.zip"
[[ ! -e "$MAKEROOT/pwned" ]] || fail "PACKAGE_VERSION shell injection executed"
[[ ! -e "$TMP/injected.zip" ]] || fail "injected version produced an archive"
pass "make package target and version-injection rejection"

echo "All packaging tests passed"
