#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export TMPDIR=$PWD/ios/out/tmp
q=$PWD/out/ares/deps/usr/bin/qemu-aarch64
out=$PWD/ios/out/idroid/peripheral-tests
payload=$PWD/ios/out/idroid/peripherals
mkdir -p "$out/iio:device0"
sh -n ios/ares-idroid-start
sh -n bringup/ares-hw/ares-hw
bash -n ios/build-ares-radio.sh
bash -n bringup/port-radio.sh
for script in ios/{build-ares-{peripherals,xnu},pack-ares-idroid,stage-ares-idroid}.sh; do bash -n "$script"; done
python3 - <<'PY'
import re, subprocess, shutil, pathlib
src = pathlib.Path('linux-7.3.3-chopin/arch/arm64/kernel/ares-fdt.c').read_text()
base = 'out/ares/verify/peripherals-base.dtb'
dt = 'out/ares/verify/peripherals.dtb'
overlay = pathlib.Path('ios/out/ares-xnu-kernel/arch/arm64/kernel/ares-board.dtbo')
assert overlay.stat().st_size <= int(re.search(r'ares_overlay\[(\d+)\]',src)[1])
shutil.copyfile('out/ares/device/runtime.dtb',base)
for name,path in re.findall(r'\{ "(\w+)", "([^"]+)" \}',src):
    subprocess.check_call(['fdtget',base,path,'phandle'], stdout=subprocess.DEVNULL)
    subprocess.check_call(['fdtput','-t','s',base,'/__symbols__',name,path])
subprocess.check_call(['fdtoverlay','-i',base,'-o',dt,overlay])
def get(path,key): return subprocess.check_output(['fdtget',dt,path,key], text=True).strip()
bus = get('/aliases','i2c7')
assert 'mediatek,mt8192-i2c' in get(bus,'compatible')
for addr,irq in [('40',31),('42',113)]:
    node = bus+'/cs35l41@'+addr
    assert get(node,'interrupts') == f'{irq} 8'
    assert get(node,'reset-gpios') == get('/pinctrl','phandle')+' 30 0'
    assert get(node,'cirrus,boost-peak-milliamp') == '4500'
print('PASS: runtime FDT + overlay, I2C7, dual CS35L41 reset/IRQ/boost')
def cells(path,key): return list(map(int,get(path,key).split()))
pio = get('/pinctrl','phandle')
st = get('/aliases','i2c6')+'/st21nfc@08'
for node,compat,irq,rst in [(st,'ares-st21nfc','11 4',10),('/fingerprint','ares-fp','15 1',14)]:
    assert get(node,'compatible') == 'xiaomi,'+compat
    assert get(node,'interrupt-parent') == pio and get(node,'interrupts') == irq
    assert get(node,'reset-gpios') == f'{pio} {rst} 1'
assert get(st,'reg') == '8' and get(st,'irq-gpios') == pio+' 11 0'
assert get('/fingerprint','vfp-supply') == get('/i2c5@11F00000/subpmic@34/regulator/ldo3','phandle')
conn='/consys@18000000'
assert get(conn,'power-domains') == get('/scpsys@10006000/power-controller','phandle')+' 0'
assert len(cells(conn,'reg')) == 64
for rail,name in [('vcn18','vcn18'),('vcn13','vcn13'),('vcn33','vcn33_1'),('vcn33wifi','vcn33_2')]:
    assert get(conn,rail+'-supply') == get('/pwrap@10026000/mt6359-pmic/regulators/ldo_'+name,'phandle')
for name,node,size in [('consys',conn,0x450000),('wifi','/wifi@18000000',0xf20000),('gps','/gps@18C00000',0x100000)]:
    pool='/reserved-memory/'+name+'-reserve-memory'
    assert get(node,'memory-region') == get(pool,'phandle') and cells(pool,'size') == [0,size]
assert cells('/gps@18C00000','interrupts') == [v for irq in range(383,390) for v in (0,irq,4)]
assert cells('/btif@1100c000','clocks')[1::2] == [21,31]
assert cells('/scp@10700000','scp_mem_tbl')[:6] == [0,0,1,0x4a700,2,0x100000]
assert get('/sound','mtk_spk_i2s_out') == '3' and get('/sound','mtk_spk_i2s_in') == '0'
for i,addr in [(2,0x11d01100),(4,0x11d02100),(8,0x11d04100),(6,0x11f01000)]:
    node=get('/aliases','i2c'+str(i))
    assert cells(node,'reg')[1] == addr and 'mt8192-i2c' in get(node,'compatible')
for i,name in enumerate(['ov64b40','ov16a1q','gc02m1','imx355']):
    assert get('/kd_camera_hw1@1a004000',f'cam{i}_enable_sensor').startswith(name)
assert get('/spi6@1101d000/focaltech@0','interrupts') == '21 2'
assert get('/ufshci@11270000','clock-names') == 'ufs ufs_sel'
assert get('/display@14001000','compatible') == 'xiaomi,ares-lk-display'
print('PASS: NFC/FP, CONN rails/domain/EMI, BTIF, GPS IRQs, SCP, cameras, touch/UFS/display')
PY
if [[ -f ios/out/idroid/radio-files.sha256 ]]; then
    (cd ios/out/idroid && sha256sum --quiet -c radio-files.sha256)
    radio=$PWD/ios/out/idroid/radio
    "$q" out/ares/busybox/busybox sh -n "$radio/ares-hw"
    for mod in "$radio"/*.ko; do nm "$mod" | grep ' T init_module$' >/dev/null; done
    test "$(modinfo -F depends "$radio/gps_drv.ko")" = ares_conninfra
    test "$(modinfo -F depends "$radio/bt_drv.ko")" = btif,ares_conninfra
    echo 'PASS: radio module entry points, dependencies, payload integrity and BusyBox syntax'
fi
out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static \
    -ffunction-sections -Wl,--gc-sections -Iout/ares/deps/tinyalsa/include ios/test-ares-peripherals.c -lm -pthread -o "$out/test"
cd "$out"
echo '0, -1, 0; 1, 0, 0; 0, 0, 1' >iio:device0/in_accel_mount_matrix
echo 1000 >iio:device0/in_accel_x_raw
echo 0 >iio:device0/in_accel_y_raw
echo 0 >iio:device0/in_accel_z_raw
echo 0.00980665 >iio:device0/in_accel_scale
"$q" ./test
"$q" "$payload/fwprep" registry -backlight ../firmware/DeviceTree.d27ap.im4p registry.bin
cmp registry.bin "$payload/registry.bin"
echo 'PASS: ARM64 fwprep registry matches host'
