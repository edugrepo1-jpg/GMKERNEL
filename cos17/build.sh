#!/usr/bin/env bash
# Build the public r8s kernel only. No COS firmware upload or device access.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
mkdir -p out/cos17-artifacts
exec > >(tee out/cos17-kernel-build.log) 2>&1

# A shallow CI checkout may not contain the immutable charging baseline.
# Fetch that exact object explicitly; growing commit history must not break CI.
BASE_COMMIT=16df24ea7b48eb426fce2ff6b751585cc81a19a4
if ! git cat-file -e "$BASE_COMMIT^{commit}" 2>/dev/null; then
    git fetch --no-tags --depth=1 origin "$BASE_COMMIT"
fi
test "$(git rev-parse "$BASE_COMMIT^{commit}")" = "$BASE_COMMIT"

test "$(git -C KernelSU-Next rev-parse HEAD)" = e5f5ec998de88b9fc43c62cff8f7ae12d3f4800a
# Upstream derives the Manager-visible version from the submodule history.
if [[ "$(git -C KernelSU-Next rev-parse --is-shallow-repository)" == true ]]; then
    git -C KernelSU-Next fetch --unshallow --tags origin
fi
python3 cos17/test-manual-hooks.py
python3 cos17/test-r8s-sweep.py
python3 cos17/verify.py source
bash build.sh -m r8s -k y -r n
python3 cos17/verify.py output

cp out/arch/arm64/boot/Image out/cos17-artifacts/Image
cp out/System.map out/cos17-artifacts/System.map
cp out/.config out/cos17-artifacts/kernel.config
cp build/out/r8s/dtb.img out/cos17-artifacts/dtb.img
cp build/out/r8s/dtbo.img out/cos17-artifacts/dtbo.img
python3 cos17/verify-r8s-sweep-dtb.py out/cos17-artifacts/dtb.img out/cos17-artifacts/kernel.config
git diff --binary 16df24ea7b48eb426fce2ff6b751585cc81a19a4 HEAD > out/cos17-artifacts/kernel-source.patch
git -C KernelSU-Next diff --binary > out/cos17-artifacts/ksu-source.patch
python3 cos17/verify.py manifest
