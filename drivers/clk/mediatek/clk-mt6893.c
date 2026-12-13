// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"
#include "clk-mux.h"
#include "clk-pll.h"
#include "reset.h"

static DEFINE_SPINLOCK(mt6893_clk_lock);

static const struct mtk_pll_data mt6893_plls[] = {
	{
		.id = 6,
		.name = "mainpll",
		.reg = 0x340,
		.pwr_reg = 0x34c,
		.en_mask = GENMASK(31, 24),
		.flags = HAVE_RST_BAR | PLL_AO,
		.rst_bar_mask = BIT(23),
		.pcwbits = 22,
		.pcwibits = 8,
		.pd_reg = 0x344,
		.pd_shift = 24,
		.pcw_reg = 0x344,
	},
	{
		.id = 7,
		.name = "univpll",
		.reg = 0x308,
		.pwr_reg = 0x314,
		.en_mask = 0xff000000,
		.flags = HAVE_RST_BAR,
		.rst_bar_mask = BIT(23),
		.pcwbits = 22,
		.pcwibits = 8,
		.pd_reg = 0x30c,
		.pd_shift = 24,
		.pcw_reg = 0x30c,
	},
	{
		.id = 8,
		.name = "msdcpll",
		.reg = 0x350,
		.pwr_reg = 0x35c,
		.pcwbits = 22,
		.pcwibits = 8,
		.pd_reg = 0x354,
		.pd_shift = 24,
		.pcw_reg = 0x354,
	},
	{
		.id = 12,
		.name = "mfgpll",
		.reg = 0x268,
		.pwr_reg = 0x274,
		.pcwbits = 22,
		.pcwibits = 8,
		.pd_reg = 0x26c,
		.pd_shift = 24,
		.pcw_reg = 0x26c,
	},
};

static const char * const mt6893_usb_parents[] = {
	"clk26m", "univpll_d5_d4", "univpll_d6_d4", "univpll_d5_d2",
};

static const char * const mt6893_ufs_parents[] = {
	"clk26m", "mainpll_d4_d4", "mainpll_d4_d8", "univpll_d4_d4",
	"mainpll_d6_d2", "mainpll_d5_d2", "msdcpll_d2",
};

static const char * const mt6893_pwrap_parents[] = {
	"osc_d10", "clk26m", "osc_d4", "osc_d8", "osc_d16",
};

static const char * const mt6893_axi_parents[] = {
	"clk26m", "mainpll_d4_d4", "mainpll_d7_d2", "mainpll_d4_d2",
	"mainpll_d5_d2", "mainpll_d6_d2", "osc_d4",
};

static const char * const mt6893_i2c_parents[] = {
	"clk26m", "mainpll_d4_d8", "univpll_d5_d4",
};

static const char * const mt6893_spi_parents[] = {
	"clk26m", "mainpll_d5_d4", "mainpll_d6_d4", "msdcpll_d4",
};

static const char * const mt6893_spmi_parents[] = {
	"clk26m", "clk26m_d2", "osc_d8", "osc_d10", "osc_d16", "osc_d20", "clk32k",
};

static const char * const mt6893_mfg_parents[] = {
	"clk26m", "mfgpll", "univpll_d6", "mainpll_d5_d2",
};

static const struct mtk_fixed_factor mt6893_top_factors[] = {
	FACTOR_FLAGS(0, "univpll_d5_d4", "univpll", 1, 20, 0),
	FACTOR_FLAGS(1, "univpll_d6_d4", "univpll", 1, 24, 0),
	FACTOR_FLAGS(2, "univpll_d5_d2", "univpll", 1, 10, 0),
	FACTOR_FLAGS(3, "mainpll_d4_d4", "mainpll", 1, 16, 0),
	FACTOR_FLAGS(4, "mainpll_d4_d8", "mainpll", 1, 32, 0),
	FACTOR_FLAGS(5, "univpll_d4_d4", "univpll", 1, 16, 0),
	FACTOR_FLAGS(6, "mainpll_d6_d2", "mainpll", 1, 12, 0),
	FACTOR_FLAGS(7, "mainpll_d5_d2", "mainpll", 1, 10, 0),
	FACTOR_FLAGS(8, "msdcpll_d2", "msdcpll", 1, 2, 0),
	FACTOR_FLAGS(9, "osc_d10", "ulposc", 1, 10, 0),
	FACTOR_FLAGS(10, "osc_d4", "ulposc", 1, 4, 0),
	FACTOR_FLAGS(11, "osc_d8", "ulposc", 1, 8, 0),
	FACTOR_FLAGS(12, "osc_d16", "ulposc", 1, 16, 0),
	FACTOR_FLAGS(13, "mainpll_d7_d2", "mainpll", 1, 14, 0),
	FACTOR_FLAGS(14, "mainpll_d4_d2", "mainpll", 1, 8, 0),
	FACTOR_FLAGS(16, "mainpll_d5_d4", "mainpll", 1, 20, 0),
	FACTOR_FLAGS(17, "mainpll_d6_d4", "mainpll", 1, 24, 0),
	FACTOR_FLAGS(18, "msdcpll_d4", "msdcpll", 1, 4, 0),
	FACTOR_FLAGS(19, "clk26m_d2", "clk26m", 1, 2, 0),
	FACTOR_FLAGS(20, "osc_d20", "ulposc", 1, 20, 0),
	FACTOR_FLAGS(21, "univpll_d6", "univpll", 1, 6, 0),
};

