/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_compat.c — the libc-free helpers of volvelle_compat.h. */
#include "volvelle_compat.h"

#include <stdarg.h>

int
sp_strcmp(const char *a, const char *b)
{
	while(*a && *a == *b) ++a, ++b;
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int
sp_strncmp(const char *a, const char *b, size_t n)
{
	while(n && *a && *a == *b) ++a, ++b, --n;
	return n ? (int)(unsigned char)*a - (int)(unsigned char)*b : 0;
}

void *
sp_memchr(const void *s, int c, size_t n)
{
	const unsigned char *p = s;
	for(size_t i = 0; i < n; ++i)
		if(p[i] == (unsigned char)c) return (void *)(p + i);
	return NULL;
}

char *
sp_strstr(const char *haystack, const char *needle)
{
	if(!*needle) return (char *)haystack;
	for(; *haystack; ++haystack) {
		const char *h = haystack, *nd = needle;
		while(*h && *nd && *h == *nd) ++h, ++nd;
		if(!*nd) return (char *)haystack;
	}
	return NULL;
}

uint32_t
sp_parse_u32(const char *text)
{
	uint32_t value = 0;
	if(!text) return 0;
	while(*text >= '0' && *text <= '9')
		value = value * 10u + (uint32_t)(*text++ - '0');
	return value;
}

void
sp_puts(sp_buf_t *buf, const char *text)
{
	if(!buf || !buf->out || !text) return;
	while(*text && buf->at + 1 < buf->capacity) buf->out[buf->at++] = *text++;
	if(buf->capacity) buf->out[buf->at] = '\0';
}

void
sp_putu(sp_buf_t *buf, uint32_t value, unsigned digits)
{
	char digits_buf[10];
	unsigned n = 0;
	do {
		digits_buf[n++] = (char)('0' + value % 10u);
		value /= 10u;
	} while(value);
	while(digits > n) digits_buf[n++] = '0'; /* zero padding */
	while(n) {
		if(buf->at + 1 >= buf->capacity) break;
		buf->out[buf->at++] = digits_buf[--n];
	}
	if(buf->capacity) buf->out[buf->at] = '\0';
}
