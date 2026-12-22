/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_hal.c — the SolarOS input to Varvara event table.
 * docs/platform_solaros.md "HAL"; SolarOS host shortcuts never reach the
 * module, so this table only decides what a delivered event becomes. */
#include "volvelle_hal.h"

static uint8_t
hal_modifiers(uint8_t solar_modifiers)
{
	uint8_t mods = 0;
	if(solar_modifiers & (SOLAR_OS_INPUT_MOD_LEFT_CTRL | SOLAR_OS_INPUT_MOD_RIGHT_CTRL))
		mods |= VOLVELLE_MOD_CTRL;
	if(solar_modifiers & (SOLAR_OS_INPUT_MOD_LEFT_ALT | SOLAR_OS_INPUT_MOD_RIGHT_ALT))
		mods |= VOLVELLE_MOD_ALT;
	if(solar_modifiers & (SOLAR_OS_INPUT_MOD_LEFT_SHIFT | SOLAR_OS_INPUT_MOD_RIGHT_SHIFT))
		mods |= VOLVELLE_MOD_SHIFT;
	if(solar_modifiers & (SOLAR_OS_INPUT_MOD_LEFT_GUI | SOLAR_OS_INPUT_MOD_RIGHT_GUI))
		mods |= VOLVELLE_MOD_HOME;
	return mods;
}

volvelle_hal_kind_t
volvelle_hal_key(const solar_os_native_foreground_key_v1_t *key,
	uint8_t *buttons, volvelle_hal_event_t *out)
{
	const uint8_t mods = hal_modifiers(key->modifiers);
	const bool released = key->action == SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE;
	const bool repeated = key->action == SOLAR_OS_NATIVE_FOREGROUND_KEY_REPEAT;
	uint8_t direction = 0;
	if(!key || !out) return VOLVELLE_HAL_NONE;
	out->mods = mods;
	out->payload = 0;
	if(key->reset) return VOLVELLE_HAL_RESET;
	if(key->key == 0 && !mods &&
		!(key->usage >= 0xe0 && key->usage <= 0xe7))
		return VOLVELLE_HAL_NONE;
	/* A physical modifier transition alone refreshes the held mods. */
	if(key->key == 0) return VOLVELLE_HAL_NONE;
	switch(key->key) {
	/* The arrow keys, including the composed CTRL/SHIFT/CTRL+SHIFT
	 * variants, carry the §1.3 button bits. */
	case SOLAR_OS_KEY_UP: case SOLAR_OS_KEY_CTRL_UP:
	case SOLAR_OS_KEY_SHIFT_UP: case SOLAR_OS_KEY_CTRL_SHIFT_UP:
		direction = VOLVELLE_BTN_UP; break;
	case SOLAR_OS_KEY_DOWN: case SOLAR_OS_KEY_CTRL_DOWN:
	case SOLAR_OS_KEY_SHIFT_DOWN: case SOLAR_OS_KEY_CTRL_SHIFT_DOWN:
		direction = VOLVELLE_BTN_DOWN; break;
	case SOLAR_OS_KEY_LEFT: case SOLAR_OS_KEY_CTRL_LEFT:
	case SOLAR_OS_KEY_SHIFT_LEFT: case SOLAR_OS_KEY_CTRL_SHIFT_LEFT:
		direction = VOLVELLE_BTN_LEFT; break;
	case SOLAR_OS_KEY_RIGHT: case SOLAR_OS_KEY_CTRL_RIGHT:
	case SOLAR_OS_KEY_SHIFT_RIGHT: case SOLAR_OS_KEY_CTRL_SHIFT_RIGHT:
		direction = VOLVELLE_BTN_RIGHT; break;
	default: break;
	}
	if(!direction && mods == VOLVELLE_MOD_ALT) {
		/* The Alt+H/J/K/L chord set: H left, J down, K up, L right.
		 * A chord is exactly Alt plus the letter; other modifiers make
		 * it an ordinary printable key. */
		switch(key->key) {
		case 'h': case 'H': direction = VOLVELLE_BTN_LEFT; break;
		case 'j': case 'J': direction = VOLVELLE_BTN_DOWN; break;
		case 'k': case 'K': direction = VOLVELLE_BTN_UP; break;
		case 'l': case 'L': direction = VOLVELLE_BTN_RIGHT; break;
		default: break;
		}
		if(direction && !repeated) {
			if(released) *buttons &= (uint8_t)~direction;
			else *buttons |= direction;
			out->kind = VOLVELLE_HAL_BUTTON;
			out->payload = (uint8_t)((*buttons & 0xf0u) | mods);
			return VOLVELLE_HAL_BUTTON;
		}
		return VOLVELLE_HAL_NONE;
	}
	if(direction) {
		if(repeated) return VOLVELLE_HAL_NONE;
		if(released) *buttons &= (uint8_t)~direction;
		else *buttons |= direction;
		out->kind = VOLVELLE_HAL_BUTTON;
		out->payload = (uint8_t)((*buttons & 0xf0u) | mods);
		return VOLVELLE_HAL_BUTTON;
	}
	if(released) return VOLVELLE_HAL_NONE;
	if(key->key == SOLAR_OS_KEY_APP_EXIT) return VOLVELLE_HAL_INTERCEPT;
	switch(key->key) {
	case SOLAR_OS_KEY_PAGE_UP: out->payload = VOLVELLE_KEY_PAGE_UP; break;
	case SOLAR_OS_KEY_PAGE_DOWN: out->payload = VOLVELLE_KEY_PAGE_DOWN; break;
	case SOLAR_OS_KEY_F1: out->payload = VOLVELLE_KEY_SOFT1; break;
	case SOLAR_OS_KEY_F2: out->payload = VOLVELLE_KEY_SOFT2; break;
	case SOLAR_OS_KEY_F3: out->payload = VOLVELLE_KEY_SOFT3; break;
	default:
		/* Printable characters and control keys reach the Controller
		 * device verbatim; SolarOS marks Enter as '\n' while the 79K
		 * Controller delivers it as '\r'. */
		{
			uint8_t ch = key->key;
			if(ch == '\n') ch = '\r';
			if(ch < 32 && ch != '\r' && ch != 0x08 && ch != 0x1b && ch != '\t')
				return VOLVELLE_HAL_NONE;
			out->payload = ch;
		}
		break;
	}
	out->kind = VOLVELLE_HAL_KEY;
	return VOLVELLE_HAL_KEY;
}
