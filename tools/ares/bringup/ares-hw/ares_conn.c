// SPDX-License-Identifier: GPL-2.0-only
/* Ares bring-up backend for MiCode MT6893 POS and GPS data_link. */
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/iopoll.h>
#include <linux/firmware.h>
#include "consys_hw.h"
#include "consys_reg_mng.h"
#include "mt6893_consys_reg.h"
#include "mt6893_consys_reg_offset.h"
#include "mt6893_pos.h"
#include "mt6893.h"

struct consys_base_addr conn_reg;
struct consys_hw_env conn_hw_env;
static struct device *pd, *conn_dev;
static struct regulator *v18, *v13, *v33;
static struct reserved_mem *emi;
static DEFINE_MUTEX(lock);
static bool powered, fault;
static unsigned int users;
static struct sub_drv_ops_cb callbacks[CONNDRV_TYPE_MAX];
static struct consys_plat_thermal_data calibration;
module_param(users, uint, 0444);
module_param(fault, bool, 0444);

void update_thermal_data(struct consys_plat_thermal_data *data)
{
	calibration = *data;
}

int consys_co_clock_type(void)
{
	/* OS1 conninfra.cfg has no tcxo_gpio. */
	return CONNSYS_CLOCK_SCHEMATIC_26M_COTMS;
}

int conninfra_get_clock_schematic(void) { return consys_co_clock_type(); }
EXPORT_SYMBOL_GPL(conninfra_get_clock_schematic);

int consys_platform_spm_conn_ctrl(unsigned int on)
{
	int ret = on ? pm_runtime_resume_and_get(pd) : pm_runtime_put_sync_suspend(pd);

	if (ret < 0)
		return ret;
	powered = on;
	return 0;
}

/* Only AP-side reads until both SPM acks, AXI and host clock agree. */
int consys_reg_mng_reg_readable(void)
{
	void __iomem *host = (void __iomem *)CON_REG_HOST_CSR_ADDR;
	void __iomem *ao = (void __iomem *)CON_REG_INFRACFG_AO_ADDR;
	void __iomem *spm = (void __iomem *)CON_REG_SPM_BASE_ADDR;
	u32 val;

	if (!READ_ONCE(powered) || !(readl(spm + 0x16c) & readl(spm + 0x170) & BIT(1)) ||
	    (readl(ao + 0x724) & BIT(2)) || (readl(ao + 0x228) & BIT(13)) ||
	    !(readl((void __iomem *)CON_REG_INFRACFG_BASE_ADDR + 0x504) & 1))
		return 0;
	writel(readl(host) | 1, host);
	if (readl_poll_timeout_atomic(host, val, (val & 6) == 6, 10, 16000))
		return 0;
	return (readl(host + 0x2d4) & 1) && !(readl(host + 0x184) & BIT(5));
}

int consys_reg_mng_dump_bus_status(void)
{
	void __iomem *ao = (void __iomem *)CON_REG_INFRACFG_AO_ADDR;
	void __iomem *spm = (void __iomem *)CON_REG_SPM_BASE_ADDR;

	pr_info("ares-conn: SPM=%08x/%08x AXI=%08x/%08x GALS=%08x users=%x\n",
		readl(spm + 0x16c), readl(spm + 0x170), readl(ao + 0x724),
		readl(ao + 0x228), readl((void __iomem *)CON_REG_INFRACFG_BASE_ADDR + 0x504), users);
	return 0;
}

int consys_reg_mng_dump_cpupcr(enum conn_dump_cpupcr_type type, int times, unsigned long us)
{
	if (!consys_reg_mng_reg_readable())
		return -EIO;
	pr_info("ares-conn: wm_pc=%08x bt_pc=%08x\n",
		readl((void __iomem *)CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_WM_MCU_PC_DBG),
		readl((void __iomem *)CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_BGF_MCU_PC_DBG));
	return 0;
}

