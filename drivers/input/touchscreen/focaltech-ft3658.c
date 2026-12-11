// SPDX-License-Identifier: GPL-2.0-only
/*
 * FocalTech FT3658U SPI touchscreen.
 * Protocol derived from the FocalTech driver in Xiaomi's ares-r-oss tree.
 * Copyright (c) 2012-2020 FocalTech Systems, Ltd.
 * Copyright (C) 2021 XiaoMi, Inc.
 */

#include <linux/crc-ccitt.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define FT3658_REG_TOUCH	0x01
#define FT3658_REG_CHIP_ID_H	0xa3
#define FT3658_REG_CHIP_ID_L	0x9f
#define FT3658_CHIP_ID		0x5652

#define FT3658_SPI_READ_CRC	0xa0
#define FT3658_SPI_STATUS_ERR	0xa0
#define FT3658_SPI_DATA_OFFSET	7
#define FT3658_SPI_RETRIES	3

#define FT3658_MAX_CONTACTS	10
#define FT3658_CONTACT_LEN	6
/* Match the stock read, including the trailing gesture data. */
#define FT3658_REPORT_LEN	(2 + FT3658_MAX_CONTACTS * FT3658_CONTACT_LEN + 28)
#define FT3658_SPI_BUF_LEN	(FT3658_SPI_DATA_OFFSET + FT3658_REPORT_LEN + 2)

struct ft3658 {
	struct spi_device *spi;
	struct input_dev *input;
	struct touchscreen_properties prop;
	u8 *tx;
	u8 *rx;
};

struct ft3658_contact {
	u16 x;
	u16 y;
	u8 id;
	u8 area;
};

static int ft3658_read(struct ft3658 *ts, u8 reg, u8 *data, size_t len)
{
	u8 *payload = ts->rx + FT3658_SPI_DATA_OFFSET;
	struct spi_transfer xfer = {
		.tx_buf = ts->tx,
		.rx_buf = ts->rx,
		.len = FT3658_SPI_DATA_OFFSET + len + 2,
	};
	int ret;

	ts->tx[0] = reg;
	ts->tx[1] = FT3658_SPI_READ_CRC;
	put_unaligned_be16(len, ts->tx + 2);

	for (int i = 0; i < FT3658_SPI_RETRIES; i++) {
		ret = spi_sync_transfer(ts->spi, &xfer, 1);
		/* The controller requires 150 us with chip select inactive. */
		fsleep(150);
		if (ret)
			continue;
		if (ts->rx[3] & FT3658_SPI_STATUS_ERR) {
			dev_dbg(&ts->spi->dev, "Register %#x: SPI status %#x\n", reg, ts->rx[3]);
			ret = -EIO;
			continue;
		}
		if (crc_ccitt(0xffff, payload, len) != get_unaligned_le16(payload + len)) {
			dev_dbg(&ts->spi->dev, "Register %#x: invalid CRC, RX %*ph\n",
				reg, min_t(unsigned int, xfer.len, 16), ts->rx);
			ret = -EBADMSG;
			continue;
		}
		memcpy(data, payload, len);
		return 0;
	}

	return ret;
}

static int ft3658_identify(struct ft3658 *ts)
{
	int ret;
	u8 high, low;

	for (int i = 0; i < 10; i++) {
		ret = ft3658_read(ts, FT3658_REG_CHIP_ID_H, &high, 1);
		if (!ret) {
			ret = ft3658_read(ts, FT3658_REG_CHIP_ID_L, &low, 1);
			if (!ret && ((high << 8) | low) == FT3658_CHIP_ID)
				return 0;
		}
		msleep(100);
	}

	return ret ?: -ENODEV;
}

static int ft3658_parse_report(const u8 *report, struct ft3658_contact *contacts)
{
	u8 count = report[1] & 0x0f;
	const u8 *point = report + 2;
	unsigned int used_slots = 0;
	int active = 0;

	if (count > FT3658_MAX_CONTACTS)
		return -EPROTO;

	for (int i = 0; i < FT3658_MAX_CONTACTS; i++, point += FT3658_CONTACT_LEN) {
		u8 id = point[2] >> 4;
		u8 event = point[0] >> 6;

		if (id >= FT3658_MAX_CONTACTS)
			break;
		if (event == 1) /* Finger lifted; INPUT_MT_DROP_UNUSED clears it. */
			continue;
		if (!count || event == 3 || (used_slots & BIT(id)))
			return -EPROTO;

		used_slots |= BIT(id);
		contacts[active++] = (struct ft3658_contact) {
			.x = ((get_unaligned_be16(point) & 0x0fff) << 4) | (point[4] >> 4),
			.y = ((get_unaligned_be16(point + 2) & 0x0fff) << 4) | (point[4] & 0x0f),
			.id = id,
			.area = point[5] >> 4,
		};
	}

	return active;
}

