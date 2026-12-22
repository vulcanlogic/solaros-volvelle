/* SPDX-License-Identifier: EUPL-1.2 */
/* hal_test — the SolarOS input to Varvara event table
 * (docs/platform_solaros.md "HAL"). */
#include <assert.h>
#include <string.h>

#include "volvelle_hal.h"

static solar_os_native_foreground_key_v1_t
press(uint8_t key, uint8_t modifiers)
{
	return (solar_os_native_foreground_key_v1_t){
		.key = key, .modifiers = modifiers, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	};
}

int
main(void)
{
	volvelle_hal_event_t event;
	uint8_t buttons = 0;

	/* Printable ASCII reaches the Controller verbatim. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = 'a', .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == 'a' && event.mods == 0);

	/* SolarOS marks Enter as '\n'; the 79K Controller takes '\r'. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_ENTER, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == '\r');

	/* Arrow keys carry the §1.3 button bits, press and release. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_UP, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_BUTTON);
	assert(event.payload == VOLVELLE_BTN_UP);
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_UP, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE,
	}, &buttons, &event) == VOLVELLE_HAL_BUTTON);
	assert(buttons == 0);

	/* The Alt+H/J/K/L chords map to the same bits; the Controller byte
	 * carries the held modifier bits alongside the button mask. */
	{
		const solar_os_native_foreground_key_v1_t left = press('h', SOLAR_OS_INPUT_MOD_LEFT_ALT);
		assert(volvelle_hal_key(&left, &buttons, &event) == VOLVELLE_HAL_BUTTON);
		assert(event.payload == (uint8_t)(VOLVELLE_BTN_LEFT | VOLVELLE_MOD_ALT));
		assert(volvelle_hal_key(&left, &buttons, &event) == VOLVELLE_HAL_BUTTON);
		/* A repeat without release changes nothing. */
		assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
			.key = 'h', .modifiers = SOLAR_OS_INPUT_MOD_LEFT_ALT,
			.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_REPEAT,
		}, &buttons, &event) == VOLVELLE_HAL_NONE);
	}
	/* Shift+H is printable, not a chord. */
	buttons = 0;
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = 'h', .modifiers = SOLAR_OS_INPUT_MOD_LEFT_SHIFT,
		.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == 'h');

	/* The pagination row and the softkeys. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_PAGE_UP, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == VOLVELLE_KEY_PAGE_UP);
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_F3, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == VOLVELLE_KEY_SOFT3);

	/* KEY_APP_EXIT is the host intercept, never a ROM event. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_APP_EXIT, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_INTERCEPT);

	/* A reset clears held buttons. */
	buttons = VOLVELLE_BTN_UP;
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.reset = true,
	}, &buttons, &event) == VOLVELLE_HAL_RESET);

	/* Codes outside the documented table are delivered verbatim: ROMs
	 * ignore unknown keys. SolarOS host shortcuts never reach the
	 * module at all. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_F12, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == SOLAR_OS_KEY_F12);

	/* Delete is delivered verbatim per the table. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = SOLAR_OS_KEY_DELETE, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == SOLAR_OS_KEY_DELETE);

	/* Esc is delivered verbatim, never host-intercepted. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = 0x1b, .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == 0x1b);

	/* Modifier bits carry through: Ctrl+Alt+Shift+H is printable 'h'
	 * with the Varvara modifier mask, because the Alt chord check
	 * takes the plain chord only. */
	assert(volvelle_hal_key(&(solar_os_native_foreground_key_v1_t){
		.key = 'H', .modifiers = SOLAR_OS_INPUT_MOD_LEFT_ALT | SOLAR_OS_INPUT_MOD_LEFT_SHIFT,
		.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS,
	}, &buttons, &event) == VOLVELLE_HAL_KEY);
	assert(event.payload == 'H');
	assert(event.mods == (VOLVELLE_MOD_ALT | VOLVELLE_MOD_SHIFT));

	return 0;
}
