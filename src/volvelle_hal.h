/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_hal.h — the SolarOS input to Varvara event table
 * (docs/platform_solaros.md "HAL"). Pure logic over the foreground key
 * record, so the host tests run it without the firmware. */
#ifndef VOLVELLE_HAL_H
#define VOLVELLE_HAL_H

#include <stdbool.h>
#include <stdint.h>
#include "solar_os_key_codes.h"
#include "solar_os_input_types_v1.h"
#include "solar_os_native_app_abi.h"

/* Varvara Controller modifier bits (Ctrl/Alt/Shift/Home share the A, B,
 * Select and Start masks per the spec). */
#define VOLVELLE_MOD_CTRL 0x01u
#define VOLVELLE_MOD_ALT 0x02u
#define VOLVELLE_MOD_SHIFT 0x04u
#define VOLVELLE_MOD_HOME 0x08u
/* Varvara Controller button bits. */
#define VOLVELLE_BTN_A 0x01u
#define VOLVELLE_BTN_B 0x02u
#define VOLVELLE_BTN_SELECT 0x04u
#define VOLVELLE_BTN_START 0x08u
#define VOLVELLE_BTN_UP 0x10u
#define VOLVELLE_BTN_DOWN 0x20u
#define VOLVELLE_BTN_LEFT 0x40u
#define VOLVELLE_BTN_RIGHT 0x80u

/* The pagination row (app.md §1.3) and the softkeys. */
#define VOLVELLE_KEY_PAGE_UP 0x0eu
#define VOLVELLE_KEY_PAGE_DOWN 0x0fu
#define VOLVELLE_KEY_SOFT1 0xf1u
#define VOLVELLE_KEY_SOFT2 0xf2u
#define VOLVELLE_KEY_SOFT3 0xf3u

typedef enum {
	VOLVELLE_HAL_NONE = 0,
	/* Set or clear one button bit; payload is the mask, held says which. */
	VOLVELLE_HAL_BUTTON,
	/* Deliver one Controller key byte; payload is the byte, mods the
	 * modifier bits (SOLAR_OS_KEY_APP_EXIT never reaches a ROM). */
	VOLVELLE_HAL_KEY,
	/* The host intercept: flush state, then home (full shell) or
	 * restart (single-ROM). Never delivered to the VM. */
	VOLVELLE_HAL_INTERCEPT,
	/* A session-switch reset: clear every held button and modifier. */
	VOLVELLE_HAL_RESET,
} volvelle_hal_kind_t;

typedef struct {
	volvelle_hal_kind_t kind;
	uint8_t payload; /* button mask or key byte */
	uint8_t mods;    /* Varvara modifier bits for VOLVELLE_HAL_KEY */
} volvelle_hal_event_t;

/* Maps one SolarOS key event to at most one Varvara event. Returns the
 * event kind; VOLVELLE_HAL_NONE means nothing is delivered (releases of
 * printable keys, SolarOS host shortcuts, and unknown codes). The caller
 * owns held-button state and passes it in; arrow and Alt+H/J/K/L events
 * toggle bits in *buttons. */
volvelle_hal_kind_t volvelle_hal_key(const solar_os_native_foreground_key_v1_t *key,
	uint8_t *buttons, volvelle_hal_event_t *out);

#endif
