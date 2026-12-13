/* SPDX-License-Identifier: GPL-3.0-or-later */
/* iDroid panel link to the ares DRM framebuffer and touchscreen. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define FRAME 0x42464449u
#define POWER 0x57504449u
#define TOUCH 0x43544449u
#define TOUCH_TIME 0x4d544449u
#define KEY 0x594b4449u
#define BRIGHTNESS 0x52424449u
#define SENSOR_RATE 0x52534449u
#define CONSUMER_PAGE 0x0cu
#define MAX_SLOTS 32
#define BACKLIGHT "/sys/class/backlight/ares-panel"

#include "ares-iio.h"

static int backlight = -1;
static unsigned int backlight_max = 2047;

struct viewport {
	unsigned int left, top, width, height;
};

struct finger {
	int x, y;
	bool down, sent, changed;
};

struct touchscreen {
	struct input_absinfo x, y;
	struct finger fingers[MAX_SLOTS];
	int slot;
	bool monotonic;
};

static volatile sig_atomic_t stopped;

static void stop(int signo)
{
	(void)signo;
	stopped = 1;
}

static int read_full(int fd, void *buffer, size_t size)
{
	char *p = buffer;
	while (size) {
		ssize_t count = read(fd, p, size);
		if (count <= 0)
			return -1;
		p += count;
		size -= count;
	}
	return 0;
}

static struct viewport fit(unsigned int width, unsigned int height,
			   unsigned int screen_width, unsigned int screen_height)
{
	struct viewport view = { .width = screen_width, .height = screen_height };
	if (width * screen_height > screen_width * height)
		view.height = screen_width * height / width;
	else
		view.width = screen_height * width / height;
	view.left = (screen_width - view.width) / 2;
	view.top = (screen_height - view.height) / 2;
	return view;
}

static int draw(int fb, const struct fb_fix_screeninfo *fixed,
		const struct viewport *view, uint32_t *pixels,
		unsigned int width, unsigned int height, uint32_t *screen)
{
	size_t stride = fixed->line_length / sizeof(*screen);
	for (unsigned int y = 0; y < view->height; y++) {
		const uint32_t *src = pixels + (size_t)(y * height / view->height) * width;
		uint32_t *dst = screen + (y + view->top) * stride + view->left;
		for (unsigned int x = 0; x < view->width; x++) {
			uint32_t rgba = src[x * width / view->width];
			dst[x] = ((rgba & 0xff) << 16) | (rgba & 0xff00) | ((rgba >> 16) & 0xff);
		}
	}
	return pwrite(fb, screen, fixed->smem_len, 0) == (ssize_t)fixed->smem_len ? 0 : -1;
}

static float coordinate(int value, const struct input_absinfo *range,
			unsigned int screen, unsigned int offset, unsigned int extent)
{
	float fraction = (float)(value - range->minimum) / (range->maximum - range->minimum);
	fraction = (fraction * screen - offset) / extent;
	if (fraction < 0)
		return 0;
	return fraction > 1 ? 1 : fraction;
}

static int send_touch(int panel, struct touchscreen *touch, const struct viewport *view,
		      unsigned int width, unsigned int height, const struct input_event *sample)
{
	bool sent_time = false;
	for (unsigned int i = 0; i < MAX_SLOTS; i++) {
		struct finger *finger = &touch->fingers[i];
		if (!finger->changed || (!finger->sent && !finger->down))
			continue;
		if (!sent_time) {
			uint64_t ns = (uint64_t)sample->input_event_sec * 1000000000 +
				      (uint64_t)sample->input_event_usec * 1000;
			if (!touch->monotonic) ns = 0;
			uint32_t time[] = { TOUCH_TIME, ns, ns >> 32, 0, 0 };
			if (send(panel, time, sizeof(time), MSG_NOSIGNAL) != sizeof(time))
				return -1;
			sent_time = true;
		}
		struct {
			uint32_t magic, slot, phase;
			float x, y;
		} event = {
			TOUCH, i, finger->down ? (finger->sent ? 1 : 0) : 2,
			coordinate(finger->x, &touch->x, width, view->left, view->width),
			coordinate(finger->y, &touch->y, height, view->top, view->height),
		};
		if (send(panel, &event, sizeof(event), MSG_NOSIGNAL) != sizeof(event))
			return -1;
		finger->sent = finger->down;
		finger->changed = false;
	}
	return 0;
}

static void update_touch(struct touchscreen *touch, const struct input_event *event)
{
	if (event->type != EV_ABS)
		return;
	if (event->code == ABS_MT_SLOT) {
		touch->slot = event->value;
		return;
	}
	if (touch->slot < 0 || touch->slot >= MAX_SLOTS)
		return;
	struct finger *finger = &touch->fingers[touch->slot];
	switch (event->code) {
	case ABS_MT_TRACKING_ID:
		finger->down = event->value >= 0;
		break;
	case ABS_MT_POSITION_X:
		finger->x = event->value;
		break;
	case ABS_MT_POSITION_Y:
		finger->y = event->value;
		break;
	default:
		return;
	}
	finger->changed = true;
}

/* iOS's brightness, 16.16 of full: the panel's backlight takes it in its own steps. */
static void set_brightness(uint32_t level)
{
	unsigned int value;
	char text[16];
	int length;

	if (backlight < 0)
		return;
	value = (unsigned int)(((uint64_t)level * backlight_max) >> 16);
	length = snprintf(text, sizeof(text), "%u\n", value);
	if (pwrite(backlight, text, length, 0) != length)
		perror(BACKLIGHT "/brightness");
}

