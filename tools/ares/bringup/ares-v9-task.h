/* SPDX-License-Identifier: MIT */
/* Adapted from PanVK-rynx 0005 for the JM fork's pan_desc.h. */
const struct panvk_physical_device *ares_phys =
   to_panvk_physical_device(cmdbuf->vk.base.device->physical);
const struct pan_kmod_dev_props *ares_props = &ares_phys->kmod.dev->props;
unsigned task_axis = MALI_TASK_AXIS_X;
unsigned task_increment = CLAMP(
   pan_calc_workgroups_per_task(&cs->cs.local_size, ares_props), 1u, 0x3fffu);
if (!indirect) {
   const unsigned dims[] = {wg_count.x, wg_count.y, wg_count.z};
   const uint64_t count = (uint64_t)dims[0] * dims[1] * dims[2];
   const unsigned cores = MAX2(pan_query_core_count(ares_props), 1u);
   const uint64_t per_core = DIV_ROUND_UP(count, cores);
   task_increment = MIN2(task_increment, MAX2(per_core, 1u));
   while (task_axis < MALI_TASK_AXIS_Z && task_increment > dims[task_axis]) {
      task_increment /= MAX2(dims[task_axis], 1u);
      task_axis++;
   }
}
