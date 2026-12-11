// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/printk.h>

#include "ares-fdt.h"

extern const u8 __dtbo_ares_board_begin[], __dtbo_ares_board_end[];

static u8 ares_fdt[512 * 1024] __initdata __aligned(8);
static u8 ares_overlay[16384] __initdata __aligned(8);
static bool ares_fdt_applied __initdata;

struct ares_fdt_symbol {
	const char *name;
	const char *path;
};

static const struct ares_fdt_symbol ares_symbols[] __initconst = {
	{ "clk26m", "/clocks/clk26m" },
	{ "clk32k", "/clocks/clk32k" },
	{ "ulposc", "/clocks/ulposc" },
	{ "gic", "/interrupt-controller" },
	{ "pio", "/pinctrl" },
	{ "imp_iic_wrap_e_clk", "/syscon@11cb2000" },
	{ "imp_iic_wrap_n_clk", "/syscon@11f02000" },
	{ "imp_iic_wrap_s_clk", "/syscon@11d05000" },
	{ "panel_dvdd", "/i2c4@11D02000/willsemi,ldo@28/on,wl2866d1@1" },
	{ "infracfg_ao_clk", "/syscon@10001000" },
	{ "topckgen_clk", "/syscon@10000000" },
	{ "mfgcfg_clk", "/syscon@13fbf000" },
	{ "u2port0", "/usb-phy0@11e40000/usb2-phy0@11e40000" },
};

/* LK normally strips __symbols__; reconstruct only our overlay's inputs. */
static int __init ares_overlay_symbols(void *fdt)
{
	int symbols, ret, i;

	symbols = fdt_path_offset(fdt, "/__symbols__");
	if (symbols == -FDT_ERR_NOTFOUND)
		symbols = fdt_add_subnode(fdt, 0, "__symbols__");
	if (symbols < 0)
		return symbols;

	for (i = 0; i < ARRAY_SIZE(ares_symbols); i++) {
		ret = fdt_path_offset(fdt, ares_symbols[i].path);
		if (ret < 0)
			return ret;
		if (!fdt_get_phandle(fdt, ret))
			return -FDT_ERR_BADPHANDLE;
		ret = fdt_setprop_string(fdt, symbols, ares_symbols[i].name,
					 ares_symbols[i].path);
		if (ret)
			return ret;
	}

	return 0;
}

static void __init ares_enable_framebuffer(void *fdt)
{
	const u64 frame_size = 4352 * 2400;
	const fdt32_t *region;
	fdt32_t reg[4];
	u64 base, size;
	int fb, len, memory, range;

	memory = fdt_path_offset(fdt, "/reserved-memory/mblock-19-framebuffer");
	if (memory < 0)
		return;
	region = fdt_getprop(fdt, memory, "reg", &len);
	if (!region || len != sizeof(reg))
		return;
	base = ((u64)fdt32_ld(region) << 32) | fdt32_ld(region + 1);
	size = ((u64)fdt32_ld(region + 2) << 32) | fdt32_ld(region + 3);
	if (size < 3 * frame_size || base + size < base)
		return;

	/* LK's logo scanout uses the third buffer of the reserved region. */
	base += 2 * frame_size;
	reg[0] = cpu_to_fdt32(upper_32_bits(base));
	reg[1] = cpu_to_fdt32(lower_32_bits(base));
	reg[2] = 0;
	reg[3] = cpu_to_fdt32(frame_size);
	if (fdt_setprop_empty(fdt, memory, "no-map"))
		return;
	fb = fdt_path_offset(fdt, "/display@14001000");
	if (fb < 0)
		return;
	range = fdt_stringlist_search(fdt, fb, "reg-names", "framebuffer");
	if (range < 0 || fdt_setprop_inplace_namelen_partial(fdt, fb, "reg", 3,
							   range * sizeof(reg), reg,
							   sizeof(reg)))
		return;
	fdt_setprop_string(fdt, fb, "status", "okay");
}

void *__init ares_fixup_fdt(void *fdt)
{
	size_t size = __dtbo_ares_board_end - __dtbo_ares_board_begin;
	int ret;

	if (!fdt || fdt_check_header(fdt) ||
	    fdt_node_check_compatible(fdt, 0, "mediatek,MT6893") ||
	    fdt_path_offset(fdt, "/usb0@11201000") < 0 ||
	    fdt_address_cells(fdt, 0) != 2 || fdt_size_cells(fdt, 0) != 2)
		return NULL;

	if (size > sizeof(ares_overlay))
		return NULL;
	memcpy(ares_overlay, __dtbo_ares_board_begin, size);
	ret = fdt_open_into(fdt, ares_fdt, sizeof(ares_fdt));
	if (!ret)
		ret = ares_overlay_symbols(ares_fdt);
	if (!ret)
		ret = fdt_overlay_apply(ares_fdt, ares_overlay);
	if (ret) {
		pr_err("ares: LK FDT fixups failed: %s\n", fdt_strerror(ret));
		return NULL;
	}

	ares_enable_framebuffer(ares_fdt);
	fdt_pack(ares_fdt);
	ares_fdt_applied = true;
	pr_info("ares: adapted LK device tree\n");
	return ares_fdt;
}

bool __init ares_fdt_needs_copy(void)
{
	return ares_fdt_applied;
}
