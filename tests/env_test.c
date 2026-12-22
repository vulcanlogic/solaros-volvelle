/* SPDX-License-Identifier: EUPL-1.2 */
/* env_test — the observed-environment primitives: the Maidenhead grid
 * conversion, the motion classifier's hysteresis, and the env lines. */
#include <assert.h>
#include <math.h>
#include <string.h>

#include "volvelle_env.h"

int
main(void)
{
	char grid[8];
	char line[64];

	/* The grid locator: fields count from 180W/90S; 0N 0E falls in
	 * JJ00 (null island). */
	assert(volvelle_grid_maidenhead(0, 0, grid, sizeof(grid)));
	assert(grid[0] == 'J' && grid[1] == 'J');
	/* London: 51.5074N, 0.1278W -> IO91wm (well-known locator). */
	{
		const int32_t lat = 515074000;   /* 51.5074 * 1e7 */
		const int32_t lon = -1278000;    /* -0.1278 * 1e7 */
		assert(volvelle_grid_maidenhead(lat, lon, grid, sizeof(grid)));
		assert(grid[0] == 'I' && grid[1] == 'O');
		assert(grid[2] == '9' && grid[3] == '1');
	}
	/* Domain bounds reject. */
	assert(!volvelle_grid_maidenhead(910000000, 0, grid, sizeof(grid)));
	assert(!volvelle_grid_maidenhead(0, 1800000000, grid, sizeof(grid)));
	/* Southern hemisphere: Sydney is QF56. */
	assert(volvelle_grid_maidenhead(-338650000, 1512090000, grid, sizeof(grid)));
	assert(grid[0] == 'Q' && grid[1] == 'F' && grid[2] == '5' && grid[3] == '6');

	/* The motion classifier: resting gravity stays stationary; a
	 * sustained deviation moves; the hysteresis band differs per
	 * previous state. */
	{
		const float rest[3] = { 0.0f, 0.0f, 9.81f };
		const float shaken[3] = { 5.0f, 6.0f, 12.0f };
		assert(strcmp(volvelle_motion_classify(rest, false),
			VOLVELLE_MOTION_STATIONARY) == 0);
		assert(strcmp(volvelle_motion_classify(shaken, false),
			VOLVELLE_MOTION_MOVING) == 0);
		/* A previously-moving device settles at a wider band. */
		assert(strcmp(volvelle_motion_classify(shaken, true),
			VOLVELLE_MOTION_MOVING) == 0);
		{
			const float settling[3] = { 0.0f, 0.4f, 9.7f }; /* ~0.13 off */
			assert(strcmp(volvelle_motion_classify(settling, true),
				VOLVELLE_MOTION_STATIONARY) == 0);
		}
	}

	/* The env lines: key=value, bounded. */
	assert(volvelle_env_line("motion", "moving", line, sizeof(line)));
	assert(strcmp(line, "motion=moving") == 0);
	assert(volvelle_env_line("grid", "IO91", line, sizeof(line)));
	assert(strcmp(line, "grid=IO91") == 0);
	assert(!volvelle_env_line("", "x", line, sizeof(line)));
	assert(!volvelle_env_line("key", NULL, line, sizeof(line)));

	return 0;
}
