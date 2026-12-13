#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export TMPDIR=$PWD/ios/out/tmp
cross=$PWD/out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-
kernel=$PWD/ios/out/ares-xnu-kernel
m=$PWD/ios/out/radio-src
d=$m/vendor/mediatek/kernel_modules/connectivity
out=$PWD/ios/out/idroid/radio
mkdir -p "$out" "$TMPDIR"
make -C "$kernel" ARCH=arm64 CROSS_COMPILE="$cross" M="$PWD/bringup/ares-hw" MO="$PWD/ios/out/ares-hw" -j4 modules
bash bringup/port-radio.sh conninfra gps btif bt
cp ios/out/ares-hw/ares_{fp,nfc,scp}.ko "$m/btif/btif.ko" "$d/conninfra/ares_conninfra.ko" \
    "$d/gps/gps_drv.ko" "$d/bt/mt66xx/connac2/bt_drv.ko" "$out/"
for name in nfc-poll hci camera-id; do
    "${cross}gcc" -Wall -Wextra -Werror -Os -static -s "bringup/ares-hw/$name.c" -o "$out/$name"
done
install -m755 bringup/ares-hw/ares-hw "$out/"
alsa=$PWD/out/ares/deps/tinyalsa
sed '/^    snd_utils_close_dev_node(pcm->snd_node);$/d' "$alsa/src/pcm.c" > "$TMPDIR/radio-pcm.c"
"${cross}gcc" -Os -static -s -I"$alsa/include" -I"$alsa/src" bringup/ares-hw/pcm-test.c \
    "$TMPDIR/radio-pcm.c" "$alsa/src/pcm_hw.c" -o "$out/pcm-test"
fw=$out/../radio-fw
python3 bringup/os1-inventory.py "${ARES_SUPER:?Set ARES_SUPER to the OS1 super.img path}" "$fw" \
    conninfra.cfg wifi.cfg WIFI_RAM_CODE_soc3_0_1a_1.bin soc3_0_patch_wmmcu_1a_1_hdr.bin \
    soc3_0_ram_{wifi,wmmcu}_1a_1_hdr.bin soc3_0_ram_{bt,mcu}_{1,1a}_1_hdr.bin soc3_0_ram_mcu_e1_hdr.bin
for mod in "$out"/*.ko; do
    test "$(modinfo -F vermagic "$mod")" = "$(modinfo -F vermagic "$kernel/xnu-ko/xnu.ko")"
done
cd "$out/.."
sha256sum radio/* radio-fw/* >radio-files.sha256
