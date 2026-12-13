#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root/out/ares/deps/mesa-g77"
export TMPDIR="$root/out/ares/tmp" PATH="$PWD/venv/bin:$PWD/clc-host/usr/bin:$PATH"
export LD_LIBRARY_PATH="$PWD/clc-host/usr/lib" PKG_CONFIG_PATH=""
export PYTHONPATH="$PWD/venv/lib/python3.14/site-packages"
# tupo-not 67c5971, upstream Mesa 8a34e9a. Keep raw product 9080 and the DRM ABI.
src=ares-src/src/panfrost
dispatch=$src/vulkan/jm/panvk_vX_cmd_dispatch.c
cp "$root/bringup/ares-v9-task.h" "$src/vulkan/jm/"
if ! grep -q 'ares-v9-task.h' "$dispatch"; then
    sed -i -e '/pan_section_pack(job.cpu, COMPUTE_JOB, PAYLOAD, cfg)/i #include "ares-v9-task.h"' \
        -e 's/cfg.task_increment = 1;/cfg.task_increment = task_increment;/' \
        -e 's/cfg.task_axis = MALI_TASK_AXIS_Z;/cfg.task_axis = task_axis;/' "$dispatch"
fi
shim=$src/drm-shim/panfrost_noop.c
cp "$root/bringup/ares-shim-submit.h" "$src/drm-shim/"
if ! grep -q ares_check_submit "$shim"; then
    sed -i -e 's/gp->value = 0xF;/gp->value = pan_get_gpu_id() == 0x9080 ? 0x660067 : 0xF;/' \
        -e '/case DRM_PANFROST_PARAM_GPU_REVISION:/a\      gp->value = pan_get_gpu_id() == 0x9080 ? 0x11 : 0; return 0;\n   case DRM_PANFROST_PARAM_ALLOWED_JM_CTX_PRIORITIES:' \
        -e '/static ioctl_fn_t panfrost_driver_ioctls/i #include "ares-shim-submit.h"' \
        -e 's/\[DRM_PANFROST_SUBMIT\] = pan_ioctl_noop/[DRM_PANFROST_SUBMIT] = ares_check_submit/' "$shim"
fi
sed -i 's/ALLOWED_JM_CTX_PRIORITIES:$/ALLOWED_JM_CTX_PRIORITIES: gp->value = 3; return 0;/' "$shim"
sed -i 's/PAN_PROD_ID(9, 8, 0)/PAN_PROD_ID(9, 0, 0)/' "$src/model/pan_model.c"
mkdir -p ares-src/src/{amd/common/nir,amd/vulkan/bvh,amd/vulkan/tools,gallium/drivers/llvmpipe}
# The fork predates Mesa's kmod sync wrappers. Use the same DRM fd as submit.
sed -e '/#include "vk_drm_syncobj.h"/a #include <xf86drm.h>' \
    -e 's/pan_kmod_sync_wait(dev->kmod.dev/drmSyncobjWait(dev->drm_fd/g' \
    -e 's/pan_kmod_sync_create(device->kmod.dev/drmSyncobjCreate(device->drm_fd/g' \
    -e 's/pan_kmod_sync_destroy(dev->kmod.dev/drmSyncobjDestroy(dev->drm_fd/g' \
    -e '/^static void$/{N;s/static void\npanvk_queue_submit_batch/static bool\npanvk_queue_submit_batch/;}' \
    -e '1,/batch->issued = true;/s/assert(!ret);/if (ret) return false;/' \
    -e '/batch->issued = true;/a\   return true;' \
    -e 's/^         panvk_queue_submit_batch(/         if (!panvk_queue_submit_batch(/' \
    -e 's/^                                  nr_in_fences);/                                  nr_in_fences)) return VK_ERROR_DEVICE_LOST;/' \
    mesa-full/src/panfrost/vulkan/jm/panvk_vX_gpu_queue.c > "$src/vulkan/jm/panvk_vX_gpu_queue.c"
if [[ ! -f build-ares/build.ninja ]] || ! grep -q 'tools = drm-shim' build-ares/meson-private/cmd_line.txt; then
    flags=()
    if [[ -f build-ares/build.ninja ]]; then flags+=(--reconfigure); fi
    meson setup "${flags[@]}" build-ares ares-src --cross-file arm64.ini -Dbuildtype=release -Dspirv-tools=disabled -Dtools=drm-shim \
        -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dgallium-drivers= \
        -Dvulkan-drivers=panfrost -Dpanvk-use-kbase=false -Dpanfrost-kmds=panfrost,panthor \
        -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system -Dpanfrost-rust=false -Dvideo-codecs=
fi
ninja -j "${JOBS:-4}" -C build-ares src/panfrost/vulkan/{libvulkan_panfrost.so,panfrost_icd.aarch64.json} \
    src/panfrost/drm-shim/libpanfrost_noop_drm_shim.so
