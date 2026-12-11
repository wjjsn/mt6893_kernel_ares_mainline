// SPDX-License-Identifier: GPL-2.0-only
/* WL2866D register layout from the Xiaomi ares and chopin drivers. */

#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>
#include <linux/slab.h>

#define WL2866D_REG_ID		0x00
#define WL2866D_REG_VSEL		0x03
#define WL2866D_REG_ENABLE	0x0e
#define WL2866D_NUM_LDOS	4

static const struct linear_range wl2866d_dvdd_ranges[] = {
	REGULATOR_LINEAR_RANGE(1200000, 0, 0, 0),
	REGULATOR_LINEAR_RANGE(606000, 1, 255, 6000),
};

static const struct linear_range wl2866d_avdd_ranges[] = {
	REGULATOR_LINEAR_RANGE(2800000, 0, 0, 0),
	REGULATOR_LINEAR_RANGE(1212500, 1, 255, 12500),
};

static const struct regulator_ops wl2866d_ops = {
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.is_enabled = regulator_is_enabled_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.list_voltage = regulator_list_voltage_linear_range,
	.map_voltage = regulator_map_voltage_linear_range,
};

static int wl2866d_probe(struct i2c_client *client)
{
	static const struct regmap_config regmap_config = {
		.reg_bits = 8,
		.val_bits = 8,
		.max_register = WL2866D_REG_ENABLE,
	};
	struct device *dev = &client->dev;
	struct regulator_config config = { .dev = dev };
	unsigned int product_id;
	unsigned long outputs = 0;
	int ret;

	config.regmap = devm_regmap_init_i2c(client, &regmap_config);
	if (IS_ERR(config.regmap))
		return PTR_ERR(config.regmap);
	ret = regmap_read(config.regmap, WL2866D_REG_ID, &product_id);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read product ID\n");

	for_each_available_child_of_node_scoped(dev->of_node, node) {
		struct regulator_init_data *init_data;
		struct regulator_desc *desc;
		struct regulator_dev *rdev;
		u16 offset;

		ret = of_property_read_u16(node, "offset", &offset);
		if (ret || offset >= WL2866D_NUM_LDOS || (outputs & BIT(offset)))
			return dev_err_probe(dev, -EINVAL, "Invalid output offset for %pOF\n", node);
		outputs |= BIT(offset);

		desc = devm_kzalloc(dev, sizeof(*desc), GFP_KERNEL);
		if (!desc)
			return -ENOMEM;
		ret = of_property_read_string(node, "regulator-name", &desc->name);
		if (ret)
			return dev_err_probe(dev, ret, "Missing regulator name for %pOF\n", node);
		desc->id = offset;
		desc->type = REGULATOR_VOLTAGE;
		desc->owner = THIS_MODULE;
		desc->ops = &wl2866d_ops;
		desc->n_voltages = 256;
		desc->vsel_reg = WL2866D_REG_VSEL + offset;
		desc->vsel_mask = 0xff;
		desc->enable_reg = WL2866D_REG_ENABLE;
		desc->enable_mask = BIT(offset);
		desc->linear_ranges = offset < 2 ? wl2866d_dvdd_ranges : wl2866d_avdd_ranges;
		desc->n_linear_ranges = ARRAY_SIZE(wl2866d_dvdd_ranges);

		config.of_node = node;
		init_data = of_get_regulator_init_data(dev, node, desc);
		if (!init_data)
			return -ENOMEM;
		/* Preserve live outputs until a consumer requests a voltage. */
		init_data->constraints.apply_uV = false;
		config.init_data = init_data;
		rdev = devm_regulator_register(dev, desc, &config);
		if (IS_ERR(rdev))
			return dev_err_probe(dev, PTR_ERR(rdev), "Failed to register %pOF\n", node);
	}

	dev_info(dev, "WL2866D product ID %#04x\n", product_id);
	return 0;
}

static const struct of_device_id wl2866d_of_match[] = {
	{ .compatible = "willsemi,wl2866d1" },
	{ .compatible = "willsemi,wl2866d2" },
	{ }
};
MODULE_DEVICE_TABLE(of, wl2866d_of_match);

static struct i2c_driver wl2866d_driver = {
	.driver = {
		.name = "wl2866d",
		.of_match_table = wl2866d_of_match,
	},
	.probe = wl2866d_probe,
};
module_i2c_driver(wl2866d_driver);

MODULE_DESCRIPTION("Will Semiconductor WL2866D regulator driver");
MODULE_LICENSE("GPL");
