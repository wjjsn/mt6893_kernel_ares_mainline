#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=$PWD/ios/out/idroid
kernel=$PWD/ios/out/ares-xnu-kernel
export TMPDIR=$PWD/ios/out/tmp
grep -Fx 'CONFIG_SERIAL_AMBA_PL011_CONSOLE=y' "$kernel/.config"
grep -F 'file /bin/ares-hw ' ios/out/initramfs.list
sed "s|^file /init .*|file /init $PWD/ios/ares-radio-qemu-init 0755 0 0|" ios/out/initramfs.list >"$out/radio-qemu.list"
"$kernel/scripts/gen_init_cpio" -t 0 "$out/radio-qemu.list" | gzip -n -1 >"$out/radio-qemu.cpio.gz"
timeout -k 3 60 qemu-system-aarch64 -machine virt,gic-version=3 -accel tcg,thread=multi \
    -cpu max,pauth=off,cntfrq=24000000 -smp 6 -m 6G -display none -monitor none -serial stdio \
    -nic none -no-reboot -kernel "$kernel/arch/arm64/boot/Image" -initrd "$out/radio-qemu.cpio.gz" \
    2>&1 | tee "$out/radio-qemu.log"
grep -q '^RADIO PASS:' "$out/radio-qemu.log"
