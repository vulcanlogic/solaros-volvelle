/* POSIX wall-clock adapter for the Volvelle host environment.
 * SPDX-License-Identifier: EUPL-1.2
 *
 * The per-platform time seam: gettimeofday-based unixMs plus strftime
 * formatting for isoUtc and local ship time. On the T-Deck Max the same
 * vtable reads the RTC.
 */
#ifndef VOLVELLE_CLOCK_PORT_POSIX_H
#define VOLVELLE_CLOCK_PORT_POSIX_H

#include "volvelle_env.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The returned adapter is statically owned (one per process). */
const VolvelleClock *clock_port_posix(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLVELLE_CLOCK_PORT_POSIX_H */
