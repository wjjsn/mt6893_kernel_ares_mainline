// SPDX-License-Identifier: GPL-2.0-only
/* Ares ST21NFC: raw NCI on I2C, not the ST-NCI NDLC transport. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <net/nfc/nci_core.h>

struct ares_nfc {
	struct i2c_client *client;
	struct gpio_desc *rst, *ready;
	struct nci_dev *ndev;
	struct mutex bus;
	bool running;
};

static int st_read(struct ares_nfc *st, u8 *buf, unsigned int len)
{
	int ret = i2c_master_recv(st->client, buf, len);

	return ret < 0 ? ret : ret == len ? 0 : -EIO;
}

static int st_receive(struct ares_nfc *st)
{
	u8 hdr[3];
	struct sk_buff *skb;
	int ret, skip;

	ret = st_read(st, hdr, sizeof(hdr));
	if (ret)
		return ret;
	for (skip = 0; skip < sizeof(hdr) && hdr[skip] == 0x7e; skip++)
		;
	if (skip == sizeof(hdr))
		return -EAGAIN;
	if (skip) {
		memmove(hdr, hdr + skip, sizeof(hdr) - skip);
		ret = st_read(st, hdr + sizeof(hdr) - skip, skip);
		if (ret)
			return ret;
	}
	skb = alloc_skb(sizeof(hdr) + hdr[2], GFP_KERNEL);
	if (!skb)
		return -ENOMEM;
	skb_put_data(skb, hdr, sizeof(hdr));
	if (hdr[2]) {
		ret = st_read(st, skb_put(skb, hdr[2]), hdr[2]);
		if (ret) {
			kfree_skb(skb);
			return ret;
		}
	}
	dev_dbg(&st->client->dev, "RX %3ph\n", hdr);
	return nci_recv_frame(st->ndev, skb);
}

static irqreturn_t st_irq(int irq, void *data)
{
	struct ares_nfc *st = data;
	int ret = gpiod_get_value_cansleep(st->ready);

	if (ret > 0) {
		mutex_lock(&st->bus);
		ret = st_receive(st);
		mutex_unlock(&st->bus);
	}
	if (ret < 0) {
		dev_warn_ratelimited(&st->client->dev, "RX failed %d\n", ret);
		msleep(20);
	}
	return IRQ_HANDLED;
}

static int st_open(struct nci_dev *n)
{
	struct ares_nfc *st = nci_get_drvdata(n);

	/* Two pulses as in the stock ST21NFC_PULSE_RESET ioctl. */
	gpiod_set_value_cansleep(st->rst, 1);
	msleep(20);
	gpiod_set_value_cansleep(st->rst, 0);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(st->rst, 1);
	msleep(20);
	gpiod_set_value_cansleep(st->rst, 0);
	msleep(20);
	st->running = true;
	enable_irq(st->client->irq);
	return 0;
}

static int st_close(struct nci_dev *n)
{
	struct ares_nfc *st = nci_get_drvdata(n);

	if (st->running) {
		disable_irq(st->client->irq);
		st->running = false;
		gpiod_set_value_cansleep(st->rst, 1);
	}
	return 0;
}

static int st_send(struct nci_dev *n, struct sk_buff *skb)
{
	struct ares_nfc *st = nci_get_drvdata(n);
	int ret = skb_linearize(skb);

	if (!ret) {
		mutex_lock(&st->bus);
		ret = i2c_master_send(st->client, skb->data, skb->len);
		mutex_unlock(&st->bus);
		if (ret >= 0)
			ret = ret == skb->len ? 0 : -EIO;
	}
	if (ret)
		dev_warn_ratelimited(&st->client->dev, "TX failed %d\n", ret);
	kfree_skb(skb);
	return ret;
}

static const struct nci_ops ops = {
	.open = st_open, .close = st_close, .send = st_send,
};

static int st_probe(struct i2c_client *cl)
{
	struct device *dev = &cl->dev;
	struct ares_nfc *st;
	int ret;

	if (!i2c_check_functionality(cl->adapter, I2C_FUNC_I2C) || cl->irq <= 0)
		return -ENODEV;
	st = devm_kzalloc(dev, sizeof(*st), GFP_KERNEL);
	if (!st)
		return -ENOMEM;
	st->client = cl;
	mutex_init(&st->bus);
	st->ready = devm_gpiod_get(dev, "irq", GPIOD_IN);
	if (IS_ERR(st->ready))
		return dev_err_probe(dev, PTR_ERR(st->ready), "IRQ pin\n");
	st->rst = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(st->rst))
		return dev_err_probe(dev, PTR_ERR(st->rst), "reset pin\n");
	ret = devm_request_threaded_irq(dev, cl->irq, NULL, st_irq,
			IRQF_ONESHOT | IRQF_NO_AUTOEN, "ares-st21", st);
	if (ret)
		return ret;
	st->ndev = nci_allocate_device(&ops, NFC_PROTO_JEWEL_MASK |
		NFC_PROTO_MIFARE_MASK | NFC_PROTO_FELICA_MASK | NFC_PROTO_ISO14443_MASK |
		NFC_PROTO_ISO14443_B_MASK | NFC_PROTO_ISO15693_MASK, 0, 0);
	if (!st->ndev)
		return -ENOMEM;
	nci_set_drvdata(st->ndev, st);
	nci_set_parent_dev(st->ndev, dev);
	i2c_set_clientdata(cl, st);
	ret = nci_register_device(st->ndev);
	if (ret)
		nci_free_device(st->ndev);
	return ret;
}

static void st_remove(struct i2c_client *cl)
{
	struct ares_nfc *st = i2c_get_clientdata(cl);

	nci_unregister_device(st->ndev);
	st_close(st->ndev);
	nci_free_device(st->ndev);
}

static const struct of_device_id st_ids[] = {
	{ .compatible = "xiaomi,ares-st21nfc" }, {}
};
MODULE_DEVICE_TABLE(of, st_ids);
static struct i2c_driver st_driver = {
	.driver = { .name = "ares-st21", .of_match_table = st_ids },
	.probe = st_probe, .remove = st_remove,
};
module_i2c_driver(st_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Ares ST21NFC raw I2C NCI transport");