static const struct mtk_mux mt6893_top_muxes[] = {
	MUX_GATE_CLR_SET_UPD(34, "pwrap_ulposc_sel", mt6893_pwrap_parents,
			     0x90, 0x94, 0x98, 8, 3, 15, 0x08, 2),
	MUX_GATE_CLR_SET_UPD_FLAGS(84, "axi_sel", mt6893_axi_parents,
				   0x10, 0x14, 0x18, 0, 3, 7, 0x04, 0,
				   CLK_IS_CRITICAL),
	MUX_GATE_CLR_SET_UPD(125, "i2c_sel", mt6893_i2c_parents,
			     0xb0, 0xb4, 0xb8, 8, 2, 15, 0x08, 10),
	MUX_GATE_CLR_SET_UPD(134, "ufs_sel", mt6893_ufs_parents,
			     0xd0, 0xd4, 0xd8, 16, 3, 23, 0x08, 19),
	MUX_GATE_CLR_SET_UPD(210, "mfg_sel", mt6893_mfg_parents,
			     0x60, 0x64, 0x68, 8, 2, 15, 0x04, 21),
	MUX_GATE_CLR_SET_UPD(216, "spi_sel", mt6893_spi_parents,
			     0x70, 0x74, 0x78, 24, 2, 31, 0x04, 27),
	MUX_GATE_CLR_SET_UPD(228, "usb_sel", mt6893_usb_parents,
			     0xa0, 0xa4, 0xa8, 24, 2, 31, 0x08, 8),
	MUX_GATE_CLR_SET_UPD(229, "ssusb_xhci_sel", mt6893_usb_parents,
			     0xb0, 0xb4, 0xb8, 0, 2, 7, 0x08, 9),
	MUX_GATE_CLR_SET_UPD(253, "spmi_mst_sel", mt6893_spmi_parents,
			     0x110, 0x114, 0x118, 0, 3, 7, 0x0c, 3),
};

static const struct mtk_gate_regs mt6893_infra0 = {
	.set_ofs = 0x80, .clr_ofs = 0x84, .sta_ofs = 0x90,
};

static const struct mtk_gate_regs mt6893_mfg_regs = {
	.set_ofs = 0x4, .clr_ofs = 0x8, .sta_ofs = 0,
};

static const struct mtk_gate mt6893_mfg_gates[] = {
	GATE_MTK(0, "mfgcfg_bg3d", "mfg_sel", &mt6893_mfg_regs, 0,
		 &mtk_clk_gate_ops_setclr),
};

static const struct mtk_gate_regs mt6893_infra1 = {
	.set_ofs = 0x88, .clr_ofs = 0x8c, .sta_ofs = 0x94,
};

static const struct mtk_gate_regs mt6893_infra2 = {
	.set_ofs = 0xa4, .clr_ofs = 0xa8, .sta_ofs = 0xac,
};

static const struct mtk_gate_regs mt6893_infra3 = {
	.set_ofs = 0xc0, .clr_ofs = 0xc4, .sta_ofs = 0xc8,
};

static const struct mtk_gate_regs mt6893_infra4 = {
	.set_ofs = 0xd0, .clr_ofs = 0xd4, .sta_ofs = 0xd8,
};

static const struct mtk_gate_regs mt6893_i2c_wrap = {
	.set_ofs = 0xe08, .clr_ofs = 0xe04, .sta_ofs = 0xe00,
};

