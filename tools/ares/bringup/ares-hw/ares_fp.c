// SPDX-License-Identifier: GPL-2.0-only
/* Common FPC/Goodix rails and IRQ only. SPI remains owned by the secure side. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>

struct fp {
	struct device *dev;
	struct gpio_desc *reset;
	struct regulator *vfp;
	atomic_t events;
};

static irqreturn_t fp_irq(int irq, void *data)
{
	struct fp *fp = data;

	atomic_inc(&fp->events);
	sysfs_notify(&fp->dev->kobj, NULL, "irq_count");
	return IRQ_HANDLED;
}

static ssize_t irq_count_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fp *fp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", atomic_read(&fp->events));
}
static DEVICE_ATTR_RO(irq_count);
static struct attribute *fp_attrs[] = { &dev_attr_irq_count.attr, NULL };
ATTRIBUTE_GROUPS(fp);

static void fp_off(void *data)
{
	struct fp *fp = data;

	gpiod_set_value_cansleep(fp->reset, 1);
	regulator_disable(fp->vfp);
	regulator_set_voltage(fp->vfp, 0, INT_MAX);
}

static int fp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fp *fp;
	int irq = platform_get_irq(pdev, 0), ret;

	if (irq < 0)
		return irq;
	fp = devm_kzalloc(dev, sizeof(*fp), GFP_KERNEL);
	if (!fp)
		return -ENOMEM;
	fp->dev = dev;
	platform_set_drvdata(pdev, fp);
	fp->vfp = devm_regulator_get(dev, "vfp");
	if (IS_ERR(fp->vfp))
		return dev_err_probe(dev, PTR_ERR(fp->vfp), "VFP\n");
	fp->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(fp->reset))
		return dev_err_probe(dev, PTR_ERR(fp->reset), "reset\n");
	ret = regulator_set_voltage(fp->vfp, 3000000, 3000000);
	if (ret)
		return ret;
	ret = regulator_enable(fp->vfp);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, fp_off, fp);
	if (ret)
		return ret;
	ret = devm_request_threaded_irq(dev, irq, NULL, fp_irq, IRQF_ONESHOT,
					"ares-fp", fp);
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(fp->reset, 0);
	dev_info(dev, "VFP=%d uV IRQ=%d\n", regulator_get_voltage(fp->vfp), irq);
	return 0;
}

static const struct of_device_id fp_ids[] = {
	{ .compatible = "xiaomi,ares-fp" }, {}
};
MODULE_DEVICE_TABLE(of, fp_ids);
static struct platform_driver fp_driver = {
	.driver = { .name = "ares-fp", .of_match_table = fp_ids, .dev_groups = fp_groups },
	.probe = fp_probe,
};
module_platform_driver(fp_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Ares fingerprint power, reset and IRQ diagnostics");
