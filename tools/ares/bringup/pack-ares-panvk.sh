#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
vk=out/ares/deps/mesa-g77/build-ares/src/panfrost/vulkan
runtime=ios/out/idroid/qemu/gpu-aarch64/stage/vulkan/lib
d=out/ares/verify/g77
mkdir -p "$d/lib"
install -m755 out/ares/verify/ares-vk "$d/"
cp -L "$runtime"/{ld-linux-aarch64.so.1,libvulkan.so.1,libdrm.so.2,libz.so.1,libexpat.so.1,libstdc++.so.6,libm.so.6,libgcc_s.so.1,libc.so.6} "$d/lib/"
cp "$vk/libvulkan_panfrost.so" "$d/lib/"
sed 's|/usr/local/lib/|./lib/|' "$vk/panfrost_icd.aarch64.json" > "$d/g77.json"
cat > "$d/run" <<'EOF'
#!/bin/sh
set -eu
cd "$(dirname "$0")"
export VK_DRIVER_FILES="$PWD/g77.json"
exec ./lib/ld-linux-aarch64.so.1 --library-path "$PWD/lib" ./ares-vk
EOF
chmod +x "$d/run"
tar -C out/ares/verify -czf out/ares/verify/g77.tar.gz g77