static const struct mtk_gate mt6893_infra_gates[] = {
	GATE_MTK(0, "ifrao_pmic_tmr", "pwrap_ulposc_sel", &mt6893_infra0, 0,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(1, "ifrao_pmic_ap", "pwrap_ulposc_sel", &mt6893_infra0, 1,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(5, "ifrao_i2c0", "i2c_sel", &mt6893_infra0, 11,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(15, "ifrao_uart0", "clk26m", &mt6893_infra0, 22,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(16, "ifrao_uart1", "clk26m", &mt6893_infra0, 23,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(21, "ifrao_btif", "axi_sel", &mt6893_infra0, 31,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(31, "ifrao_ap_dma_pseudo", "axi_sel", &mt6893_infra1, 18,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(37, "ifrao_ssusb", "usb_sel", &mt6893_infra2, 1,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(45, "ifrao_unipro", "ufs_sel", &mt6893_infra2, 11,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(46, "ifrao_ufs_mp", "clk26m", &mt6893_infra2, 13,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(57, "ifrao_ufs", "ufs_sel", &mt6893_infra2, 28,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(59, "ifrao_ssusb_xhci", "ssusb_xhci_sel", &mt6893_infra2, 31,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(77, "ifrao_spi6", "spi_sel", &mt6893_infra3, 30,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(112, "ifrao_ap_dma", "ifrao_ap_dma_pseudo", &mt6893_infra4, 31,
		 &mtk_clk_gate_ops_setclr),
};

static const struct mtk_gate mt6893_i2c_east_gates[] = {
	GATE_MTK(0, "i2c3", "ifrao_i2c0", &mt6893_i2c_wrap, 0,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(1, "i2c9", "ifrao_i2c0", &mt6893_i2c_wrap, 1,
		 &mtk_clk_gate_ops_setclr),
};

static const struct mtk_gate mt6893_i2c_north_gates[] = {
	GATE_MTK(0, "i2c5", "ifrao_i2c0", &mt6893_i2c_wrap, 0,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(1, "i2c6", "ifrao_i2c0", &mt6893_i2c_wrap, 1,
		 &mtk_clk_gate_ops_setclr),
};

static const struct mtk_gate mt6893_i2c_south_gates[] = {
	GATE_MTK(0, "i2c1", "ifrao_i2c0", &mt6893_i2c_wrap, 0,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(1, "i2c2", "ifrao_i2c0", &mt6893_i2c_wrap, 1,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(2, "i2c4", "ifrao_i2c0", &mt6893_i2c_wrap, 2,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(3, "i2c7", "ifrao_i2c0", &mt6893_i2c_wrap, 3,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(4, "i2c8", "ifrao_i2c0", &mt6893_i2c_wrap, 4,
		 &mtk_clk_gate_ops_setclr),
};

static const struct mtk_clk_desc mt6893_i2c_east_desc = {
	.clks = mt6893_i2c_east_gates,
	.num_clks = ARRAY_SIZE(mt6893_i2c_east_gates),
};

static const struct mtk_clk_desc mt6893_i2c_north_desc = {
	.clks = mt6893_i2c_north_gates,
	.num_clks = ARRAY_SIZE(mt6893_i2c_north_gates),
};

static const struct mtk_clk_desc mt6893_i2c_south_desc = {
	.clks = mt6893_i2c_south_gates,
	.num_clks = ARRAY_SIZE(mt6893_i2c_south_gates),
};

static const struct of_device_id mt6893_i2c_clk_match[] = {
	{ .compatible = "mediatek,mt6893-imp-iic-wrap-e", .data = &mt6893_i2c_east_desc },
	{ .compatible = "mediatek,mt6893-imp-iic-wrap-n", .data = &mt6893_i2c_north_desc },
	{ .compatible = "mediatek,mt6893-imp-iic-wrap-s", .data = &mt6893_i2c_south_desc },
	{ }
};

static struct platform_driver mt6893_i2c_clk_driver = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6893-i2c-wrap",
		.of_match_table = mt6893_i2c_clk_match,
	},
};
builtin_platform_driver(mt6893_i2c_clk_driver);

static u16 mt6893_infra_reset_banks[] = {
	INFRA_RST1_SET_OFFSET, INFRA_RST2_SET_OFFSET, INFRA_RST3_SET_OFFSET,
};

static u16 mt6893_infra_reset_ids[] = {
	15,			/* UFS host */
	RST_NR_PER_BANK + 7,	/* UniPro */
	RST_NR_PER_BANK + 9,	/* UFS PHY */
	2 * RST_NR_PER_BANK + 21,	/* UFS crypto */
};

static const struct mtk_clk_rst_desc mt6893_infra_resets = {
	.version = MTK_RST_SET_CLR,
	.rst_bank_ofs = mt6893_infra_reset_banks,
	.rst_bank_nr = ARRAY_SIZE(mt6893_infra_reset_banks),
	.rst_idx_map = mt6893_infra_reset_ids,
	.rst_idx_map_nr = ARRAY_SIZE(mt6893_infra_reset_ids),
};

struct mt6893_clock_data {
	unsigned int count;
	int (*register_clks)(struct device *dev, struct clk_hw_onecell_data *data);
	void (*unregister_clks)(struct clk_hw_onecell_data *data);
};

static int mt6893_apmixed_register(struct device *dev,
				   struct clk_hw_onecell_data *data)
{
	return mtk_clk_register_plls(dev, mt6893_plls, ARRAY_SIZE(mt6893_plls), data);
}

static void mt6893_apmixed_unregister(struct clk_hw_onecell_data *data)
{
	mtk_clk_unregister_plls(mt6893_plls, ARRAY_SIZE(mt6893_plls), data);
}

static int mt6893_top_register(struct device *dev,
			       struct clk_hw_onecell_data *data)
{
	int ret;

	ret = mtk_clk_register_factors(mt6893_top_factors,
				       ARRAY_SIZE(mt6893_top_factors), data);
	if (ret)
		return ret;
	ret = mtk_clk_register_muxes(dev, mt6893_top_muxes,
				     ARRAY_SIZE(mt6893_top_muxes), dev->of_node,
				     &mt6893_clk_lock, data);
	if (ret)
		mtk_clk_unregister_factors(mt6893_top_factors,
					   ARRAY_SIZE(mt6893_top_factors), data);
	return ret;
}

static void mt6893_top_unregister(struct clk_hw_onecell_data *data)
{
	mtk_clk_unregister_muxes(mt6893_top_muxes, ARRAY_SIZE(mt6893_top_muxes), data);
	mtk_clk_unregister_factors(mt6893_top_factors, ARRAY_SIZE(mt6893_top_factors), data);
}

static int mt6893_infra_register(struct device *dev,
				 struct clk_hw_onecell_data *data)
{
	int ret;

	ret = mtk_register_reset_controller_with_dev(dev, &mt6893_infra_resets);
	if (ret)
		return ret;

	return mtk_clk_register_gates(dev, dev->of_node, mt6893_infra_gates,
				      ARRAY_SIZE(mt6893_infra_gates), data);
}

static void mt6893_infra_unregister(struct clk_hw_onecell_data *data)
{
	mtk_clk_unregister_gates(mt6893_infra_gates, ARRAY_SIZE(mt6893_infra_gates), data);
}

static int mt6893_mfg_register(struct device *dev, struct clk_hw_onecell_data *data)
{
	return mtk_clk_register_gates(dev, dev->of_node, mt6893_mfg_gates,
				      ARRAY_SIZE(mt6893_mfg_gates), data);
}

static void mt6893_mfg_unregister(struct clk_hw_onecell_data *data)
{
	mtk_clk_unregister_gates(mt6893_mfg_gates, ARRAY_SIZE(mt6893_mfg_gates), data);
}

static const struct mt6893_clock_data mt6893_mfg_data = {
	.count = ARRAY_SIZE(mt6893_mfg_gates),
	.register_clks = mt6893_mfg_register,
	.unregister_clks = mt6893_mfg_unregister,
};

static const struct mt6893_clock_data mt6893_apmixed_data = {
	.count = 13,
	.register_clks = mt6893_apmixed_register,
	.unregister_clks = mt6893_apmixed_unregister,
};

static const struct mt6893_clock_data mt6893_top_data = {
	.count = 254,
	.register_clks = mt6893_top_register,
	.unregister_clks = mt6893_top_unregister,
};

static const struct mt6893_clock_data mt6893_infra_data = {
	.count = 113,
	.register_clks = mt6893_infra_register,
	.unregister_clks = mt6893_infra_unregister,
};

static int mt6893_clk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct mt6893_clock_data *desc = device_get_match_data(dev);
	struct clk_hw_onecell_data *data;
	int ret;

	data = mtk_alloc_clk_data(desc->count);
	if (!data)
		return -ENOMEM;

	ret = desc->register_clks(dev, data);
	if (ret)
		goto free_data;
	ret = of_clk_add_hw_provider(dev->of_node, of_clk_hw_onecell_get, data);
	if (ret) {
		desc->unregister_clks(data);
		goto free_data;
	}
	platform_set_drvdata(pdev, data);
	return 0;

free_data:
	mtk_free_clk_data(data);
	return ret;
}

static void mt6893_clk_remove(struct platform_device *pdev)
{
	const struct mt6893_clock_data *desc = device_get_match_data(&pdev->dev);
	struct clk_hw_onecell_data *data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	desc->unregister_clks(data);
	mtk_free_clk_data(data);
}

static const struct of_device_id mt6893_clk_match[] = {
	{ .compatible = "mediatek,mt6893-apmixedsys", .data = &mt6893_apmixed_data },
	{ .compatible = "mediatek,mt6893-topckgen", .data = &mt6893_top_data },
	{ .compatible = "mediatek,mt6893-infracfg-ao", .data = &mt6893_infra_data },
	{ .compatible = "mediatek,mt6893-mfgcfg", .data = &mt6893_mfg_data },
	{ }
};

static struct platform_driver mt6893_clk_driver = {
	.probe = mt6893_clk_probe,
	.remove = mt6893_clk_remove,
	.driver = {
		.name = "clk-mt6893-bringup",
		.of_match_table = mt6893_clk_match,
	},
};
builtin_platform_driver(mt6893_clk_driver);
