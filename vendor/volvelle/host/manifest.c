/* SPDX-License-Identifier: EUPL-1.2 */
/*
 * manifest.c — host-side walk of the ROM's manifest table (tag 0xa0):
 * the (modifier, key, routine, label) entries grouped into named
 * categories — the ROM's action vocabulary (docs/hig.md §8.1, upstream:
 * wiki.xxiivv.com/site/manifest.html). The macOS host builds its menu
 * bar from this; the selection invokes the entry's routine address.
 *
 * Two dialects are recognized:
 *  - the nebu/pointer form: [1+6n][name-ptr u16][entries: mod key
 *    routine*16 label*16], label/name pointers into ROM memory
 *    (NUL-terminated strings). Entry count = (first byte - 1) / 6.
 *  - the potato inline form: [count][name NUL-string][entries: mod key
 *    routine*16 label NUL-string], category terminated by 0x00.
 * Detection: a category whose first byte is 1 mod 6 and whose name
 * pointer resolves to a readable string is the pointer form; otherwise
 * the inline form. Ambiguity (7 entries inline vs 1 pointer entry)
 * resolves by that validation.
 */
#include <string.h>

#include "manifest.h"

static const char *
ptr_string(const unsigned char *rom, size_t len, unsigned int addr,
           char *dst, size_t cap)
{
	size_t p, n;
	if(addr < 0x100 || addr >= len || !dst || cap < 1) return 0;
	p = addr - 0x100;
	if(p >= len) return 0;
	for(n = 0; n < cap - 1 && p + n < len && rom[p + n]; n++)
		dst[n] = (char)rom[p + n];
	dst[n] = 0;
	return dst[0] ? dst : 0;
}

int
manifest_parse(const unsigned char *rom, size_t len, unsigned int table_addr,
               void *ctx, manifest_entry_fn cb)
{
	size_t t;
	if(!table_addr || table_addr < 0x100 || table_addr >= len) return 0;
	t = table_addr - 0x100;
	if(t >= len) return 0;
	while(t < len && rom[t] != 0) {
		unsigned char c = rom[t];
		const char *name = 0;
		if(c >= 7 && (c - 1) % 6 == 0) {
			/* the pointer form: count byte 1+6n, name is a pointer */
			unsigned int n = (c - 1) / 6;
			unsigned int nameptr = ((unsigned int)rom[t + 1] << 8) | rom[t + 2];
			size_t e = t + 3, i;
			static char catbuf[MANIFEST_LABEL_CAP], labelbuf[MANIFEST_LABEL_CAP];
			name = ptr_string(rom, len, nameptr, catbuf, sizeof catbuf);
			if(!name) goto try_inline;
			for(i = 0; i < n; i++) {
				unsigned int routine, labelptr;
				const char *label;
				if(e + 6 > len) break;
				routine = ((unsigned int)rom[e + 2] << 8) | rom[e + 3];
				labelptr = ((unsigned int)rom[e + 4] << 8) | rom[e + 5];
				label = ptr_string(rom, len, labelptr, labelbuf, sizeof labelbuf);
				if(!label) { /* tolerate a bad tail entry */
					e += 6;
					continue;
				}
				cb(ctx, name, rom[e], rom[e + 1], routine, label);
				e += 6;
			}
			t = e;
			continue;
		}
try_inline:
		/* the potato inline form: count byte n, NUL-terminated name,
		   entries with inline NUL-terminated labels */
		{
			unsigned int n = c;
			size_t p = t + 1;
			size_t i;
			if(p >= len) break;
			/* the name is an inline string */
			{
				size_t end = p;
				while(end < len && rom[end] != 0) end++;
				if(end >= len) break;
				static char namebuf[MANIFEST_LABEL_CAP];
				size_t sl = end - p;
				if(sl >= MANIFEST_LABEL_CAP) sl = MANIFEST_LABEL_CAP - 1;
				memcpy(namebuf, rom + p, sl);
				namebuf[sl] = 0;
				name = namebuf;
				p = end + 1;
			}
			for(i = 0; i < n; i++) {
				unsigned int routine;
				size_t lend;
				char labelbuf[MANIFEST_LABEL_CAP];
				size_t ll;
				if(p + 4 > len) break;
				routine = ((unsigned int)rom[p + 2] << 8) | rom[p + 3];
				lend = p + 4;
				while(lend < len && rom[lend] != 0) lend++;
				if(lend >= len) break;
				ll = lend - (p + 4);
				if(ll >= MANIFEST_LABEL_CAP) ll = MANIFEST_LABEL_CAP - 1;
				memcpy(labelbuf, rom + p + 4, ll);
				labelbuf[ll] = 0;
				cb(ctx, name, rom[p], rom[p + 1], routine, labelbuf);
				p = lend + 1;
			}
			/* the category ends at the terminating 0x00 byte */
			if(p < len && rom[p] == 0) p++;
			t = p;
		}
	}
	return 1;
}
