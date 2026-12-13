// SPDX-License-Identifier: GPL-3.0-or-later
/* iDroid's IDAU output to an explicitly selected, already routed ALSA PCM. */
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <tinyalsa/pcm.h>
#include <unistd.h>

static atomic_uint gain = 0;

static int receive(int fd, void *ptr, size_t bytes)
{
	return recv(fd, ptr, bytes, MSG_WAITALL) == (ssize_t)bytes ? 0 : -1;
}

static void *volume(void *unused)
{
	(void)unused;
	struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "volume.sock"};
	for (;;) {
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd >= 0 && !connect(fd, (void *)&addr, sizeof(addr))) {
			struct { uint32_t magic; float value; } msg;
			while (!receive(fd, &msg, sizeof(msg))) {
				if (msg.magic != 0x4c564449 || !isfinite(msg.value) || msg.value < 0 || msg.value > 1) break;
				atomic_store(&gain, (unsigned)(msg.value * msg.value * 32768));
			}
			atomic_store(&gain, 0);
		}
		if (fd >= 0) close(fd);
		sleep(1);
	}
	return NULL;
}

static int play(int fd, struct pcm *pcm)
{
	uint32_t hdr[4];
	if (receive(fd, hdr, sizeof(hdr)) || hdr[0] != 0x55414449 || hdr[1] != 48000 ||
	    hdr[2] != 2 || hdr[3] != 16) return -1;
	int16_t data[480 * 2];
	while (!receive(fd, data, sizeof(data))) {
		int level = atomic_load(&gain);
		for (unsigned i = 0; i < 960; i++) data[i] = (int32_t)data[i] * level / 32768;
		for (int off = 0; off < 480;) {
			int n = pcm_writei(pcm, data + 2*off, 480-off);
			if (n <= 0) return -1;
			off += n;
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	unsigned card, device;
	char extra;
	if (argc != 2 || sscanf(argv[1], "/dev/snd/pcmC%uD%up%c", &card, &device, &extra) != 2) return 2;
	struct pcm_config cfg = {.channels = 2, .rate = 48000, .format = PCM_FORMAT_S16_LE,
		.period_size = 480, .period_count = 4, .start_threshold = 960};
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(27043),
		.sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	pthread_t thread;
	if (pthread_create(&thread, NULL, volume, NULL)) return 1;
	for (;;) {
		int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd >= 0 && !connect(fd, (void *)&addr, sizeof(addr))) {
			struct pcm *pcm = pcm_open(card, device, PCM_OUT, &cfg);
			if (!pcm || !pcm_is_ready(pcm)) {
				fprintf(stderr, "PCM open: %s\n", pcm ? pcm_get_error(pcm) : "allocation failed");
			} else if (play(fd, pcm)) {
				fprintf(stderr, "IDAU/PCM playback failed: %s\n", pcm_get_error(pcm));
			}
			if (pcm) pcm_close(pcm);
		}
		if (fd >= 0) close(fd);
		sleep(2);
	}
}