static int send_key(int panel, const struct input_event *input, bool monotonic)
{
	uint32_t usage;
	if (input->type != EV_KEY || (input->value != 0 && input->value != 1))
		return 0;
	switch (input->code) {
	case KEY_POWER: usage = 0x30; break;
	case KEY_VOLUMEUP: usage = 0xe9; break;
	case KEY_VOLUMEDOWN: usage = 0xea; break;
	default: return 0;
	}
	/* Preserve the evdev sample time even when scanout delayed reading the key. */
	uint64_t ns = monotonic ? (uint64_t)input->input_event_sec * 1000000000 +
				  (uint64_t)input->input_event_usec * 1000 : 0;
	uint32_t event[] = { KEY, CONSUMER_PAGE, usage, input->value, ns };
	if (send(panel, event, sizeof(event), MSG_NOSIGNAL) != sizeof(event))
		return -1;
	fprintf(stderr, "key %u %s\n", input->code, input->value ? "down" : "up");
	return 0;
}

static int run(int panel, int fb, int input, int keypad, int power_key,
	       const struct fb_var_screeninfo *var,
	       const struct fb_fix_screeninfo *fixed, struct touchscreen *touch)
{
	start_motion();
	struct pollfd fds[] = {
		{ panel, POLLIN, 0 }, { input, POLLIN, 0 },
		{ keypad, POLLIN, 0 }, { power_key, POLLIN, 0 },
		{ samples[0], POLLIN, 0 },
	};
	struct viewport view = {0};
	int clock_id = CLOCK_MONOTONIC;
	bool key_clock[] = {
		keypad >= 0 && !ioctl(keypad, EVIOCSCLOCKID, &clock_id),
		power_key >= 0 && !ioctl(power_key, EVIOCSCLOCKID, &clock_id),
	};
	uint32_t *pixels = malloc(4096u * 4096u * sizeof(*pixels));
	uint32_t *screen = calloc(1, fixed->smem_len);
	int result = 1;
	if (!pixels || !screen)
		goto out;
	while (!stopped) {
		if (poll(fds, sizeof(fds) / sizeof(fds[0]), -1) < 0)
			break;
		if (fds[4].revents & POLLIN) {
			struct motion_sample sample;
			if (read_full(samples[0], &sample, sizeof(sample))) break;
			uint64_t t = sample.time[1] | ((uint64_t)sample.time[2] << 32);
			bool fused = sample.magic == 0x4d444449;
			unsigned id = fused ? 4 : sample.sensor;
			size_t bytes = fused ? 68 : 40;
			if ((id == 5 || mono_ns() - t < 250000000) && atomic_load(&interval_us[id]) &&
			    send(panel, &sample, bytes, MSG_NOSIGNAL) != (ssize_t)bytes) break;
		}
		for (unsigned int i = 2; i < 4; i++) {
			struct input_event event;
			if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
				fprintf(stderr, "key device %u disconnected\n", i - 1);
				fds[i].fd = -1;
				continue;
			}
			if (fds[i].revents & POLLIN &&
			    (read_full(fds[i].fd, &event, sizeof(event)) ||
			     send_key(panel, &event, key_clock[i - 2])))
				goto out;
		}
		if (fds[0].revents) {
			uint32_t header[4];
			if (read_full(panel, header, sizeof(header)))
				break;
			if (header[0] == SENSOR_RATE) {
				if (header[1] >= 1 && header[1] <= 5)
					atomic_store(&interval_us[header[1]], header[2]);
			} else if (header[0] == BRIGHTNESS) {
				set_brightness(header[1]);
			} else if (header[0] == POWER) {
				if (ioctl(fb, FBIOBLANK, header[1] ? FB_BLANK_UNBLANK : FB_BLANK_POWERDOWN))
					perror("FBIOBLANK");
				else
					fprintf(stderr, "panel power %s\n", header[1] ? "on" : "off");
			} else {
				unsigned int width = header[1], height = header[2];
				if (header[0] != FRAME || !width || !height || width > 4096 || height > 4096)
					break;
				bool first_frame = !view.width;
				view = fit(width, height, var->xres, var->yres);
				if (!view.width || !view.height ||
				    read_full(panel, pixels, width * height * sizeof(*pixels)))
					break;
				memset(screen, 0, fixed->smem_len);
				if (draw(fb, fixed, &view, pixels, width, height, screen)) {
					perror("write framebuffer");
					break;
				}
				if (first_frame)
					fprintf(stderr, "panel frame %u: %ux%u, displayed at %ux%u+%u+%u\n",
						header[3], width, height, view.width, view.height,
						view.left, view.top);
			}
		}
		if (fds[1].revents & POLLIN) {
			struct input_event event;
			if (read_full(input, &event, sizeof(event)))
				break;
			update_touch(touch, &event);
			if (event.type == EV_SYN && event.code == SYN_REPORT && view.width &&
			    send_touch(panel, touch, &view, var->xres, var->yres, &event))
				break;
		}
		if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL))
			break;
	}
	result = stopped ? 0 : 1;
