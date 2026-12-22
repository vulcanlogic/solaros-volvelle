/* SPDX-License-Identifier: EUPL-1.2 */
#ifndef VOLVELLE_ROM_META_H
#define VOLVELLE_ROM_META_H

#include <stddef.h>

#define ROM_META_STR 64

typedef struct RomMeta {
	unsigned int version;
	char name[ROM_META_STR];
	char author[ROM_META_STR];
	char date[ROM_META_STR];
	char description[ROM_META_STR];
	int volvelle;       /* declares the Volvelle platform degree, tag 0x57 */
	unsigned int icon_addr; /* metadata tag 0x83, 0 when absent */
	unsigned int manifest_addr; /* metadata tag 0xa0, 0 when absent (ROM addr) */
	unsigned int varvara_degree; /* tag 0x56 raw value, 0 when absent */
	unsigned int volvelle_degree; /* tag 0x57 raw value, 0 when absent */
	unsigned int bundle_degree; /* tag 0x58 raw value (Kelvin u16, app.md §7.1) */
} RomMeta;

/* Parses the metadata block from ROM bytes / file; returns 0 when the ROM
   does not carry the registration. */
int rom_meta_parse(const unsigned char *rom, size_t len, RomMeta *out);
int rom_meta_file(const char *path, RomMeta *out);

#endif
