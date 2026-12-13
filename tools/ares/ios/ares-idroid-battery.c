/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Forward Linux power-supply readings to the iDroid battery socket. */
#include <glob.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static const char gauge[] = "/sys/class/power_supply/bq27z561-0";

static int property(const char *device, const char *name, char *value, size_t size)
{
	char path[256];
	snprintf(path, sizeof(path), "%s/%s", device, name);
	FILE *file = fopen(path, "r");
	if (!file)
		return -1;
	char *line = fgets(value, size, file);
	fclose(file);
	if (!line)
		return -1;
	value[strcspn(value, "\n")] = '\0';
	return 0;
}

static int number(const char *device, const char *name, int fallback)
{
	char value[64];
	int n;
	return !property(device, name, value, sizeof(value)) && sscanf(value, "%d", &n) == 1
		? n : fallback;
}

static int online(void)
{
	/* The platform suffix of the MT6360 charger is allocated at probe time. */
	glob_t paths = {0};
	int plugged = 0;
	if (!glob("/sys/class/power_supply/mt6360-chg*", 0, NULL, &paths)) {
		for (size_t i = 0; i < paths.gl_pathc; i++)
			plugged |= number(paths.gl_pathv[i], "online", 0) > 0;
	}
	globfree(&paths);
	return plugged;
}

static int battery_status(void)
{
	char status[32];
	if (property(gauge, "status", status, sizeof(status)))
		return 1;
	if (!strcmp(status, "Charging"))
		return 2;
	if (!strcmp(status, "Discharging"))
		return 3;
	if (!strcmp(status, "Not charging"))
		return 4;
	if (!strcmp(status, "Full"))
		return 5;
	return 1;
}

int main(int argc, char **argv)
{
	struct sockaddr_un address = { .sun_family = AF_UNIX };
	if (argc != 2 || strlen(argv[1]) >= sizeof(address.sun_path)) {
		fprintf(stderr, "usage: %s SOCKET\n", argv[0]);
		return 2;
	}
	strcpy(address.sun_path, argv[1]);
	int fd = -1;
	int32_t last[10] = {0};
	for (;;) {
		int percent = number(gauge, "capacity", -1);
		if (percent < 0 || percent > 100) {
			sleep(1);
			continue;
		}
		if (fd < 0) {
			fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			if (fd < 0 || connect(fd, (void *)&address, sizeof(address))) {
				if (fd >= 0)
					close(fd);
				fd = -1;
				usleep(100000);
				continue;
			}
			last[0] = 0;
		}

		int charge = number(gauge, "charge_now", -1);
		/* IDBT, followed by the nine little-endian fields in kernel/hostlink.h. */
		int32_t report[] = {
			0x54424449, percent, battery_status(), online() ? 2 : 0,
			number(gauge, "present", 1), number(gauge, "temp", 0),
			number(gauge, "voltage_now", 0) / 1000,
			number(gauge, "current_now", 0) / 1000,
			charge < 0 ? -1 : charge / 1000, number(gauge, "cycle_count", -1),
		};
		if (memcmp(last, report, sizeof(report))) {
			if (send(fd, report, sizeof(report), MSG_NOSIGNAL) != sizeof(report)) {
				close(fd);
				fd = -1;
				continue;
			}
			if (last[0] == 0 || last[1] != report[1] || last[2] != report[2] || last[3] != report[3])
				fprintf(stderr, "battery %d%% status=%d plugged=%d\n", report[1], report[2], report[3]);
			memcpy(last, report, sizeof(report));
		}
		struct pollfd peer = { .fd = fd };
		if (poll(&peer, 1, 2000) > 0 && peer.revents & (POLLHUP | POLLERR)) {
			close(fd);
			fd = -1;
		}
	}
}
