/* SPDX-License-Identifier: EUPL-1.2 */
/*
 * rom_meta.c — host-side Varvara ROM metadata parsing (the C twin of
 * platform/web/js/rom-meta.js parseMetadata). Reads the `;meta #06 DEO2`
 * registration at 0x0100 (bytes a0 hb lb 80 06 37), the four strings,
 * and the tagged fields; the Volvelle platform degree (tag 0x57) marks
 * first-class apps for the launcher index.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rom_meta.h"

int
rom_meta_parse(const unsigned char *rom, size_t len, RomMeta *out)
{
	size_t p, addr, meta;
	int i;
	if(len < 8 || rom[0] != 0xa0 || rom[3] != 0x80 || rom[4] != 0x06 || rom[5] != 0x37)
		return 0;
	addr = ((size_t)rom[1] << 8) | rom[2];
	if(addr < 0x100) return 0;
	meta = addr - 0x100;
	if(meta >= len) return 0;
	memset(out, 0, sizeof(RomMeta));
	out->version = rom[meta];
	p = meta + 1;
	for(i = 0; i < 4 && p < len; i++) {
		size_t end = p;
		char *dst = i == 0 ? out->name : i == 1 ? out->author : i == 2 ? out->date : out->description;
		size_t cap = ROM_META_STR - 1, n = 0;
		while(end < len && rom[end] != 0) end++;
		/* Hundred-Rabbits style packs the lines into one 0a-blob (lines:
		   name, description, author, date); Volvelle ROMs use four
		   NUL-terminated strings. A newline inside the first string's
		   terminator run picks the blob form. */
		if(i == 0) {
			size_t q = p;
			int line = 0;
			int blob = 0;
			while(q < len && rom[q] != 0) {
				if(rom[q] == '\n') { blob = 1; break; }
				q++;
			}
			if(blob) {
				q = p;
				while(q < len && rom[q]) {
					size_t ls = q;
					while(q < len && rom[q] != 0 && rom[q] != '\n') q++;
					dst = line == 0 ? out->name : line == 1 ? out->description
					    : line == 2 ? out->author : out->date;
					cap = ROM_META_STR - 1;
					n = (size_t)(q - ls) < cap ? (size_t)(q - ls) : cap;
					memcpy(dst, rom + ls, n);
					dst[n] = 0;
					line++;
					if(line >= 4) break;
					if(q < len && rom[q] == '\n') q++;
				}
				/* skip to the blob terminator */
				while(p < len && rom[p]) p++;
				p++;
				break;
			}
			/* NUL-terminated form: fall through to the plain copy */
		}
		while(p < end && n < cap) dst[n++] = (char)rom[p++];
		dst[n] = 0;
		p = end + 1;
	}
	if(p < len) {
		unsigned int count = rom[p++];
		for(i = 0; i < (int)count && p + 2 < len; i++) {
			unsigned int tag = rom[p++];
			unsigned int value = ((unsigned int)rom[p] << 8) | rom[p + 1];
			p += 2;
			if(tag == 0x57) {
				out->volvelle = 1;
				out->volvelle_degree = value;
			}
			else if(tag == 0x83) out->icon_addr = value;
			else if(tag == 0xa0) out->manifest_addr = value;
			else if(tag == 0x56) out->varvara_degree = value;
			else if(tag == 0x58) out->bundle_degree = value;
		}
		/* count-encoding variance: some ROMs under-declare (notes.rom
		   ships 03 with four tags). When the declared tags skipped the
		   manifest pointer and the next byte IS a 0xa0 tag, accept one
		   more tagged field */
		if(!out->manifest_addr && p + 2 < len && rom[p] == 0xa0) {
			unsigned int value = ((unsigned int)rom[p + 1] << 8) | rom[p + 2];
			out->manifest_addr = value;
			p += 3;
		}
	}
	return 1;
}

int
rom_meta_file(const char *path, RomMeta *out)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	size_t cap = 0x10000, n;
	if(!f) return 0;
	/* the metadata block's offset from 0x0100 is unbounded (notes.rom
	   carries it at 0x86a); read generously — the block itself must
	   stay under 256 bytes, but its address is wherever the ROM put it */
	buf = (unsigned char *)malloc(cap);
	if(!buf) {
		fclose(f);
		return 0;
	}
	n = fread(buf, 1, cap, f);
	fclose(f);
	const int ok = rom_meta_parse(buf, n, out);
	free(buf);
	return ok;
}
