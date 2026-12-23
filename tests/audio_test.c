/* SPDX-License-Identifier: EUPL-1.2 */
/* audio_test — the Audio device fixtures, ported from the solaros-uxn
 * audio-device branch's core fixtures: envelope stages, looping and
 * one-shot samples, volume, the r/w position port, retriggering, and
 * the note-end vectors. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "uxn2_core.h"

/* The fixtures assert the voice state; include the core TU. */
#include "../vendor/volvelle/host/core/uxn2_core.c"

/* The host test is single-threaded: the guard is a no-op. */
int
uxn_platform_audio_lock(void)
{
	return 0;
}

void
uxn_platform_audio_unlock(void)
{
}

/* The synth is not wired in the unit test; the request records. */
static int synth_requests;
void
uxn_platform_audio_request(void)
{
	++synth_requests;
}

int
main(void)
{
	UxnAudio *v = &audio_voices[0];
	const unsigned rate = 15360; /* a nibble-n stage spans 1024n frames */
	Sint16 block[4096 * 2];
	/* the core allocates the base RAM bank on boot; boot a stub ROM */
	{
		FILE *rom = fopen("audio-test.rom", "wb");
		assert(rom != NULL);
		fputc(0x00, rom), fputc(0x00, rom);
		fclose(rom);
		assert(system_boot((char *)"audio-test.rom", 0));
	}
	memset(ram, 0, 0x10000);
	memset(dev, 0, 0x100);
	for(unsigned i = 0; i < 16; i++) ram[0x300 + i] = i < 8 ? 0xff : 0x00;

	/* Looping note without envelope: full gain, one byte per frame at
	 * pitch 60, wrapping over the 16-byte square sample. */
	poke2(&dev[0x3a], 16), poke2(&dev[0x3c], 0x300);
	dev[0x3e] = 0xff;
	core_deo(0x3f, 60);
	assert(v->playing && v->looping && v->stage == AUDIO_DONE);
	assert(v->gain_q16 == (Sint32)255 << 16 && v->position_q8 == 0);
	assert(uxn_audio_used());
	assert(synth_requests == 1);
	uxn_audio_render(block, 64, rate);
	assert(v->position_q8 == 0 && !v->finished); /* 64 frames = four wraps */
	assert(block[0] == 127 * 255 && block[1] == 32385);
	assert(block[8 * 2] == -128 * 255 && block[8 * 2 + 1] == -32640);
	assert(block[16 * 2] == 127 * 255);

	/* Pitch 72 doubles the byte rate; DEI mirrors the cursor. */
	core_deo(0x3f, 72);
	assert(v->playing && v->note == 72 && v->position_q8 == 0);
	uxn_audio_render(block, 7, rate);
	assert(v->position_q8 == 14 << 8);
	assert(core_dei(0x32) == 0 && dev[0x33] == 14);

	/* Right-side volume zero: only the left output sounds. */
	dev[0x3e] = 0xf0;
	core_deo(0x3f, 60);
	uxn_audio_render(block, 1, rate);
	assert(block[0] == 127 * 255 && block[1] == 0);

	/* Release-only envelope (#0008): zero stages jump straight to the
	 * 50% hold, then the release ramps 128 to 0 over 8192 frames, and
	 * the note-end vector fires once. The vector at 0x100 increments
	 * the byte at 0x200. */
	poke2(&dev[0x38], 0x0008);
	poke2(&dev[0x30], 0x100);
	ram[0x100] = 0xa0, ram[0x101] = 0x02, ram[0x102] = 0x00;
	ram[0x103] = 0x14;
	ram[0x104] = 0x80, ram[0x105] = 0x01;
	ram[0x106] = 0x18;
	ram[0x107] = 0xa0, ram[0x108] = 0x02, ram[0x109] = 0x00;
	ram[0x10a] = 0x15, ram[0x10b] = 0x00;
	core_deo(0x3f, 60);
	assert(v->stage == AUDIO_ATTACK && !v->stage_frames);
	uxn_audio_render(block, 1, rate);
	assert(core_dei(0x34) == 127);
	uxn_audio_render(block, 4095, rate);
	assert(core_dei(0x34) == 64);
	uxn_audio_render(block, 4096, rate);
	assert(!v->playing && v->finished && !core_dei(0x34));
	assert(v->position_q8 >> 8 == 16);
	uxn_cli_audio();
	assert(ram[0x200] == 1 && !v->finished);
	uxn_cli_audio();
	assert(ram[0x200] == 1);

	/* One-shot sample with envelope (#1001: attack 1, release 1): the
	 * sample ends during the 1024-frame attack and releases from the
	 * current gain. */
	poke2(&dev[0x38], 0x1001);
	core_deo(0x3f, 0x80 | 60);
	assert(v->playing && !v->looping && v->stage == AUDIO_ATTACK);
	uxn_audio_render(block, 16, rate);
	assert(v->ended && v->playing && v->stage == AUDIO_RELEASE);
	assert(v->position_q8 == 16 << 8);
	assert(core_dei(0x34) == 3); /* 16 attack frames: 16x16320 >> 16 */
	uxn_audio_render(block, 1100, rate);
	assert(!v->playing && v->finished && !core_dei(0x34));
	uxn_cli_audio();
	assert(ram[0x200] == 2);

	/* Retriggering replaces the running note. */
	core_deo(0x3f, 60);
	uxn_audio_render(block, 10, rate);
	assert(v->position_q8 == 10 << 8 && v->playing);
	core_deo(0x3f, 72);
	assert(v->position_q8 == 0 && v->note == 72 && !v->finished);

	/* Seeking the r/w position port moves the cursor; a DEO2 of the
	 * short stores the high byte, then runs the low-byte handler. */
	core_deo(0x3f, 60); /* one byte per frame */
	dev[0x32] = 0;
	core_deo(0x33, 5);
	assert(v->position_q8 == 5 << 8);
	uxn_audio_render(block, 2, rate);
	assert(v->position_q8 == 7 << 8);
	assert(core_dei(0x32) == 0 && dev[0x33] == 7);
	dev[0x32] = 0;
	core_deo(0x33, 99);
	assert(v->position_q8 == 16 << 8); /* clamped to the length */

	/* A zero-length sample reports a finished note. */
	poke2(&dev[0x3a], 0);
	core_deo(0x3f, 60);
	assert(!v->playing && v->finished);

	/* No live voices render silence. */
	{
		void audio_reset(void);
		audio_reset();
	}
	assert(!uxn_audio_used());
	memset(block, 0x55, sizeof(block));
	uxn_audio_render(block, 4, rate);
	assert(!block[0] && !block[7] && block[8] == 0x5555);

	printf("audio_test: ok\n");
	return 0;
}