int consys_reg_mng_is_bus_hang(void) { return !consys_reg_mng_reg_readable(); }
int conninfra_reg_readable(void) { return consys_reg_mng_reg_readable(); }
int conninfra_is_bus_hang(void) { return consys_reg_mng_is_bus_hang(); }
EXPORT_SYMBOL_GPL(conninfra_reg_readable);
EXPORT_SYMBOL_GPL(conninfra_is_bus_hang);

static int stop(void)
{
	if (powered && consys_conninfra_on_power_ctrl(0)) {
		fault = true;
		return -EIO;
	}
	consys_set_if_pinmux(0);
	regulator_disable(v13);
	regulator_disable(v18);
	return 0;
}

static int start(unsigned int radio, bool test)
{
	int ret = regulator_enable(v18);

	if (ret)
		return ret;
	ret = regulator_enable(v13);
	if (ret) {
		regulator_disable(v18);
		return ret;
	}
	consys_set_if_pinmux(1);
	ret = consys_conninfra_on_power_ctrl(1);
	consys_reg_mng_dump_bus_status();
	if (ret || !consys_reg_mng_reg_readable() || consys_polling_chipid()) {
		ret = -EIO;
		goto out;
	}
	if (test)
		return stop();
	consys_emi_set_remapping_reg(emi->base, 0);
	if (connsys_d_die_cfg() || connsys_spi_master_cfg(BIT(radio)) ||
	    connsys_a_die_cfg() || (conn_hw_env.adie_hw_version >> 16) != 0x6635 ||
	    connsys_afe_wbg_cal() || connsys_subsys_pll_initial() ||
	    consys_subsys_status_update(true, radio) || connsys_low_power_setting(0, BIT(radio))) {
		ret = -EIO;
		goto out;
	}
	return 0;
out:
	stop();
	return ret;
}

static int check_set(const char *val, const struct kernel_param *kp)
{
	if (!sysfs_streq(val, "1"))
		return -EINVAL;
	guard(mutex)(&lock);
	return !pd || users || fault ? -EBUSY : start(0, true);
}
static const struct kernel_param_ops check_ops = { .set = check_set };
module_param_cb(check, &check_ops, NULL, 0200);

int conninfra_pwr_on(enum consys_drv_type radio)
{
	int ret;

	guard(mutex)(&lock);
	if (radio != CONNDRV_TYPE_GPS && radio != CONNDRV_TYPE_BT && radio != CONNDRV_TYPE_WIFI)
		return -EOPNOTSUPP;
	if (fault || users)
		return -EBUSY;
	ret = start(radio, false);
	if (ret)
		return ret;
	if (radio != CONNDRV_TYPE_GPS) {
		ret = regulator_enable(v33);
		if (ret) {
			stop();
			return ret;
		}
	}
	users = BIT(radio);
	return 0;
}
EXPORT_SYMBOL_GPL(conninfra_pwr_on);

int conninfra_pwr_off(enum consys_drv_type radio)
{
	guard(mutex)(&lock);
	if (radio >= CONNDRV_TYPE_MAX || users != BIT(radio))
		return -EINVAL;
	if (radio != CONNDRV_TYPE_GPS)
		regulator_disable(v33);
	users = 0;
	return stop();
}
EXPORT_SYMBOL_GPL(conninfra_pwr_off);

