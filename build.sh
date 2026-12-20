#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: ./build.sh [options]

Options:
  -m, --model MODEL          Device codename (default: x1slte)
  -o, --output FILE          Recovery ZIP path
  -j, --jobs N               Parallel build jobs (default: nproc)
  -k, --ksu                  Include KernelSU (sKernelSU, cloned into KernelSU/)
  --no-zip                   Build boot.img/dtbo.img without creating the ZIP
  -h, --help                 Show this help
EOF
}

die() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

ROOT=$(cd -- "$(dirname -- "$0")" && pwd)
MODEL=x1slte
ZIP=
JOBS=$(nproc)
KSU=0
KSU_REPO=https://github.com/doubledashdot/sKernelSU.git

while (($#)); do
    case "$1" in
        -m|--model)
            (($# >= 2)) || die "$1 requires a value"
            MODEL=$2
            shift 2
            ;;
        -o|--output)
            (($# >= 2)) || die "$1 requires a value"
            ZIP=$2
            shift 2
            ;;
        -j|--jobs)
            (($# >= 2)) || die "$1 requires a value"
            JOBS=$2
            shift 2
            ;;
        -k|--ksu)
            KSU=1
            shift
            ;;
        --no-zip)
            ZIP=-
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            exit 1
            ;;
    esac
done

[[ $JOBS =~ ^[1-9][0-9]*$ ]] || die "jobs must be a positive integer"
[[ -x $ROOT/toolchain/mkbootimg ]] ||
    die "mkbootimg not found: $ROOT/toolchain/mkbootimg"
[[ -x $ROOT/toolchain/mkdtimg ]] ||
    die "mkdtimg not found: $ROOT/toolchain/mkdtimg"
[[ -d $ROOT/build/ramdisk ]] ||
    die "ramdisk not found: $ROOT/build/ramdisk"

MANIFEST=$ROOT/scripts/sleepyhead/exynos990-devices.json
read -r DTB BOARD <<EOF
$(python3 - "$MANIFEST" "$MODEL" <<'PY'
import json
import sys

manifest, model = sys.argv[1:]
with open(manifest, encoding="utf-8") as stream:
    devices = json.load(stream)
try:
    device = devices[model]
except KeyError:
    raise SystemExit(f"unknown model: {model}")
print(device["dtb"], device["boot_board"])
PY
)
EOF

MODEL_CONFIG=$ROOT/arch/arm64/configs/$MODEL.config
[[ -f $MODEL_CONFIG ]] || die "model config not found: $MODEL_CONFIG"
DTBO_CONFIG=$ROOT/build/dtconfigs/$MODEL.cfg
[[ -f $DTBO_CONFIG ]] || die "DTBO config not found: $DTBO_CONFIG"
mapfile -t DTBO_FILES < <(awk '/^[^[:space:]#].*\.dtbo(\r)?$/ { sub(/\r$/, "", $1); print $1 }' "$DTBO_CONFIG")
DTBO_TARGETS=()
for dtbo in "${DTBO_FILES[@]}"; do
    DTBO_TARGETS+=("samsung/$dtbo")
done

KERNEL_OUT=$ROOT/out
BUILD_DIR=$ROOT/build/out/$MODEL
IMAGE=$BUILD_DIR/Image
DTB_PATH=$BUILD_DIR/$DTB
DTB_IMAGE=$BUILD_DIR/dtb.img
DTBO_IMAGE=$BUILD_DIR/dtbo.img
RAMDISK=$KERNEL_OUT/ramdisk.cpio.gz
BOOT=$BUILD_DIR/boot.img
PAIR_DIR=$KERNEL_OUT/pairs/$MODEL
if [[ -z $ZIP ]]; then
    ZIP=$BUILD_DIR/Sleepyhead-Exynos990-$MODEL.zip
fi

MKBOOTIMG=$ROOT/toolchain/mkbootimg
MKDTIMG=$ROOT/toolchain/mkdtimg
if [[ ! -v CROSS_COMPILE || -z $CROSS_COMPILE ]]; then
    CROSS_COMPILE=aarch64-linux-gnu-
fi
make_args=(make -C "$ROOT" O="$KERNEL_OUT" ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE")

printf 'Building %s (%s)\n' "$MODEL" "$DTB"
"${make_args[@]}" exynos9830_defconfig
"$ROOT/scripts/kconfig/merge_config.sh" -m -O "$KERNEL_OUT" \
    "$KERNEL_OUT/.config" "$MODEL_CONFIG"
if ((KSU)); then
    [[ -d $ROOT/KernelSU/kernel ]] ||
        git clone --depth 1 -b master "$KSU_REPO" "$ROOT/KernelSU" ||
        die "failed to clone $KSU_REPO"
    ln -sfn ../KernelSU/kernel "$ROOT/drivers/kernelsu"
    "$ROOT/scripts/config" --file "$KERNEL_OUT/.config" --enable KSU
else
    # KSU defaults to y once the link exists: keep it out unless asked
    "$ROOT/scripts/config" --file "$KERNEL_OUT/.config" --disable KSU
fi
# Android userspace is supplied by the stock ramdisk below.
"$ROOT/scripts/config" --file "$KERNEL_OUT/.config" --set-str INITRAMFS_SOURCE ""
"${make_args[@]}" olddefconfig
"${make_args[@]}" -j"$JOBS" Image "exynos/$DTB" "${DTBO_TARGETS[@]}"

install -Dm644 "$KERNEL_OUT/arch/arm64/boot/Image" "$IMAGE"
install -Dm644 "$KERNEL_OUT/arch/arm64/boot/dts/exynos/$DTB" "$DTB_PATH"

{
    printf '%s\n' "$DTB"
    printf '  custom0=0x00000000\n'
    printf '  custom1=0xffffffff\n'
} > "$KERNEL_OUT/dtb.cfg"
"$MKDTIMG" cfg_create "$DTB_IMAGE" "$KERNEL_OUT/dtb.cfg" \
    -d "$KERNEL_OUT/arch/arm64/boot/dts/exynos"
DTBO_BUILD_DIR=$KERNEL_OUT/arch/arm64/boot/dts/samsung
"$MKDTIMG" cfg_create "$DTBO_IMAGE" "$DTBO_CONFIG" \
    -d "$DTBO_BUILD_DIR"


RAMDISK_ROOT=$KERNEL_OUT/ramdisk
rm -rf "$RAMDISK_ROOT"
mkdir -p "$RAMDISK_ROOT"
cp -a "$ROOT/build/ramdisk/." "$RAMDISK_ROOT/"
# Git keeps no empty directories, so a fresh clone has no mount points in
# build/ramdisk/. Without them first-stage init cannot mount /proc, /sys, /mnt
# or /debug_ramdisk, exits, and the kernel panics ("Attempted to kill init").
mkdir -p "$RAMDISK_ROOT"/{debug_ramdisk,dev,metadata,mnt,proc,second_stage_resources,sys,system}
if [[ -f $RAMDISK_ROOT/fstab.exynos990 ]]; then
    # Do not format or repair partitions during early mainline bring-up.
    sed -i -e 's/,formattable//g' -e 's/,check\(,\|$\)/\1/g' \
        "$RAMDISK_ROOT/fstab.exynos990"
fi
(cd "$RAMDISK_ROOT" && find . -mindepth 1 -print0 | LC_ALL=C sort -z |
    cpio --null --reproducible -o -H newc -R 0:0 | gzip -n) > "$RAMDISK"

CMDLINE='androidboot.hardware=exynos990 androidboot.boot_devices=13100000.ufs loop.max_part=7 ignore_loglevel'
if [[ $MODEL == x1slte || $MODEL == y2slte || $MODEL == z3s ]]; then
    CMDLINE+=' initcall_debug log_buf_len=2M'
fi

"$MKBOOTIMG" \
    --base 0x10000000 \
    --board "$BOARD" \
    --cmdline "$CMDLINE" \
    --dtb "$DTB_IMAGE" \
    --dtb_offset 0x00000000 \
    --hashtype sha1 \
    --header_version 2 \
    --kernel "$IMAGE" \
    --kernel_offset 0x00008000 \
    --os_patch_level 2026-05 \
    --os_version 16.0.0 \
    --pagesize 2048 \
    --ramdisk "$RAMDISK" \
    --ramdisk_offset 0x01000000 \
    --second_offset 0xF0000000 \
    --tags_offset 0x00000100 \
    -o "$BOOT"

printf 'Image: %s\nDTB: %s\nDTBO: %s\nBoot: %s\n' \
    "$IMAGE" "$DTB_PATH" "$DTBO_IMAGE" "$BOOT"

if [[ $ZIP != - ]]; then
    rm -rf "$PAIR_DIR"
    mkdir -p "$PAIR_DIR"
    install -m644 "$BOOT" "$PAIR_DIR/boot.img"
    install -m644 "$DTBO_IMAGE" "$PAIR_DIR/dtbo.img"
    mkdir -p "$(dirname -- "$ZIP")"
    rm -f "$ZIP"
    python3 "$ROOT/scripts/sleepyhead/build-kernel-zip.py" \
        --model "$MODEL" "$KERNEL_OUT/pairs" "$IMAGE" "$ZIP"
    printf 'ZIP: %s\n' "$ZIP"
fi
