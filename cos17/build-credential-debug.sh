#!/usr/bin/env bash
# Build diagnostic components without changing the release configuration.
set -euo pipefail
ROOT="$(git rev-parse --show-toplevel)"
BASE=ad40137081f6481eec53073d74d5663c78c2b82d
TEMP="${RUNNER_TEMP:?}/r8s-credential-debug"
SOURCE="$TEMP/source"
INPUTS="$TEMP/inputs"
EXPORT="$ROOT/out/credential-debug"
[[ ! -e "$TEMP" ]] || { echo 'Diagnostic work area already exists' >&2; exit 1; }
mkdir -p "$TEMP" "$EXPORT"
git cat-file -e "$BASE^{commit}" 2>/dev/null || git fetch --no-tags --depth=1 origin "$BASE"
git worktree add --detach "$SOURCE" "$BASE"
git -C "$SOURCE" submodule update --init --depth=1 KernelSU-Next
python3 "$ROOT/cos17/prepare-credential-debug.py" "$INPUTS" "$SOURCE" "$ROOT/cos17/credential-debug.config"
cp "$ROOT/cos17/check-credential-debug.py" "$SOURCE/cos17/"
python3 "$INPUTS/apply.py" "$SOURCE" --apply
( cd "$SOURCE"; bash cos17/build.sh > "$TEMP/build.log" 2>&1 ) || {
    tail -n 100 "$TEMP/build.log"
    exit 1
}
python3 "$ROOT/cos17/check-credential-debug.py" "$SOURCE/out/release.config" "$SOURCE/out/.config"
for name in Image System.map kernel.config dtb.img dtbo.img; do
    cp "$SOURCE/out/cos17-artifacts/$name" "$EXPORT/$name"
done
cp "$SOURCE/out/release.config" "$EXPORT/release.config"
cp "$ROOT/cos17/credential-debug.config" "$EXPORT/credential-debug.config"
printf '%s\n' "$BASE" > "$EXPORT/base-commit.txt"
printf '%s\n' "$R8S_DIAGNOSTIC_SHA256" > "$EXPORT/input-sha256.txt"
printf '%s\n' 'Diagnostic kernel only. Not a validated fix. No installer or boot image included.' > "$EXPORT/README.txt"
( cd "$EXPORT"; sha256sum Image System.map kernel.config dtb.img dtbo.img release.config credential-debug.config base-commit.txt input-sha256.txt README.txt > SHA256SUMS )
echo 'Diagnostic components compiled and verified; no device operation performed'
