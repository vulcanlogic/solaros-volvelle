/* POSIX wall-clock adapter for the Volvelle host environment.
 * SPDX-License-Identifier: EUPL-1.2
 */
#include "clock_port_posix.h"

#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static long long clockUnixMs(void *ud)
{
	(void)ud;
	struct timeval tv;
	if (gettimeofday(&tv, 0) != 0) {
		return -1;
	}
	return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int clockIsoUtc(void *ud, char *out, long cap)
{
	(void)ud;
	const long long ms = clockUnixMs(0);
	if (ms < 0 || cap < 21) {
		return -1;
	}
	const time_t secs = (time_t)(ms / 1000);
	struct tm tm;
	if (!gmtime_r(&secs, &tm)) {
		return -1;
	}
	return strftime(out, (size_t)cap, "%Y-%m-%dT%H:%M:%SZ", &tm) ? 0 : -1;
}

static int clockLocal(void *ud, char *out, long cap)
{
	(void)ud;
	const long long ms = clockUnixMs(0);
	if (ms < 0 || cap < 18) {
		return -1;
	}
	const time_t secs = (time_t)(ms / 1000);
	struct tm tm;
	if (!localtime_r(&secs, &tm)) {
		return -1;
	}
	return strftime(out, (size_t)cap, "%Y-%m-%d %H:%M", &tm) ? 0 : -1;
}

static const VolvelleClock posixClock = {
    0, clockUnixMs, clockIsoUtc, clockLocal
};

const VolvelleClock *clock_port_posix(void)
{
	return &posixClock;
}
