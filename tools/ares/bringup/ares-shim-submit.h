/* SPDX-License-Identifier: MIT */
/* Only for Mesa's no-op DRM shim, never linked into the phone ICD. */
static int
ares_check_submit(int fd, unsigned long request, void *arg)
{
   struct drm_panfrost_submit *s = arg;
   struct shim_fd *file = drm_shim_fd_lookup(fd);
   uint32_t *handles = (void *)(uintptr_t)s->bo_handles;
   bool resident = false;
   for (unsigned i = 0; i < s->bo_handle_count; ++i) {
      struct shim_bo *bo = drm_shim_bo_lookup(file, handles[i]);
      if (!bo) return -1;
      resident |= s->jc >= bo->mem_addr && s->jc - bo->mem_addr < bo->size;
      drm_shim_bo_put(bo);
   }
   if (!resident || !s->in_sync_count || !s->in_syncs || !s->out_sync) return -1;
   fprintf(stderr, "ares shim: resident JC, bos=%u waits=%u signal=%u\n",
           s->bo_handle_count, s->in_sync_count, s->out_sync);
   return 0;
}
