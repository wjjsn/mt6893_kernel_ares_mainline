// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

int main(int argc, char **argv)
{
	int up = argc == 2 && !strcmp(argv[1], "up");
	if (!up && (argc != 2 || strcmp(argv[1], "down")))
		return 2;
	int fd = socket(AF_BLUETOOTH, SOCK_RAW, 1); /* BTPROTO_HCI */
	if (fd < 0 || (ioctl(fd, up ? _IOW('H', 201, int) : _IOW('H', 202, int), 0) && errno != EALREADY)) {
		perror("hci0");
		return 1;
	}
	printf("hci0 %s\n", argv[1]);
	return 0;
}
