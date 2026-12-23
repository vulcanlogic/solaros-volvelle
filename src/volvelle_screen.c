/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_screen.c — the dual-viewport screen composite. The surface
 * follows the host display dimensions; nothing here hardcodes a board. */
#include "volvelle_screen.h"

#include <stdlib.h>
#include <string.h>

#include "uxn2_core.h"
#include "status_vm.h"

static const solar_os_native_foreground_api_v1_t *screen_bound;

struct volvelle_screen {
	const solar_os_native_foreground_api_v1_t *foreground;
	uint64_t pulse_until_us; /* the attention pulse window */
	bool video_open_done;
	int video_w, video_h;
	int pane_w, pane_h;
	bool strip_visible;
	int pane_base; /* the y offset of the pane in the composite */
	/* The composite in the presenter's native byte-per-pixel format,
	 * allocated surface-sized, plus the strip row scratch. */
	uint8_t *surface;
	size_t surface_size;
	uint16_t palette_rgb565[4];
};

volvelle_screen_t *
volvelle_screen_new(void)
{
	return calloc(1, sizeof(volvelle_screen_t));
}

void
volvelle_screen_bind(volvelle_screen_t *screen,
	const solar_os_native_foreground_api_v1_t *foreground)
{
	screen_bound = foreground;
	if(screen) screen->foreground = foreground;
}

static void
screen_palette_rgb565(volvelle_screen_t *screen)
{
	for(unsigned i = 0; i < 4; ++i) {
		const uint8_t r = (uint8_t)((screen_palette[i] >> 16) & 0xffu);
		const uint8_t g = (uint8_t)((screen_palette[i] >> 8) & 0xffu);
		const uint8_t b = (uint8_t)(screen_palette[i] & 0xffu);
		screen->palette_rgb565[i] = (uint16_t)(((r & 0xf8u) << 8) |
			((g & 0xfcu) << 3) | (b >> 3));
	}
}

bool
volvelle_screen_surface(int *width, int *height)
{
	uint16_t w = 0, h = 0;
	const solar_os_native_foreground_api_v1_t *foreground;
	if(!width || !height) return false;
	*width = 0, *height = 0;
	if(!screen_bound) return false;
	foreground = screen_bound;
	/* Query at call time: the service reads the live gfx surface, so
	 * the answer follows the platform the module runs on. */
	if(!foreground->video_dimensions ||
		foreground->video_dimensions(&w, &h) != SOLAR_OS_NATIVE_OK || !w || !h)
		return false;
	*width = w, *height = h;
	return true;
}

bool
volvelle_screen_apply(volvelle_screen_t *screen)
{
	int w = 0, h = 0;
	if(!screen || !volvelle_screen_surface(&w, &h)) return false;
	screen->pane_base = screen->strip_visible ? VOLVELLE_STATUS_H : 0;
	/* The pane is the surface minus the strip rows; the strip itself
	 * sizes to the surface width. */
	screen->pane_w = w;
	screen->pane_h = h - screen->pane_base;
	if(screen->pane_h <= 0) {
		/* A surface too small for the strip runs without it. */
		screen->strip_visible = false;
		screen->pane_base = 0;
		screen->pane_h = h;
	}
	return true;
}

int
volvelle_screen_pane_width(const volvelle_screen_t *screen)
{
	return screen ? screen->pane_w : 0;
}

int
volvelle_screen_pane_height(const volvelle_screen_t *screen)
{
	return screen ? screen->pane_h : 0;
}

void
volvelle_screen_strip(volvelle_screen_t *screen, bool visible)
{
	if(!screen) return;
	if(screen->strip_visible == visible) return;
	screen->strip_visible = visible;
	(void)volvelle_screen_apply(screen);
	screen->video_open_done = false; /* re-open at the new size */
}

void
volvelle_screen_pulse(volvelle_screen_t *screen, unsigned ms)
{
	if(!screen || !screen->foreground) return;
	screen->pulse_until_us = screen->foreground->time_us() +
		(uint64_t)ms * 1000u;
}

void
volvelle_screen_invalidate(volvelle_screen_t *screen)
{
	if(screen) screen->video_open_done = false;
}

bool
volvelle_screen_present(volvelle_screen_t *screen)
{
	if(!screen || !screen->foreground || !screen->pane_w || !screen->pane_h)
		return false;
	if(!screen->surface || screen->video_w != screen->pane_w ||
		screen->video_h != screen->pane_h + screen->pane_base) {
		const size_t size = (size_t)screen->pane_w *
			(size_t)(screen->pane_h + screen->pane_base);
		uint8_t *surface = realloc(screen->surface, size);
		if(!surface) return false;
		screen->surface = surface;
		screen->surface_size = size;
	}
	if(!screen->video_open_done) {
		screen_palette_rgb565(screen);
		if(screen->foreground->video_open((uint16_t)screen->pane_w,
			(uint16_t)(screen->pane_h + screen->pane_base),
			screen->palette_rgb565, 60) != SOLAR_OS_NATIVE_OK)
			return false;
		screen->video_w = screen->pane_w;
		screen->video_h = screen->pane_h + screen->pane_base;
		screen->video_open_done = true;
	}
	/* The presenter owns the whole surface: the pane first, then the
	 * strip rows over the top when visible. */
	{
		const int pane_stride = screen->pane_w;
		for(int y = 0; y < screen->pane_h; ++y) {
			uint8_t *dst = screen->surface +
				(size_t)(screen->pane_base + y) * pane_stride;
			const int *src = screen_pixels + (size_t)y * pane_stride;
			for(int x = 0; x < pane_stride; ++x)
				dst[x] = (uint8_t)(src[x] & 0xffu);
		}
	}
	if(screen->strip_visible && svm_pixels()) {
		const int strip_h = VOLVELLE_STATUS_H;
		const int strip_w = svm_width() < screen->pane_w ? svm_width() : screen->pane_w;
		const bool pulse = screen->foreground->time_us() <
			screen->pulse_until_us;
		for(int y = 0; y < strip_h; ++y) {
			uint8_t *dst = screen->surface + (size_t)y * screen->pane_w;
			const uint32_t *src = svm_pixels() + (size_t)y * svm_width();
			for(int x = 0; x < strip_w; ++x)
				dst[x] = pulse ? (uint8_t)~src[x]
					: (uint8_t)(src[x] & 0xffu);
			for(int x = strip_w; x < screen->pane_w; ++x)
				dst[x] = (uint8_t)(screen->palette_rgb565[0] & 0xffu);
		}
	}
	return screen->foreground->present(screen->surface,
		screen->surface_size) == SOLAR_OS_NATIVE_OK;
}

void
volvelle_screen_free(volvelle_screen_t *screen)
{
	if(!screen) return;
	free(screen->surface);
	free(screen);
}
