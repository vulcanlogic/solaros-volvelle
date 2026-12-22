/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_env.c — the observed-environment primitives. */
#include "volvelle_env.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

bool
volvelle_grid_maidenhead(int32_t lat_e7, int32_t lon_e7, char *out,
	size_t capacity)
{
	if(!out || capacity < 7) return false;
	const double lat = lat_e7 / 1e7;
	const double lon = lon_e7 / 1e7;
	if(lat < -90.0 || lat > 90.0 || lon < -180.0 || lon >= 180.0)
		return false;
	/* The field (18 x 18 degrees) and square (2 x 1 degree) count from
	 * 180W/90S; the subsquare (5 x 2.5 minutes) counts from the field
	 * origin per the locator convention. */
	const double adj_lon = lon + 180.0;
	const double adj_lat = lat + 90.0;
	const int lon_field = (int)(adj_lon / 20.0);
	const int lat_field = (int)(adj_lat / 10.0);
	const double lon_rest = adj_lon - 20.0 * lon_field;
	const double lat_rest = adj_lat - 10.0 * lat_field;
	const int lon_square = (int)(lon_rest / 2.0);
	const int lat_square = (int)(lat_rest / 1.0);
	const double lon_sub_rest = lon_rest - 2.0 * lon_square;
	const double lat_sub_rest = lat_rest - 1.0 * lat_square;
	const int lon_sub = (int)(lon_sub_rest / (2.0 / 60.0 * 5.0));
	const int lat_sub = (int)(lat_sub_rest / (1.0 / 60.0 * 2.5));
	if(lon_field > 17 || lat_field > 17 || lon_square > 9 || lat_square > 9 ||
		lon_sub > 23 || lat_sub > 23)
		return false;
	out[0] = (char)('A' + lon_field);
	out[1] = (char)('A' + lat_field);
	out[2] = (char)('0' + lon_square);
	out[3] = (char)('0' + lat_square);
	out[4] = (char)('a' + lon_sub);
	out[5] = (char)('a' + lat_sub);
	out[6] = '\0';
	return true;
}

const char *
volvelle_motion_classify(const float accel_m_s2[3], bool prev_moving)
{
	if(!accel_m_s2) return prev_moving ? VOLVELLE_MOTION_MOVING
		: VOLVELLE_MOTION_STATIONARY;
	/* The magnitude deviates from gravity when the device accelerates
	 * or turns; the hysteresis band keeps a resting board still. */
	const float g = 9.81f;
	const float magnitude = sqrtf(accel_m_s2[0] * accel_m_s2[0] +
		accel_m_s2[1] * accel_m_s2[1] + accel_m_s2[2] * accel_m_s2[2]);
	const float deviation = fabsf(magnitude - g);
	if(prev_moving) return deviation > 0.5f ? VOLVELLE_MOTION_MOVING
		: VOLVELLE_MOTION_STATIONARY;
	return deviation > 1.5f ? VOLVELLE_MOTION_MOVING
		: VOLVELLE_MOTION_STATIONARY;
}

bool
volvelle_env_line(const char *key, const char *value, char *out, size_t capacity)
{
	if(!key || !*key || !value) return false;
	const int written = snprintf(out, capacity, "%s=%s", key, value);
	return written > 0 && (size_t)written < capacity;
}
