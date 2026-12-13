// SPDX-License-Identifier: GPL-3.0-or-later
/* IIO direct-mode reads can sleep for a conversion. Never block touch on them. */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>

struct motion_sample {
	uint32_t time[5], magic;
	union {
		struct { uint32_t sensor; float xyz[3]; };
		struct { float motion[10]; uint32_t reserved; };
	};
};

static atomic_uint interval_us[6];
static int samples[2] = {-1, -1};
static const char *const channels[] = {NULL, "accel", "anglvel", "magn"};

static uint64_t mono_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static bool iio_value(int dir, const char *name, float *v)
{
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return false;
	char buf[64], *end;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) return false;
	buf[n] = 0;
	*v = strtof(buf, &end);
	return end != buf && isfinite(*v);
}

struct iio_source {
	int dir;
	float matrix[9];
};

static bool iio_open(struct iio_source *s, const char *base, const char *channel)
{
	char path[256], name[64];
	for (int i = 0; i < 64; i++) {
		snprintf(path, sizeof(path), "%s/iio:device%d", base, i);
		int dir = open(path, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
		if (dir < 0) continue;
		snprintf(name, sizeof(name), "in_%s_x_raw", channel);
		if (faccessat(dir, name, R_OK, 0)) { close(dir); continue; }
		*s = (struct iio_source){dir, {1,0,0, 0,1,0, 0,0,1}};
		snprintf(name, sizeof(name), "in_%s_mount_matrix", channel);
		int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
		if (fd < 0) fd = openat(dir, "mount_matrix", O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			FILE *f = fdopen(fd, "r");
			if (!f) { close(fd); close(dir); continue; }
			int k = 0;
			while (k < 9 && fscanf(f, " %f%*[,; ]", &s->matrix[k]) == 1 && isfinite(s->matrix[k])) k++;
			fclose(f);
			if (k != 9) { close(dir); continue; }
		}
		fprintf(stderr, "motion: %s via %s\n", channel, path);
		return true;
	}
	s->dir = -1;
	return false;
}

static bool iio_xyz(const struct iio_source *s, unsigned id, float out[3])
{
	float v[3];
	for (int i = 0; i < 3; i++) {
		char name[64];
		float scale, raw;
		snprintf(name, sizeof(name), "in_%s_%c_raw", channels[id], 'x'+i);
		if (!iio_value(s->dir, name, &raw)) return false;
		snprintf(name, sizeof(name), "in_%s_%c_scale", channels[id], 'x'+i);
		if (!iio_value(s->dir, name, &scale)) {
			snprintf(name, sizeof(name), "in_%s_scale", channels[id]);
			if (!iio_value(s->dir, name, &scale)) return false;
		}
		/* m/s² -> negative g, rad/s unchanged, gauss -> microtesla. */
		v[i] = raw * scale * (id == 1 ? -1.f/9.80665f : id == 3 ? 100.f : 1.f);
	}
	for (int i = 0; i < 3; i++) {
		const float *m = s->matrix + i*3;
		out[i] = m[0]*v[0] + m[1]*v[1] + m[2]*v[2];
		if (!isfinite(out[i])) return false;
	}
	return true;
}

static int orientation(const float v[3], int held)
{
	float x = v[0], y = v[1], z = v[2], xy = x*x+y*y, g = xy+z*z;
	if (g < .64f || g > 1.44f) return held;
	if (z*z > .81f*g) return z < 0 ? 5 : 6;
	if (xy <= .25f*g) return held;
	float axes[] = {0,-y,y,-x,x};
	if (held >= 1 && held <= 4 && axes[held] > 0 && axes[held]*axes[held] >= xy*.25f) return held;
	return fabsf(x) > fabsf(y) ? (x < 0 ? 3 : 4) : (y < 0 ? 1 : 2);
}

/* Device-to-world quaternion. Correct roll and pitch with gravity; yaw is relative. */
struct attitude { uint64_t at; float x,y,z,w; };

static bool fuse(struct attitude *q, uint64_t now, const float a[3], const float r[3], float m[10])
{
	float g = sqrtf(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);
	if (!q->at || now-q->at > 250000000) {
		if (g < .8f || g > 1.2f) return false;
		*q = (struct attitude){now,-a[1],a[0],0,g-a[2]};
		if (q->w < .00001f) *q = (struct attitude){now,1,0,0,0};
	} else {
		float x=q->x, y=q->y, z=q->z, w=q->w, dt=(now-q->at)*.5e-9f;
		float u=2*(x*z-w*y), v=2*(y*z+w*x), t=1-2*(x*x+y*y);
		float i=r[0], j=r[1], k=r[2];
		if (g > .85f && g < 1.15f) {
			i += 2*(a[2]*v-a[1]*t)/g;
			j += 2*(a[0]*t-a[2]*u)/g;
			k += 2*(a[1]*u-a[0]*v)/g;
		}
		q->x += dt*(w*i+y*k-z*j);
		q->y += dt*(w*j+z*i-x*k);
		q->z += dt*(w*k+x*j-y*i);
		q->w -= dt*(x*i+y*j+z*k);
		q->at = now;
	}
	float n = sqrtf(q->x*q->x+q->y*q->y+q->z*q->z+q->w*q->w);
	if (!(n > 0) || !isfinite(n)) { q->at = 0; return false; }
	m[0] = (q->x /= n); m[1] = (q->y /= n); m[2] = (q->z /= n); m[3] = (q->w /= n);
	memcpy(m+4,r,3*sizeof(float));
	m[7] = a[0]+2*(q->x*q->z-q->w*q->y);
	m[8] = a[1]+2*(q->y*q->z+q->w*q->x);
	m[9] = a[2]+1-2*(q->x*q->x+q->y*q->y);
	return true;
}

static void *motion_worker(void *arg)
{
	struct iio_source *src = arg;
	uint64_t next[6] = {0};
	int held = 0;
	struct attitude q = {0};
	for (;;) {
		float values[4][3];
		bool ready[4] = {0};
		unsigned delay = 50000;
		for (unsigned id = 1; id <= 5; id++) {
			unsigned us = atomic_load(&interval_us[id]);
			unsigned channel = id >= 4 ? 1 : id;
			if (src[channel].dir < 0 || (id == 4 && src[2].dir < 0)) continue;
			if (!us) { if (id == 5) held = 0; if (id == 4) q.at = 0; next[id] = 0; continue; }
			uint64_t now = mono_ns();
			if (us < 10000) us = 10000;
			if (now >= next[id]) {
				struct motion_sample s = {.magic = 0x4e534449, .sensor = id};
				next[id] = now + (uint64_t)us*1000;
				for (unsigned c = channel; c <= (id == 4 ? 2 : channel); c++)
					if (!ready[c]) ready[c] = iio_xyz(&src[c], c, values[c]);
				if (!ready[channel] || (id == 4 && !ready[2])) { next[id] = now + 1000000000; continue; }
				if (id == 4) {
					s.magic = 0x4d444449;
					if (!fuse(&q, mono_ns(), values[1], values[2], s.motion)) continue;
				} else memcpy(s.xyz, values[channel], sizeof(s.xyz));
				int o = held;
				if (id == 5) {
					o = orientation(s.xyz, held);
					if (o == held) continue;
					s.xyz[0] = o; s.xyz[1] = s.xyz[2] = 0;
				}
				uint64_t ns = mono_ns();
				s.time[0] = TOUCH_TIME; s.time[1] = ns; s.time[2] = ns >> 32;
				if (write(samples[1], &s, sizeof(s)) == sizeof(s)) held = o;
			}
			uint64_t left = (next[id]-now)/1000;
			if (left < delay) delay = left;
		}
		usleep(delay ? delay : 1);
	}
	return NULL;
}

static void start_motion(void)
{
	static struct iio_source src[4];
	bool found = false;
	for (int i = 1; i <= 3; i++) found |= iio_open(&src[i], "/sys/bus/iio/devices", channels[i]);
	if (!found || pipe(samples)) return;
	fcntl(samples[1], F_SETFL, O_NONBLOCK);
	pthread_t thread;
	if (!pthread_create(&thread, NULL, motion_worker, src)) pthread_detach(thread);
}
