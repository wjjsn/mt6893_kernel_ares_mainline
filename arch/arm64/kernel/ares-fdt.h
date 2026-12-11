/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ARM64_ARES_FDT_H
#define __ARM64_ARES_FDT_H

#ifdef CONFIG_MTK_BOARD_ARES
void *ares_fixup_fdt(void *fdt);
bool ares_fdt_needs_copy(void);
#else
static inline void *ares_fixup_fdt(void *fdt) { return NULL; }
static inline bool ares_fdt_needs_copy(void) { return false; }
#endif

#endif
