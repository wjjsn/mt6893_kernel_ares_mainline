#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
out="$PWD/out/ares/verify"
vm="$PWD/ios/out/idroid/qemu"
host="$vm/vulkan-host/usr"
lib="$vm/gpu-aarch64/stage/vulkan/lib"
export TMPDIR="$out/vk-tmp"
mkdir -p "$TMPDIR"
glslangValidator -V --vn shader bringup/ares-vk.comp -o "$out/ares-vk-spv.h"
flags=(-O2 -Wall -Wextra -Werror -I"$out" -Iout/ares/deps/mesa-g77/mesa-full/include bringup/ares-vk.c)
gcc "${flags[@]}" -lvulkan -o "$out/ares-vk-host"
out/ares/toolchain/root/usr/bin/aarch64-linux-gnu-gcc "${flags[@]}" -L"$lib" \
    -Wl,-rpath-link,"$lib" -l:libvulkan.so.1 -o "$out/ares-vk"
export LD_LIBRARY_PATH="$host/lib" VK_DRIVER_FILES="$host/share/vulkan/icd.d/lvp_icd.json"
export VK_LAYER_PATH="$host/share/vulkan/explicit_layer.d" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
"$out/ares-vk-host" --cpu 2>&1 | tee "$out/ares-vk-lvp.log"
if grep -Eq 'Validation Error|VUID-' "$out/ares-vk-lvp.log"; then exit 1; fi
if "$out/ares-vk-host" >"$out/ares-vk-reject.log" 2>&1; then exit 1; fi
grep 'No matching Mali-G77' "$out/ares-vk-reject.log"