/* SOC3_0 preflight only. Never start WFDMA or release the Wi-Fi MCU. */
static int wifi_set(const char *val, const struct kernel_param *kp)
{
	static const char * const names[] = {
		"soc3_0_patch_wmmcu_1a_1_hdr.bin", "soc3_0_ram_wifi_1a_1_hdr.bin",
		"soc3_0_ram_wmmcu_1a_1_hdr.bin", "WIFI_RAM_CODE_soc3_0_1a_1.bin", "wifi.cfg",
	};
	struct device_node *np __free(device_node) = of_find_compatible_node(NULL, NULL, "mediatek,wifi");
	struct platform_device *wifi = np ? of_find_device_by_node(np) : NULL;
	struct device *dev __free(put_device) = wifi ? &wifi->dev : NULL;
	struct device_node *mem __free(device_node) = of_parse_phandle(np, "memory-region", 0);
	struct reserved_mem *pool = mem ? of_reserved_mem_lookup(mem) : NULL;
	struct regulator *rail;
	struct resource *res;
	int i, ret, off, irq0, irq1;

	if (!pd || !dev || !pool || !pool->base || pool->size != 0xf20000 || !sysfs_streq(val, "1"))
		return -EINVAL;
	res = platform_get_resource(wifi, IORESOURCE_MEM, 0);
	irq0 = platform_get_irq(wifi, 0);
	irq1 = platform_get_irq(wifi, 1);
	if (!res || res->start != 0x18000000 || resource_size(res) != 0x700000 || irq0 <= 0 || irq1 <= 0)
		return -ENODEV;
	pr_info("ares-wifi: pool=%pa IRQ=%d/%d\n", &pool->base, irq0, irq1);
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		const struct firmware *fw;

		ret = request_firmware_direct(&fw, names[i], dev);
		if (ret)
			return ret;
		pr_info("ares-wifi: %s %zu bytes\n", names[i], fw->size);
		release_firmware(fw);
	}
	rail = regulator_get_optional(conn_dev, "vcn33wifi");
	if (IS_ERR(rail))
		return PTR_ERR(rail);
	ret = conninfra_pwr_on(CONNDRV_TYPE_WIFI);
	if (!ret) {
		ret = regulator_enable(rail);
		if (!ret) {
			usleep_range(1000, 1500);
			pr_info("ares-wifi: VCN33=%d/%d uV\n", regulator_get_voltage(v33), regulator_get_voltage(rail));
			ret = regulator_disable(rail);
		}
		off = conninfra_pwr_off(CONNDRV_TYPE_WIFI);
		if (!ret)
			ret = off;
	}
	regulator_put(rail);
	return ret;
}
static const struct kernel_param_ops wifi_ops = { .set = wifi_set };
module_param_cb(wifi_check, &wifi_ops, NULL, 0200);

int conninfra_bus_clock_ctrl(enum consys_drv_type radio, unsigned int bus, int on)
{
	void __iomem *addr = (void __iomem *)CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_03;
	int bit;

	guard(mutex)(&lock);
	if (radio >= CONNDRV_TYPE_MAX || users != BIT(radio) || !conninfra_reg_readable())
		return -EIO;
	if (consys_sema_acquire_timeout(CONN_SEMA_BUS_CONTROL, CONN_SEMA_TIMEOUT))
		return -ETIMEDOUT;
	for (bit = 1; bit >= 0; bit--) {
		if (!(bus & BIT(bit)))
			continue;
		writel(on ? readl(addr) | BIT(20 + bit) : readl(addr) & ~BIT(20 + bit), addr);
		if (on)
			udelay(bit ? 30 : 50);
	}
	consys_sema_release(CONN_SEMA_BUS_CONTROL);
	return 0;
}
EXPORT_SYMBOL_GPL(conninfra_bus_clock_ctrl);

