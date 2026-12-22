/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_env.h — the observed-environment primitives the app feeds
 * into the context views (context.md §2, §4): the grid locator from a
 * GNSS fix, and the motion state from the IMU. Pure logic; the host
 * tests run it without the firmware. */
#ifndef VOLVELLE_ENV_H
#define VOLVELLE_ENV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Converts degrees (scaled by 1e7, the GNSS fix units) to the six-char
 * Maidenhead grid locator (field, square, subsquare). Returns false
 * outside the locator domain. */
bool volvelle_grid_maidenhead(int32_t lat_e7, int32_t lon_e7, char *out,
	size_t capacity);

/* The motion-state vocabulary of the posture view. */
#define VOLVELLE_MOTION_STATIONARY "stationary"
#define VOLVELLE_MOTION_MOVING "moving"

/* Classifies one IMU acceleration sample (m/s^2) against gravity with
 * hysteresis: the previous state biases the classification so sensor
 * noise cannot chatter the posture view. */
const char *volvelle_motion_classify(const float accel_m_s2[3],
	bool prev_moving);

/* Formats one context env line ("key=value") for the posture view.
 * Returns false when the value does not fit. */
bool volvelle_env_line(const char *key, const char *value, char *out,
	size_t capacity);

#endif
