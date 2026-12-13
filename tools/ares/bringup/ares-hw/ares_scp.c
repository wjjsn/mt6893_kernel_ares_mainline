// SPDX-License-Identifier: GPL-2.0-only
/* Passive NanoHub FIFO observation. Never acknowledge or modify SCP memory. */
#include <linux/module.h>
#include <linux/of_address.h>
#include <linux/io.h>
#include <linux/unaligned.h>

#define EVENT_SIZE 44
#define HEADER_SIZE 16
#define CAPACITY round_down((SZ_1M - HEADER_SIZE), 4)
static void __iomem *fifo;

static int sample_get(char *buf, const struct kernel_param *kp)
{
	u32 rp = readl(fifo), wp = readl(fifo + 4), size = readl(fifo + 8);
	u8 event[EVENT_SIZE];
	int len = scnprintf(buf, PAGE_SIZE, "rp=%u wp=%u size=%u", rp, wp, size);

	if (size != rounddown(CAPACITY, EVENT_SIZE) || rp > size || wp > size ||
	    rp % EVENT_SIZE || wp % EVENT_SIZE)
		return len + scnprintf(buf + len, PAGE_SIZE - len, " invalid\n");
	if (rp == wp)
		return len + scnprintf(buf + len, PAGE_SIZE - len, " empty\n");
	memcpy_fromio(event, fifo + HEADER_SIZE + (wp ?: size) - EVENT_SIZE, EVENT_SIZE);
	if (wp != readl(fifo + 4))
		return -EAGAIN;
	return len + scnprintf(buf + len, PAGE_SIZE - len,
		" type=%u action=%u ts=%llu raw=%d,%d,%d\n", event[0], event[1],
		get_unaligned_le64(event + 4), (s32)get_unaligned_le32(event + 12),
		(s32)get_unaligned_le32(event + 16), (s32)get_unaligned_le32(event + 20));
}
static const struct kernel_param_ops sample_ops = { .get = sample_get };
module_param_cb(sample, &sample_ops, NULL, 0400);

static int __init scp_init(void)
{
	struct device_node *np __free(device_node) = of_find_node_by_path("/scp@10700000");
	struct device_node *mem __free(device_node) = of_find_compatible_node(NULL, NULL, "mediatek,SCP-reserved");
	struct resource r;
	u32 tbl[6];

	if (!np || !mem || !of_property_read_bool(mem, "no-map") ||
	    of_address_to_resource(mem, 0, &r) || resource_size(&r) != 5 * SZ_1M ||
	    of_property_read_u32_array(np, "scp_mem_tbl", tbl, ARRAY_SIZE(tbl)))
		return -ENODEV;
	/* OS1 table: empty slot, VOW, then 1 MiB sensor memory. */
	if (tbl[0] || tbl[1] || tbl[2] != 1 || tbl[3] != 0x4a700 || tbl[4] != 2 || tbl[5] != SZ_1M)
		return -EINVAL;
	fifo = ioremap(r.start + tbl[3], SZ_1M);
	return fifo ? 0 : -ENOMEM;
}
module_init(scp_init);
MODULE_DESCRIPTION("Ares SCP NanoHub read-only FIFO diagnostics");
MODULE_LICENSE("GPL");