#define CONN_OP(name, args, call) \
	int conninfra_##name args { \
		guard(mutex)(&lock); \
		return users && conninfra_reg_readable() ? consys_##name call : -EIO; \
	} \
	EXPORT_SYMBOL_GPL(conninfra_##name)
CONN_OP(adie_top_ck_en_on, (enum consys_adie_ctl_type t), (t));
CONN_OP(adie_top_ck_en_off, (enum consys_adie_ctl_type t), (t));
CONN_OP(spi_read, (enum sys_spi_subsystem s, unsigned int a, unsigned int *d), (s, a, d));
CONN_OP(spi_write, (enum sys_spi_subsystem s, unsigned int a, unsigned int d), (s, a, d));

void conninfra_config_setup(void)
{
	guard(mutex)(&lock);
	if (users && conninfra_reg_readable())
		consys_config_setup();
}
EXPORT_SYMBOL_GPL(conninfra_config_setup);

void conninfra_get_phy_addr(unsigned int *addr, unsigned int *size)
{
	if (addr)
		*addr = emi->base;
	if (size)
		*size = emi->size;
}
EXPORT_SYMBOL_GPL(conninfra_get_phy_addr);

int conninfra_sub_drv_ops_register(enum consys_drv_type drv, struct sub_drv_ops_cb *cb)
{
	guard(mutex)(&lock);
	if (drv >= CONNDRV_TYPE_MAX || !cb)
		return -EINVAL;
	callbacks[drv] = *cb;
	return 0;
}
EXPORT_SYMBOL_GPL(conninfra_sub_drv_ops_register);
int conninfra_sub_drv_ops_unregister(enum consys_drv_type drv)
{
	struct sub_drv_ops_cb empty = {};
	return conninfra_sub_drv_ops_register(drv, &empty);
}
EXPORT_SYMBOL_GPL(conninfra_sub_drv_ops_unregister);
int conninfra_trigger_whole_chip_rst(enum consys_drv_type drv, char *reason)
{
	WRITE_ONCE(fault, true);
	pr_err("ares-conn: radio %d requested reset: %s; reboot required\n", drv, reason);
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(conninfra_trigger_whole_chip_rst);

static int __init ares_init(void)
{
	struct device_node *np __free(device_node) = of_find_compatible_node(NULL, NULL, "mediatek,mt6893-consys");
	struct platform_device *pdev = np ? of_find_device_by_node(np) : NULL;
	struct device_node *mem __free(device_node) = of_parse_phandle(np, "memory-region", 0);
	struct device *dev __free(put_device) = pdev ? &pdev->dev : NULL;
	int i, ret;

	if (!pdev || !mem)
		return -ENODEV;
	emi = of_reserved_mem_lookup(mem);
	if (!emi || !emi->base || emi->size != 0x450000 || !IS_ALIGNED(emi->base, SZ_1M) ||
	    emi->base + emi->size > BIT_ULL(32))
		return -EINVAL;
	v18 = regulator_get_optional(dev, "vcn18");
	if (IS_ERR(v18))
		return PTR_ERR(v18);
	v13 = regulator_get_optional(dev, "vcn13");
	if (IS_ERR(v13)) {
		ret = PTR_ERR(v13);
		goto put18;
	}
	v33 = regulator_get_optional(dev, "vcn33");
	if (IS_ERR(v33)) {
		ret = PTR_ERR(v33);
		goto put13;
	}
	for (i = 0; i < CONSYS_BASE_ADDR_MAX; i++) {
		struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, i);
		struct consys_reg_base_addr *base = &conn_reg.reg_base_addr[i];

		ret = -EINVAL;
		if (!res || resource_size(res) < SZ_4K)
			goto unmap;
		base->phy_addr = res->start;
		base->size = resource_size(res);
		base->vir_addr = (unsigned long)ioremap(res->start, base->size);
		if (!base->vir_addr) {
			ret = -ENOMEM;
			goto unmap;
		}
	}
	/* A virtual genpd consumer keeps the domain off until rails are ready. */
	pd = dev_pm_domain_attach_by_id(dev, 0);
	if (!IS_ERR_OR_NULL(pd)) {
		conn_dev = get_device(dev);
		pr_info("ares-conn: EMI %pa size %pa; ready for manual check\n", &emi->base, &emi->size);
		return 0;
	}
	ret = pd ? PTR_ERR(pd) : -ENODEV;
unmap:
	while (i--)
		iounmap((void __iomem *)conn_reg.reg_base_addr[i].vir_addr);
	regulator_put(v33);
put13:
	regulator_put(v13);
put18:
	regulator_put(v18);
	return ret;
}
module_init(ares_init);
MODULE_DESCRIPTION("Ares MT6893 single-radio CONN bring-up");
MODULE_LICENSE("GPL");
