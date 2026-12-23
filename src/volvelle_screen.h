/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_screen.h — the dual-viewport screen composite for the
 * volvelle app (launcher.md §1.1). The status strip (VM #1, W x 16) and
 * the foreground pane (VM #2, W x (H-16)) share one presenter surface.
 * The presenter takes one format for the whole surface, so the app owns
 * the conversion and the strip placement; ROMs still see exact Varvara
 * semantics per VM.
 *
 * The surface dimensions come from the host display through
 * foreground->video_dimensions at every surface query. No Volvelle or
 * board number is hardcoded: the composite follows the SolarOS screen
 * dimensions of the platform it runs on.
 */
#ifndef VOLVELLE_SCREEN_H
#define VOLVELLE_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#include "solar_os_native_app_abi.h"

/* The strip height is the one Volvelle number here (launcher.md §1.1:
 * the W x 16 chrome strip). */
#define VOLVELLE_STATUS_H 16

typedef struct volvelle_screen volvelle_screen_t;

/* Creates the screen state (no device open yet). */
volvelle_screen_t *volvelle_screen_new(void);

/* Binds the foreground API. */
void volvelle_screen_bind(volvelle_screen_t *screen,
	const solar_os_native_foreground_api_v1_t *foreground);

/* Reads the host display surface. Returns false when the foreground
 * service is absent or reports no usable dimensions; the app then
 * reports honest unavailability. */
bool volvelle_screen_surface(int *width, int *height);

/* Sizes the VM #2 pane to the host surface minus the strip when the
 * strip is visible, or the full surface otherwise. */
bool volvelle_screen_apply(volvelle_screen_t *screen);

/* The pane width and height the ROMs read back. */
int volvelle_screen_pane_width(const volvelle_screen_t *screen);
int volvelle_screen_pane_height(const volvelle_screen_t *screen);

/* Marks the strip visible (full shell) or hidden (single ROM and the
 * Alt+Space toggle). */
void volvelle_screen_strip(volvelle_screen_t *screen, bool visible);

/* Submits one frame. The caller renders the strip first (svm_update);
 * this copies the strip rows and the pane into the composite. */
bool volvelle_screen_present(volvelle_screen_t *screen);

/* Requests a visual attention pulse: the strip inverts for the given
 * duration (the no-actuator fulfillment, notifications.md §6). */
void volvelle_screen_pulse(volvelle_screen_t *screen, unsigned ms);

/* Re-opens the device after resume or a palette change. */
void volvelle_screen_invalidate(volvelle_screen_t *screen);

void volvelle_screen_free(volvelle_screen_t *screen);

#endif
