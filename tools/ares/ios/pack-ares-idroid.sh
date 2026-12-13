#!/usr/bin/env bash
set -euo pipefail

workspace=$(cd "$(dirname "$0")/.." && pwd)
ares=$workspace/out/ares
out=$workspace/ios/out
kernel=$out/ares-xnu-kernel
image=${1:-$out/boot-ares-idroid.img}
gadget=$kernel/drivers/usb/gadget
ikernel=$out/idroid/ikernel
fwprep=$out/idroid/fwprep-linux
if [[ -n ${ARES_PAYLOAD:-} ]]; then
    ikernel=$ARES_PAYLOAD/ikernel
    fwprep=$ARES_PAYLOAD/fwprep
    test -x "$ikernel" && test -x "$fwprep" || exit 1
fi

sed '/\$BB --install -s \/bin/a /init usb' "$workspace/bringup/init" >"$out/init-ares"
cat >"$out/initramfs.list" <<EOF
dir /bin 0755 0 0
dir /dev 0755 0 0
dir /proc 0755 0 0
dir /sys 0755 0 0
dir /tmp 1777 0 0
dir /opt 0755 0 0
dir /opt/idroid 0755 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/null 0666 0 0 c 1 3
file /bin/busybox $ares/busybox/busybox 0755 0 0
file /init $workspace/ios/ares-idroid-init 0755 0 0
file /init-ares $out/init-ares 0755 0 0
file /opt/idroid/g_serial.ko $gadget/legacy/g_serial.ko 0644 0 0
file /opt/idroid/usb_f_serial.ko $gadget/function/usb_f_serial.ko 0644 0 0
file /opt/idroid/usb_f_obex.ko $gadget/function/usb_f_obex.ko 0644 0 0
file /opt/idroid/fki.ko $kernel/fki-ko/fki.ko 0644 0 0
file /opt/idroid/ikernel $ikernel 0755 0 0
file /opt/idroid/fwprep $fwprep 0755 0 0
file /opt/idroid/ares-idroid-local $workspace/ios/ares-idroid-local 0755 0 0
EOF
if [[ ${ARES_RADIO:-0} == 1 ]]; then
    (cd "$out/idroid" && sha256sum -c radio-files.sha256)
    {
        echo 'dir /opt/ares 0755 0 0'
        echo 'dir /lib 0755 0 0'
        echo 'dir /lib/firmware 0755 0 0'
        echo "file /bin/ares-hw $out/idroid/radio/ares-hw 0755 0 0"
        for f in "$out"/idroid/radio/{*.ko,hci,nfc-poll,camera-id,pcm-test}; do echo "file /opt/ares/${f##*/} $f 0700 0 0"; done
        for f in "$out"/idroid/radio-fw/*; do echo "file /lib/firmware/${f##*/} $f 0644 0 0"; done
    } >>"$out/initramfs.list"
fi
"$kernel/scripts/gen_init_cpio" -t 0 "$out/initramfs.list" | gzip -n -6 >"$out/initramfs.cpio.gz"
python3 "$workspace/bringup/pack-boot.py" \
    --stock "$ares/device/boot_a.img" --runtime-fdt "$ares/device/runtime.dtb" \
    --image "$kernel/arch/arm64/boot/Image" --ramdisk "$out/initramfs.cpio.gz" --output "$image"
sha256sum "$image" >"$image.sha256"
