#!/usr/bin/env bash
set -euo pipefail

workspace=$(cd "$(dirname "$0")/.." && pwd)
source=$workspace/linux-7.3.3-chopin
xnulinux=$workspace/ios/xnulinux
build=$workspace/ios/out/ares-xnu-kernel
cross=${CROSS_COMPILE:-$workspace/out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-}
export TMPDIR=$workspace/ios/out/tmp
mkdir -p "$build" "$TMPDIR"

kbuild=(make -C "$source" O="$build" ARCH=arm64 CROSS_COMPILE="$cross")
"${kbuild[@]}" ares_defconfig
"$source/scripts/config" --file "$build/.config" \
    -e MODULES -e KPROBES -e KALLSYMS_ALL -e SERIAL_AMBA_PL011 -e SERIAL_AMBA_PL011_CONSOLE \
    -e MEMORY_HOTPLUG -e MEMORY_HOTREMOVE -e ZONE_DEVICE \
    -e NET -e UNIX -e INET -e BLK_DEV_NBD -e EXT4_FS \
    -e NETDEVICES -d ETHERNET -e WIRELESS -e CFG80211 -e RFKILL -e BT -e BT_LE -e BT_BREDR \
    -e NFC -e NFC_NCI -e GNSS -e I2C_CHARDEV -e FW_LOADER -e PACKET -e UNIX_DIAG \
    -e USB_CONFIGFS -e USB_CONFIGFS_ACM -e USB_CONFIGFS_NCM -m USB_G_SERIAL \
    --set-val DRIVER_DEFERRED_PROBE_TIMEOUT 1
"${kbuild[@]}" olddefconfig
for option in ZONE_DEVICE SECCOMP_FILTER USB_CONFIGFS_NCM CFG80211 BT SND_SOC_CS35L41_I2C \
    IIO_ST_LSM6DSX_I2C IIO_ST_LSM6DSX_SPI AK8975 VIDEO_IMX355 NFC_NCI GNSS I2C_CHARDEV; do
    grep -Fx "CONFIG_$option=y" "$build/.config"
done
"${kbuild[@]}" -j"${JOBS:-16}" Image modules

modules=(make -C "$build" ARCH=arm64 CROSS_COMPILE="$cross" -j"${JOBS:-16}")
"${modules[@]}" M="$xnulinux/fki-ko" MO="$build/fki-ko" modules
"${modules[@]}" M="$xnulinux/xnu-ko" MO="$build/xnu-ko" \
    KBUILD_EXTRA_SYMBOLS="$build/fki-ko/Module.symvers" modules
test -s "$build/fki-ko/fki.ko" && test -s "$build/xnu-ko/xnu.ko"
modinfo -F vermagic "$build/xnu-ko/xnu.ko"
modinfo -F depends "$build/xnu-ko/xnu.ko"
