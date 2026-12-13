// SPDX-License-Identifier: GPL-2.0-only
#include <fcntl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const struct sensor {
	const char *name, *bus;
	unsigned addr, reg, id;
} sensors[] = {
	{"gc02m1", "/dev/i2c-8", 0x37, 0xf0, 0x02e0},
	{"imx355", "/dev/i2c-8", 0x1a, 0x0016, 0x0355},
	{"ov16a1q", "/dev/i2c-4", 0x10, 0x300b, 0x1641},
	{"ov64b40", "/dev/i2c-2", 0x10, 0x300b, 0x6442},
};

static int identify(const struct sensor *s)
{
	unsigned char id[2];
	int fd = open(s->bus, O_RDWR);
	if (fd < 0 || ioctl(fd, I2C_SLAVE, s->addr)) {
		perror(s->bus);
		return 1;
	}
	for (int i = 0; i < 2; i++) {
		unsigned char reg[] = { (s->reg + i) >> 8, s->reg + i };
		int skip = s->addr == 0x37;
		struct i2c_msg msgs[] = {
			{s->addr, 0, 2 - skip, reg + skip}, {s->addr, I2C_M_RD, 1, id + i},
		};
		struct i2c_rdwr_ioctl_data xfer = {msgs, 2};
		if (ioctl(fd, I2C_RDWR, &xfer) != 2) {
			perror(s->name);
			return 1;
		}
	}
	unsigned actual = id[0] * 256 + id[1];
	printf("%s %s@%02x id=%04x expected=%04x\n", s->name, s->bus, s->addr, actual, s->id);
	return actual != s->id;
}

int main(int argc, char **argv)
{
	for (unsigned i = 0; i < sizeof(sensors)/sizeof(*sensors); i++)
		if (argc == 2 && !strcmp(argv[1], sensors[i].name))
			return identify(sensors + i);
	fputs("camera-id gc02m1|imx355|ov16a1q|ov64b40\n", stderr);
	return 2;
}