static irqreturn_t ft3658_irq(int irq, void *data)
{
	struct ft3658 *ts = data;
	struct ft3658_contact contacts[FT3658_MAX_CONTACTS];
	u8 report[FT3658_REPORT_LEN];
	int active, ret;

	ret = ft3658_read(ts, FT3658_REG_TOUCH, report, sizeof(report));
	if (ret) {
		dev_err_ratelimited(&ts->spi->dev, "Failed to read touch report: %d\n", ret);
		return IRQ_HANDLED;
	}

	/* All ones in the header indicates the controller firmware restarted. */
	if (!memchr_inv(report, 0xff, 6))
		active = 0;
	else
		active = ft3658_parse_report(report, contacts);

	if (active < 0) {
		dev_dbg_ratelimited(&ts->spi->dev, "Invalid touch report\n");
		return IRQ_HANDLED;
	}

	for (int i = 0; i < active; i++) {
		const struct ft3658_contact *point = &contacts[i];

		input_mt_slot(ts->input, point->id);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
		touchscreen_report_pos(ts->input, &ts->prop, point->x, point->y, true);
		input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, point->area ?: 9);
	}
	input_mt_sync_frame(ts->input);
	input_sync(ts->input);

	return IRQ_HANDLED;
}

static void ft3658_assert_reset(void *data)
{
	gpiod_set_value_cansleep(data, 1);
}

static int ft3658_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct gpio_desc *reset;
	struct ft3658 *ts;
	struct input_dev *input;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->spi = spi;
	ts->tx = devm_kzalloc(dev, FT3658_SPI_BUF_LEN, GFP_KERNEL);
	ts->rx = devm_kmalloc(dev, FT3658_SPI_BUF_LEN, GFP_KERNEL);
	if (!ts->tx || !ts->rx)
		return -ENOMEM;

	reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "Failed to get reset GPIO\n");
	ret = devm_regulator_get_enable(dev, "vdd");
	if (ret)
		return dev_err_probe(dev, ret, "Failed to enable VDD\n");
	ret = devm_add_action_or_reset(dev, ft3658_assert_reset, reset);
	if (ret)
		return ret;
	msleep(20);
	gpiod_set_value_cansleep(reset, 0);
	msleep(100);

	ret = ft3658_identify(ts);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to identify FT3658U\n");

	input = devm_input_allocate_device(dev);
	if (!input)
		return -ENOMEM;
	ts->input = input;
	input->name = "FocalTech FT3658U";
	input->id.bustype = BUS_SPI;
	input_set_abs_params(input, ABS_MT_POSITION_X, 0, 0, 0, 0);
	input_set_abs_params(input, ABS_MT_POSITION_Y, 0, 0, 0, 0);
	input_set_abs_params(input, ABS_MT_TOUCH_MAJOR, 0, 15, 0, 0);
	touchscreen_parse_properties(input, true, &ts->prop);
	if (!ts->prop.max_x || !ts->prop.max_y)
		return dev_err_probe(dev, -EINVAL, "Missing touchscreen dimensions\n");
	ret = input_mt_init_slots(input, FT3658_MAX_CONTACTS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;
	ret = input_register_device(input);
	if (ret)
		return ret;
	ret = devm_request_threaded_irq(dev, spi->irq, NULL, ft3658_irq,
					IRQF_ONESHOT, dev_name(dev), ts);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to request touch IRQ\n");

	dev_info(dev, "FT3658U chip ID 0x%04x\n", FT3658_CHIP_ID);
	return 0;
}

static const struct of_device_id ft3658_of_match[] = {
	{ .compatible = "focaltech,ft3658u" },
	{ }
};
MODULE_DEVICE_TABLE(of, ft3658_of_match);

static const struct spi_device_id ft3658_ids[] = {
	{ "ft3658u" },
	{ }
};
MODULE_DEVICE_TABLE(spi, ft3658_ids);

static struct spi_driver ft3658_driver = {
	.driver = {
		.name = "focaltech-ft3658",
		.of_match_table = ft3658_of_match,
	},
	.probe = ft3658_probe,
	.id_table = ft3658_ids,
};
module_spi_driver(ft3658_driver);

MODULE_DESCRIPTION("FocalTech FT3658U SPI touchscreen driver");
MODULE_LICENSE("GPL");
