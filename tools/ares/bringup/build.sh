#!/usr/bin/env bash
set -euo pipefail

workspace=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
out="$workspace/out/ares"
src="$workspace/linux-7.3.3-chopin"
cross=${CROSS_COMPILE:-"$out/toolchain/root/usr/bin/aarch64-linux-gnu-"}
busybox=${BUSYBOX:-"$out/busybox/busybox"}
stock=${STOCK_BOOT:-"$out/device/boot_a.img"}
runtime=${RUNTIME_FDT:-"$out/device/runtime.dtb"}
export TMPDIR="$out/tmp"
mkdir -p "$TMPDIR" "$out/kernel"

for input in "$busybox" "$stock" "$runtime"; do
    if [[ ! -s "$input" ]]; then
        echo "Missing build input: $input" >&2
        exit 1
    fi
done
if ! file -b "$busybox" | grep -Eiq 'ARM aarch64.*statically linked'; then
    echo "BUSYBOX must be a statically linked AArch64 executable: $busybox" >&2
    exit 1
fi

make -C "$src" O="$out/kernel" ARCH=arm64 CROSS_COMPILE="$cross" ares_defconfig
make -C "$src" O="$out/kernel" ARCH=arm64 CROSS_COMPILE="$cross" -j"${JOBS:-$(nproc)}" Image

cat > "$out/initramfs.list" <<EOF
dir /bin 0755 0 0
dir /dev 0755 0 0
dir /proc 0755 0 0
dir /sys 0755 0 0
dir /tmp 1777 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/null 0666 0 0 c 1 3
file /bin/busybox $busybox 0755 0 0
file /init $workspace/bringup/init 0755 0 0
EOF
"$out/kernel/scripts/gen_init_cpio" -t 0 "$out/initramfs.list" | gzip -n -9 > "$out/initramfs.cpio.gz"

python3 "$workspace/bringup/pack-boot.py" \
    --stock "$stock" --runtime-fdt "$runtime" \
    --image "$out/kernel/arch/arm64/boot/Image" \
    --ramdisk "$out/initramfs.cpio.gz" --output "$out/boot-ares-min.img"
(
    cd "$out"
    sha256sum boot-ares-min.img > boot-ares-min.img.sha256
)
