// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <stdio.h>
#include <tinyalsa/pcm.h>

int main(int argc, char **argv)
{
	unsigned card, device;
	char extra;
	struct pcm_config cfg = {.channels = 2, .rate = 48000, .format = PCM_FORMAT_S16_LE,
		.period_size = 480, .period_count = 4, .start_threshold = 960};
	int16_t silence[960] = {0};
	if (argc != 2 || sscanf(argv[1], "/dev/snd/pcmC%uD%up%c", &card, &device, &extra) != 2)
		return 2;
	struct pcm *pcm = pcm_open(card, device, PCM_OUT, &cfg);
	if (!pcm)
		return 1;
	int frames = 0;
	while (pcm_is_ready(pcm) && frames < 48000) {
		int n = pcm_writei(pcm, silence, 48000 - frames < 480 ? 48000 - frames : 480);
		if (n <= 0)
			break;
		frames += n;
	}
	printf("PCM: accepted %d/48000 silent frames %s\n", frames, frames == 48000 ? "" : pcm_get_error(pcm));
	pcm_close(pcm);
	return frames != 48000;
}
