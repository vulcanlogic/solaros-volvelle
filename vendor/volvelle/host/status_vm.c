/* SPDX-License-Identifier: EUPL-1.2 */
/*
 * status_vm.c — the status-chrome VM instance: the portable core with
 * prefixed symbols (VOLVELLE_INSTANCE_PREFIX=st_, src/core/instance.h).
 * The prefix stays defined for this whole translation unit, so every
 * mapped symbol glues correctly; the host calls the svm_* wrappers.
 * No audio, no AgentTest: the strip needs System/Screen/File/Datetime.
 */
#define VOLVELLE_INSTANCE_PREFIX st_
#define VOLVELLE_NO_AUDIO
#include <stdio.h>
#include "core/uxn2_core.h"

#include "status_vm.h"

/*
@|Status-vm wrappers ------------------------------------------------- */

int
svm_boot(const char *rom_path)
{
	/* the keyring is excluded from every mount, chrome's full-tree
	   mount included (SPEC.md §3) */
	st_core_hide_prefix("state/keyring");
	st_core_hide_prefix(".kv");
	return system_boot((char *)rom_path, 0);
}

int
svm_reboot(unsigned int soft)
{
	return system_reboot(soft);
}

void
svm_resize(int width, int height)
{
	screen_resize(width, height);
}

void
svm_update(void)
{
	screen_update();
}

void
svm_eval_reset(void)
{
	uxn_eval(0x100);
}

void
svm_set_frame_cb(void (*redraw)(void), void (*resize)(int width, int height))
{
	core_set_frame_cb(redraw, resize);
}

int
svm_width(void)
{
	return screen_width;
}

int
svm_height(void)
{
	return screen_height;
}

int
svm_reqdraw(void)
{
	return screen_reqdraw;
}

int
svm_vector(void)
{
	return screen_vector;
}

void
svm_wake(void)
{
	/* force a redraw/wake cycle for the resident strip */
	screen_reqdraw = 1;
	screen_update();
}

const uint32_t *
svm_pixels(void)
{
	return (const uint32_t *)screen_pixels;
}

uint8_t
svm_halted(void)
{
	return dev[0x0f];
}

void
svm_dump_state(void)
{
}

void
svm_controller_down(uint8_t mask)
{
	controller_down(mask);
}

void
svm_controller_up(uint8_t mask)
{
	controller_up(mask);
}

void
svm_controller_key(uint8_t key)
{
	controller_key(key);
}

void
svm_mouse_down(uint8_t mask)
{
	mouse_down(mask);
}

void
svm_mouse_up(uint8_t mask)
{
	mouse_up(mask);
}

void
svm_mouse_pos(uint16_t x, uint16_t y)
{
	mouse_pos(x, y);
}
