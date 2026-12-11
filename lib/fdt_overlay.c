// SPDX-License-Identifier: GPL-2.0-or-later OR BSD-2-Clause
#include <linux/kstrtox.h>
#include <linux/libfdt_env.h>

#define strtoul simple_strtoul
#include "../scripts/dtc/libfdt/fdt_overlay.c"
