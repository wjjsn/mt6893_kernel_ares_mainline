#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
export TMPDIR=$PWD/ios/out/tmp
b=$PWD/ios/out/ares-xnu-kernel
m=$PWD/ios/out/radio-src
d=$m/vendor/mediatek/kernel_modules/connectivity
refs=$PWD/out/ares/refs/micode-ares-r
mkdir -p "$d" "$m/btif" "$TMPDIR"
if [[ ! -e $d/gps/Makefile ]]; then cp -a "$refs/connectivity/." "$d/"; fi
if [[ ! -e $m/btif/Makefile ]]; then cp -a "$refs/drivers/misc/mediatek/btif/common/." "$m/btif/"; fi
sed 's/obj-y += btif.o/obj-m += btif.o/' "$m/btif/Makefile" > "$m/btif/Kbuild"
python3 bringup/port-radio.py "$m"
cp bringup/ares-hw/ares_conn.c "$d/conninfra/"
cat >"$d/conninfra/Kbuild" <<'EOF'
obj-m := ares_conninfra.o
ares_conninfra-y := ares_conn.o platform/mt6893/mt6893_pos.o
ccflags-y += -I$(src)/include -I$(src)/platform/include -I$(src)/platform/mt6893/include -DMTK_CONNINFRA_CLOCK_BUFFER_API_AVAILABLE=1
EOF
rc=0
for p in "$@"; do
    src=$d/$p
    symbols=()
    case $p in
        btif) src=$m/btif;;
        bt) src=$d/bt/mt66xx/connac2; symbols+=("$m/btif/Module.symvers" "$d/conninfra/Module.symvers");;
        wifi) src=$d/wlan/core/gen4m;;
        gps) symbols+=("$d/conninfra/Module.symvers");;
        conninfra) ;;
        *) exit 2;;
    esac
    if ! make -C "$b" ARCH=arm64 CROSS_COMPILE="$PWD/out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-" \
        M="$src" TOP="$m" KBUILD_EXTRA_SYMBOLS="${symbols[*]}" CONFIG_MTK_PLATFORM=mt6893 CONFIG_MACH_MT6893=y CONFIG_MTK_COMBO_CHIP_CONSYS_6893=y \
        CONFIG_MTK_GPS_SUPPORT=y TARGET_BUILD_VARIANT=user _MTK_BT_CHIP=MTK_CONSYS_MT6893 \
        MTK_COMBO_CHIP=SOC3_0 CONFIG_MTK_COMBO_WIFI_HIF=axi USE_DEVICE_NODE=n AUTOCONF_H="$b/include/generated/autoconf.h" \
        KCFLAGS="-I$m/btif/inc -include $PWD/bringup/radio-compat.h -Wno-error=missing-prototypes -Wno-error=declaration-after-statement" \
        -k -j8 modules >"$m/$p.log" 2>&1; then
        rc=1
        echo "$p:"
        grep -E 'error:|ERROR:|\*\*\* ' "$m/$p.log" | grep -v 'make\[' | sed -E 's/.*(fatal )?error: //' | sort -u | head -16
    fi
done
exit "$rc"