out:
	free(screen);
	free(pixels);
	return result;
}

int main(int argc, char **argv)
{
	if (argc < 2 || argc > 5) {
		fprintf(stderr, "usage: %s TOUCH [PORT [KEYPAD [POWER_KEY]]]\n", argv[0]);
		return 2;
	}
	int port = argc >= 3 ? atoi(argv[2]) : 27042;
	if (port < 1 || port > 65535)
		return 2;
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port),
				    .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fixed;
	struct touchscreen touch = {0};
	int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	int vt = open("/dev/tty1", O_RDWR | O_CLOEXEC);
	int input = open(argv[1], O_RDONLY | O_CLOEXEC);
	int keypad = argc >= 4 && argv[3][0] ? open(argv[3], O_RDONLY | O_CLOEXEC) : -1;
	int power_key = argc >= 5 && argv[4][0] ? open(argv[4], O_RDONLY | O_CLOEXEC) : -1;
	if (argc >= 4 && argv[3][0] && keypad < 0)
		perror(argv[3]);
	if (argc >= 5 && argv[4][0] && power_key < 0)
		perror(argv[4]);
	int panel = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fb < 0 || vt < 0 || input < 0 || panel < 0 ||
	    ioctl(fb, FBIOGET_FSCREENINFO, &fixed) || ioctl(fb, FBIOGET_VSCREENINFO, &var) ||
	    ioctl(input, EVIOCGABS(ABS_MT_POSITION_X), &touch.x) ||
	    ioctl(input, EVIOCGABS(ABS_MT_POSITION_Y), &touch.y) ||
	    connect(panel, (void *)&addr, sizeof(addr))) {
		perror("ares-idroid-panel");
		return 1;
	}
	if (var.bits_per_pixel != 32 || var.red.offset != 16 || var.green.offset != 8 ||
	    var.blue.offset || var.xoffset || var.yoffset || fixed.line_length % 4 ||
	    fixed.line_length < var.xres * 4 || fixed.smem_len < var.yres * fixed.line_length ||
	    touch.x.minimum >= touch.x.maximum || touch.y.minimum >= touch.y.maximum) {
		fputs("ares-idroid-panel: unsupported framebuffer or touch geometry\n", stderr);
		return 1;
	}
	backlight = open(BACKLIGHT "/brightness", O_WRONLY | O_CLOEXEC);
	if (backlight >= 0) {
		int file = open(BACKLIGHT "/max_brightness", O_RDONLY | O_CLOEXEC);
		char text[16] = {0};
		if (file >= 0) {
			ssize_t count = read(file, text, sizeof(text) - 1);
			close(file);
			if (count > 0)
				backlight_max = (unsigned int)strtoul(text, NULL, 10);
		}
		if (!backlight_max) {
			close(backlight);
			backlight = -1;
		}
	} else {
		perror(BACKLIGHT);
	}
	int input_clock = CLOCK_MONOTONIC;
	touch.monotonic = !ioctl(input, EVIOCSCLOCKID, &input_clock);
	struct sigaction action = { .sa_handler = stop };
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	if (ioctl(vt, KDSETMODE, KD_GRAPHICS)) {
		perror("KD_GRAPHICS");
		return 1;
	}
	int result = run(panel, fb, input, keypad, power_key, &var, &fixed, &touch);
	ioctl(vt, KDSETMODE, KD_TEXT);
	return result;
}
