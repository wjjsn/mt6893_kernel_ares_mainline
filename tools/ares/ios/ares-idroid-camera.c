// SPDX-License-Identifier: GPL-3.0-or-later
/* Single-planar NV12 capture, one iDroid camera session at a time. */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int emit(int fd, const void *data, size_t size)
{
	const char *p = data;
	while (size) {
		ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return -1;
		p += n;
		size -= n;
	}
	return 0;
}

static int frame(int fd, uint8_t tag, uint64_t ns, const uint8_t *data,
		 size_t bytes, unsigned w, unsigned h, unsigned stride)
{
	unsigned rows = h + h/2;
	if (stride < w || bytes < (uint64_t)(rows-1)*stride+w) return -1;
	if (emit(fd, &tag, 1) || emit(fd, &ns, 8)) return -1;
	if (stride == w) return emit(fd, data, (size_t)w*rows);
	for (unsigned y = 0; y < rows; y++)
		if (emit(fd, data + (size_t)y*stride, w)) return -1;
	return 0;
}

static void capture(int fd, int cam, unsigned w, unsigned h)
{
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	struct v4l2_format fmt = {.type = type, .fmt.pix = {.width = w, .height = h,
		.pixelformat = V4L2_PIX_FMT_NV12, .field = V4L2_FIELD_NONE}};
	struct v4l2_pix_format *p = &fmt.fmt.pix;
	struct v4l2_requestbuffers req = {.type = type, .memory = V4L2_MEMORY_MMAP, .count = 4};
	struct { void *addr; size_t len; } maps[VIDEO_MAX_FRAME] = {0};
	if (ioctl(cam, VIDIOC_S_FMT, &fmt) || p->pixelformat != V4L2_PIX_FMT_NV12 ||
	    p->width != w || p->height != h || p->field != V4L2_FIELD_NONE ||
	    ioctl(cam, VIDIOC_REQBUFS, &req) || !req.count || req.count > VIDEO_MAX_FRAME) {
		fprintf(stderr, "camera: need %ux%u NV12 mmap capture\n", w, h);
		return;
	}
	for (unsigned i = 0; i < req.count; i++) {
		struct v4l2_buffer b = {.type = type, .memory = req.memory, .index = i};
		if (ioctl(cam, VIDIOC_QUERYBUF, &b)) goto done;
		void *map = mmap(NULL, b.length, PROT_READ|PROT_WRITE, MAP_SHARED, cam, b.m.offset);
		if (map == MAP_FAILED) goto done;
		maps[i].addr = map;
		maps[i].len = b.length;
		if (ioctl(cam, VIDIOC_QBUF, &b)) goto done;
	}
	if (ioctl(cam, VIDIOC_STREAMON, &type)) goto done;
	uint32_t sizes[] = {w,h,w,h};
	uint8_t tag = 0;
	struct pollfd fds[] = {{cam,POLLIN,0},{fd,POLLIN,0}};
	if (emit(fd, sizes, sizeof(sizes))) goto stop;
	while (poll(fds, 2, 5000) > 0) {
		if ((fds[0].revents|fds[1].revents) & (POLLERR|POLLHUP|POLLNVAL)) break;
		if (fds[1].revents && (read(fd, &tag, 1) != 1 || tag != 1)) break;
		if (!fds[0].revents) continue;
		struct v4l2_buffer b = {.type = type, .memory = req.memory};
		if (ioctl(cam, VIDIOC_DQBUF, &b) || b.index >= req.count || b.bytesused > maps[b.index].len) break;
		if (!(b.flags & V4L2_BUF_FLAG_ERROR)) {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			if (frame(fd, tag, (uint64_t)ts.tv_sec*1000000000+ts.tv_nsec,
				  maps[b.index].addr, b.bytesused, w, h, p->bytesperline)) break;
			tag = 0;
		}
		if (ioctl(cam, VIDIOC_QBUF, &b)) break;
	}
stop:
	ioctl(cam, VIDIOC_STREAMOFF, &type);
done:
	for (unsigned i = 0; i < req.count; i++)
		if (maps[i].len) munmap(maps[i].addr, maps[i].len);
}

int main(int argc, char **argv)
{
	unsigned w, h;
	char extra;
	if (argc != 4 || sscanf(argv[1], "%ux%u%c", &w, &h, &extra) != 2 ||
	    w < 2 || h < 2 || w > 4096 || h > 4096 || (w|h)&1 || w*h > 4096*3072) return 2;
	struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "camera.sock"};
	int ls = socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0);
	umask(0077);
	struct stat st;
	if (!lstat(addr.sun_path, &st) && S_ISSOCK(st.st_mode) && st.st_uid == getuid()) unlink(addr.sun_path);
	if (ls < 0 || bind(ls, (void *)&addr, sizeof(addr)) || listen(ls, 2)) return 1;
	for (;;) {
		int fd = accept(ls, NULL, NULL);
		if (fd < 0) return 1;
		struct timeval timeout = {.tv_sec = 3};
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
		uint8_t id;
		if (read(fd, &id, 1) == 1 && (id == 5 || id == 7)) {
			const char *path = argv[id == 5 ? 2 : 3];
			int cam = open(path, O_RDWR|O_NONBLOCK|O_CLOEXEC);
			if (cam >= 0) { capture(fd, cam, w, h); close(cam); }
			else perror(path);
		}
		close(fd);
	}
}
