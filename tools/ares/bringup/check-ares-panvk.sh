#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
q=$PWD/out/ares/deps/usr/bin/qemu-aarch64
shim=$PWD/out/ares/deps/mesa-g77/build-ares/src/panfrost/drm-shim/libpanfrost_noop_drm_shim.so
cd out/ares/verify/g77
ulimit -c 0
status=0
PAN_GPU_ID=9080 PANVK_DEBUG=startup VK_DRIVER_FILES=$PWD/g77.json timeout 30 "$q" \
    ./lib/ld-linux-aarch64.so.1 --preload "$shim" --library-path "$PWD/lib" ./ares-vk >../g77-shim.log 2>&1 || status=$?
# The shim validates submission, but cannot execute the shader. Require the unchanged sentinel.
test "$status" = 1
grep 'Mali-G77 MC9.*device=0x90800011' ../g77-shim.log
grep 'ares shim: resident JC' ../g77-shim.log
grep 'word 0: 0x5a5a5a5a expected 0xa5cf65f1' ../g77-shim.log
