/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_roms.h — the embedded system chrome ROM table, generated at
 * build time (the Apple II bundling precedent). The app synthesizes the
 * ROMs at the `sys/roms/<name>.rom` tree paths (launcher.md §2); the
 * physical location is platform detail (SPEC.md §2.2). */
#ifndef VOLVELLE_ROMS_H
#define VOLVELLE_ROMS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	const char *name; /* "status", "launcher" */
	const unsigned char *bytes;
	size_t length;
} volvelle_embedded_rom_t;

extern const volvelle_embedded_rom_t volvelle_embedded_roms[];
extern const size_t volvelle_embedded_rom_count;

#endif
