// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#define main panel_main
#include "ares-idroid-panel.c"
#undef main
#define main camera_main
#include "ares-idroid-camera.c"
#undef main
#define main audio_main
#include "ares-idroid-audio.c"
#undef main

static unsigned written;
int pcm_writei(struct pcm *pcm, const void *buf, unsigned count)
{
	(void)pcm;
	const int16_t *p = buf;
	if (count > 73) count = 73;
	for (unsigned i = 0; i < count; i++) {
		assert(p[2*i] == (int)(written+i) && p[2*i+1] == -8192);
	}
	written += count;
	return count;
}

int main(void)
{
	_Static_assert(sizeof(struct motion_sample) == 68, "IDTM + IDDM");
	struct iio_source src;
	float a[3], m[10], gyro[] = {0,0,1.57079633f};
	assert(iio_open(&src, ".", "accel"));
	assert(iio_xyz(&src, 1, a));
	assert(fabsf(a[1]+1) < .001f && orientation(a,0) == 1);
	struct attitude q = {0};
	assert(fuse(&q, 1, a, gyro, m));
	assert(fabsf(m[8]) < .001f && fabsf(m[9]) < .001f);
	q.at = 0;
	for (int i=0; i<=100; i++) assert(fuse(&q, 1+i*10000000, (float[]){0,0,-1}, gyro,m));
	assert(fabsf(m[2]-.707107f) < .0001f && fabsf(m[3]-.707107f) < .0001f);
	assert(orientation((float[]){0,0,-1},1) == 5);
	int f[2];
	assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
	uint8_t image[] = {1,2,99,99,3,4,99,99,5,6}, wire[15];
	assert(frame(f[0],1,42,image,9,2,2,4) < 0);
	assert(!frame(f[0],1,42,image,10,2,2,4));
	assert(!receive(f[1],wire,sizeof(wire)));
	assert(!memcmp(wire,(uint8_t[]){1,42,0,0,0,0,0,0,0,1,2,3,4,5,6},15));
	uint32_t header[] = {0x55414449,48000,2,16};
	int16_t stereo[960];
	for (int i=0; i<480; i++) { stereo[i*2]=i*4; stereo[i*2+1]=-32768; }
	atomic_store(&gain,8192);
	assert(!emit(f[0],header,sizeof(header)) && !emit(f[0],stereo,sizeof(stereo)));
	close(f[0]);
	assert(!play(f[1],NULL) && written == 480);
	puts("PASS: IIO matrix/scale, orientation, gravity removal, 90 degree yaw, NV12 stride/shutter, PCM gain/partial writes");
}
