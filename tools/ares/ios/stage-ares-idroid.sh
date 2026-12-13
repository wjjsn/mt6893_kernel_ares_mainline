#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

workspace=$(cd "$(dirname "$0")/.." && pwd)
work=$workspace/ios/out/idroid
firmware=$work/firmware
disk=$work/ares-idroid-data.ext4
mount_dir=$work/mnt
cryptex=$work/prepared/cryptex
ipsw=$work/iPhone14,7_27.2.1_24B156_Restore.ipsw
system=141-10327-223.dmg.aea
apk=$work/iDroid-v0.3.apk

cd "$work"
printf '%s  %s\n' ebff2c5b5f11cf3d77fae9e1e3d245548e46b741cfc39d121ba1f1e87f56f854 "${ipsw##*/}" | sha256sum -c -
test -s "$firmware/$system.key"
test -s "$cryptex/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e"
payload=$work/peripherals
test -s "$payload/ares-idroid-panel"
test -s "$payload/ares-idroid-battery"
unzip -jo "$ipsw" "$system" 'Firmware/all_flash/DeviceTree.d27ap.im4p' -d "$firmware"

# The phone must disconnect the disk before the host mounts it.
exec 9> "$work/disk.lock"
flock -n 9
if ss -Htn state established '( sport = :10809 )' | grep -q .; then
    echo 'Disconnect the phone from the NBD disk before staging firmware.' >&2
    exit 1
fi
sudo -n mount -o loop "$disk" "$mount_dir"
trap 'sudo -n umount "$mount_dir"' EXIT
home=$mount_dir/guest
test ! -f "$work/system-staged"
test ! -e "$home/root.cryptex-only"
staging=$(mktemp -d "$home/root.new.XXXXXXXX")
chmod 755 "$staging"
"$work/fwprep-host" extract "$firmware/$system" "$staging"
cryptex_dir=$staging/private/preboot/Cryptexes
mkdir -p "$cryptex_dir"
cp -a --sparse=always "$cryptex" "$cryptex_dir/OS"
readlink "$staging/System/Cryptexes/OS"
"$work/fwprep-rebase" registry -root "$staging" "$firmware/DeviceTree.d27ap.im4p"
"$work/fwprep-rebase" registry -backlight "$firmware/DeviceTree.d27ap.im4p" \
    "$staging/System/Library/Caches/idroid/registry.bin"
mkdir -p "$staging/Library/Audio/Plug-Ins/HAL"
cp -a "$payload/assets/audio/iDroidAudio.driver" "$staging/Library/Audio/Plug-Ins/HAL/"
if [[ -n ${ARES_CAMERA_PROFILE:-} ]]; then
    "$work/fwprep-rebase" camera "$staging" "$payload/assets/camera/ISP.mediacapture" "$ARES_CAMERA_PROFILE"
fi
test -f "$staging/sbin/launchd"
test -f "$staging/usr/lib/dyld"
test -f "$staging/sbin/newfs_apfs"
for daemon in idroid-dns idroid-installd; do
    unzip -p "$apk" "assets/daemons/$daemon" > "$staging/usr/libexec/$daemon"
    chmod 755 "$staging/usr/libexec/$daemon"
done
install -m 755 "$payload"/ares-idroid-{panel,battery,camera,audio,start} "$payload"/{ikernel,fwprep} "$home/"
sudo -n chown -R 1000:1000 "$staging" "$home/ares-idroid-panel" "$home/ares-idroid-battery"
if [[ -d "$home/root" ]]; then
    mv "$home/root" "$home/root.cryptex-only"
fi
mv "$staging" "$home/root"
sudo -n umount "$mount_dir"
trap - EXIT
touch "$work/system-staged"
