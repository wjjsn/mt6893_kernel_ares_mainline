#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=$PWD/ios/out/idroid/peripherals
export TMPDIR=$PWD/ios/out/tmp GOCACHE=$PWD/ios/out/go-cache GOMODCACHE=$PWD/ios/out/go-mod
mkdir -p "$out" "$TMPDIR"
cc=${CROSS_COMPILE:-$PWD/out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-}gcc
alsa=$PWD/out/ares/deps/tinyalsa
if [[ ! -d $alsa ]]; then
    git clone --depth 1 --branch v2.0.0 https://github.com/tinyalsa/tinyalsa.git "$alsa"
fi
test "$(git -C "$alsa" rev-parse HEAD)" = 1c5fb68ced57d838f2b7ecd0c00bc1fefc9ab60d
for name in panel audio camera battery; do
    "$cc" -Wall -Wextra -Werror -pthread -O2 -I"$alsa/include" -c "ios/ares-idroid-$name.c" -o "$TMPDIR/$name.o"
    extra=()
    if [[ $name == audio ]]; then
        # tinyalsa 2.0 calls the plugin destructor even in no-plugin builds.
        sed '/^    snd_utils_close_dev_node(pcm->snd_node);$/d' "$alsa/src/pcm.c" > "$TMPDIR/pcm.c"
        extra=(-I"$alsa/include" -I"$alsa/src" "$TMPDIR/pcm.c" "$alsa/src/pcm_hw.c")
    fi
    "$cc" -static -pthread -O2 "$TMPDIR/$name.o" "${extra[@]}" -lm -o "$out/ares-idroid-$name"
done
go -C ios/iDroid/tools/fwprep build -o "$out/../fwprep-rebase" .
GOARCH=arm64 GOOS=linux CGO_ENABLED=1 CC="$cc" go -C ios/iDroid/tools/fwprep build -tags netgo \
    -ldflags='-extldflags=-static' -o "$out/fwprep" .
install -m755 ios/ares-idroid-start ios/out/idroid/ikernel-linux-build/ikernel "$out"
apk=ios/out/idroid/iDroid-v0.6.apk
if [[ ! -s $apk ]]; then curl -fLsS https://github.com/tiann/iDroid/releases/download/v0.6/iDroid-v0.6.apk -o "$apk"; fi
echo "a4b7cf4301c6d88008ebff44141356c4bcd71308b04e8a9189c143a6d7a6f31c  $apk" | sha256sum -c -
unzip -oq "$apk" 'assets/audio/*' 'assets/camera/*' -d "$out"
hal=$out/assets/audio/iDroidAudio.driver/iDroidAudio
grep -aq /dev/idroid-volume "$hal"
chmod 755 "$hal"
"$out/../fwprep-rebase" registry -backlight "$out/../firmware/DeviceTree.d27ap.im4p" "$out/registry.bin"
