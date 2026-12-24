/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_compat.h — the libc subset the component import closure
 * forbids: the formatting, parsing, and search helpers the glue needs,
 * implemented over the allowed mem and str set only. The sp_* prefix
 * keeps them unambiguous next to the service-provided functions. The
 * formatter avoids varargs: a varargs call drags .eh_frame into the
 * object, which the Xtensa link rejects. */
#ifndef VOLVELLE_COMPAT_H
#define VOLVELLE_COMPAT_H

#include <stddef.h>
#include <stdint.h>

/* strcmp/strncmp/memchr/strstr equivalents (the import closure allows
 * only memcpy, memmove, memset, memcmp, strlen). */
int sp_strcmp(const char *a, const char *b);
int sp_strncmp(const char *a, const char *b, size_t n);
void *sp_memchr(const void *s, int c, size_t n);
char *sp_strstr(const char *haystack, const char *needle);

/* Parses an unsigned decimal; returns the value. Returns 0 when the
 * text starts with no digit. */
uint32_t sp_parse_u32(const char *text);

/* The bounded append helpers; each tracks the write position. A full
 * buffer absorbs further writes (the NUL terminator stays). */
typedef struct {
	char *out;
	size_t capacity;
	size_t at;
} sp_buf_t;

void sp_puts(sp_buf_t *buf, const char *text);
void sp_putu(sp_buf_t *buf, uint32_t value, unsigned digits);

#endif
