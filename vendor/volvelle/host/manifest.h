/* SPDX-License-Identifier: EUPL-1.2 */
#ifndef VOLVELLE_MANIFEST_H
#define VOLVELLE_MANIFEST_H

#include <stddef.h>

#define MANIFEST_LABEL_CAP 48

/* Callback receives one manifest entry: category name, uxn modifier
   bits, key code, the ROM's routine address (0x0100-based), and the
   display label. */
typedef void (*manifest_entry_fn)(void *ctx, const char *category,
                                  unsigned char mod, unsigned char key,
                                  unsigned int routine, const char *label);

/* Walks the manifest table; 0 when the table cannot be parsed. */
int manifest_parse(const unsigned char *rom, size_t len, unsigned int table_addr,
                   void *ctx, manifest_entry_fn cb);

#endif
