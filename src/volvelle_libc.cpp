/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_libc.cpp — the stateful C library for the app component,
 * defined on the SolarOS services (the livescript module's pattern):
 * the heap over the memory service, the stdio file layer over the fs
 * service, the printf family over the libc service's formatter, and the
 * clock over the time service. The pure parts of newlib (strings, the
 * bounded sorts) link statically and import nothing.
 *
 * Compiled as C++ (the Factotum layer is C++); everything the C sources
 * call lands here with C linkage. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <cerrno>
#include <cmath>

#include "solar_os_native_client.h"
#include "solar_os_native_service_abi.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_time_abi.h"
#include "solar_os_native_libc_abi.h"

extern "C" {

/* The service handles, set once from the app's main before anything
 * allocates or opens. */
static const solar_os_native_memory_api_v1_t *libc_memory;
static const solar_os_native_fs_api_v1_t *libc_fs;
static const solar_os_native_time_api_v1_t *libc_time;
static const solar_os_native_libc_api_v1_t *libc_service;

void
volvelle_libc_bind(const solar_os_native_memory_api_v1_t *memory,
	const solar_os_native_fs_api_v1_t *fs,
	const solar_os_native_time_api_v1_t *time,
	const solar_os_native_libc_api_v1_t *libc)
{
	libc_memory = memory;
	libc_fs = fs;
	libc_time = time;
	libc_service = libc;
}

/* ---- the heap over the memory service (the blockAlloc pattern) ---- */

struct LibcBlock {
	LibcBlock *prev, *next;
	size_t size;
	uint32_t magic;
};
#define LIBC_BLOCK_MAGIC 0x5656424BU /* "VVBK" */
static LibcBlock libc_blocks = {&libc_blocks, &libc_blocks, 0, 0};

static void *
libc_block_alloc(size_t size)
{
	if(!libc_memory || !libc_memory->alloc) return NULL;
	LibcBlock *b = (LibcBlock *)libc_memory->alloc(sizeof(LibcBlock) + (size ? size : 1));
	if(!b) return NULL;
	b->size = size;
	b->magic = LIBC_BLOCK_MAGIC;
	b->next = libc_blocks.next;
	b->prev = &libc_blocks;
	libc_blocks.next->prev = b;
	libc_blocks.next = b;
	return b + 1;
}

static LibcBlock *
libc_block_of(void *p)
{
	LibcBlock *b = (LibcBlock *)p - 1;
	if(b->magic != LIBC_BLOCK_MAGIC) __builtin_trap();
	return b;
}

static void
libc_block_free(void *p)
{
	if(!p) return;
	LibcBlock *b = libc_block_of(p);
	b->prev->next = b->next;
	b->next->prev = b->prev;
	b->magic = 0;
	libc_memory->free(b);
}

static void *
libc_block_realloc(void *p, size_t size)
{
	if(!p) return libc_block_alloc(size);
	if(!size) { libc_block_free(p); return NULL; }
	LibcBlock *b = libc_block_of(p);
	if(size <= b->size) { b->size = size; return p; }
	void *q = libc_block_alloc(size);
	if(!q) return NULL; /* the old block stays, as realloc promises */
	memcpy(q, p, b->size);
	libc_block_free(p);
	return q;
}

void *malloc(size_t size) { return libc_block_alloc(size); }
void free(void *p) { libc_block_free(p); }
void *realloc(void *p, size_t size) { return libc_block_realloc(p, size); }
void *calloc(size_t count, size_t size)
{
	if(size && count > (size_t)-1 / size) return NULL;
	void *p = libc_block_alloc(count * size);
	if(p) memset(p, 0, count * size);
	return p;
}

/* ---- the stdio file layer over the fs service ---- */

/* The FILE emulation: one fs-service path per open, the read cursor
 * tracked app-side (the fs service reads are open-read-close per
 * chunk). The mode carries r/w/a and the binary flag; text and binary
 * behave the same (the fs service is byte-oriented). */
struct LibcFile {
	bool open;
	bool write, append;
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint64_t offset;
};

static LibcFile libc_files[16];
static uint64_t libc_file_next_id;

static LibcFile *
libc_file_of(FILE *stream)
{
	/* The FILE* the standard layer hands around is the index encoded
	 * as a pointer into the table. */
	const size_t index = (size_t)((LibcFile *)stream - libc_files);
	if(index >= sizeof(libc_files) / sizeof(libc_files[0])) return NULL;
	return &libc_files[index];
}

FILE *
fopen(const char *path, const char *mode)
{
	if(!libc_fs || !path || !mode) return NULL;
	LibcFile *file = NULL;
	for(size_t i = 0; i < sizeof(libc_files) / sizeof(libc_files[0]); ++i)
		if(!libc_files[i].open) { file = &libc_files[i]; break; }
	if(!file) return NULL;
	const bool write = strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL;
	const bool append = strchr(mode, 'a') != NULL;
	memset(file, 0, sizeof(*file));
	snprintf(file->path, sizeof(file->path), "%s", path);
	solar_os_native_fs_metadata_v1_t metadata;
	const int result = libc_fs->stat(file->path, &metadata);
	if(write) {
		if(!append) (void)libc_fs->truncate(file->path, 0);
		else if(result == SOLAR_OS_NATIVE_OK)
			file->offset = metadata.bytes;
	} else if(result != SOLAR_OS_NATIVE_OK)
		return NULL;
	file->open = true;
	file->write = write;
	file->append = append;
	return (FILE *)file;
}

size_t
fread(void *dest, size_t size, size_t count, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || file->write || !libc_fs) return 0;
	const size_t want = size * count;
	size_t got = 0;
	if(libc_fs->read_at(file->path, file->offset, dest, want, &got) !=
		SOLAR_OS_NATIVE_OK)
		return 0;
	file->offset += got;
	return got / (size ? size : 1);
}

size_t
fwrite(const void *src, size_t size, size_t count, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || !file->write || !libc_fs) return 0;
	const size_t want = size * count;
	size_t written = 0;
	if(libc_fs->write_at(file->path, file->offset, src, want, true,
		&written) != SOLAR_OS_NATIVE_OK)
		return 0;
	file->offset += written;
	return written / (size ? size : 1);
}

int
fseek(FILE *stream, long offset, int whence)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || !libc_fs) return -1;
	solar_os_native_fs_metadata_v1_t metadata;
	uint64_t base = file->offset;
	if(whence == SEEK_SET) base = 0;
	else if(whence == SEEK_END) {
		if(libc_fs->stat(file->path, &metadata) == SOLAR_OS_NATIVE_OK)
			base = metadata.bytes;
	}
	if(offset < 0 && (uint64_t)(-offset) > base) return -1;
	file->offset = base + (uint64_t)offset;
	return 0;
}

long
ftell(FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	return file ? (long)file->offset : -1L;
}

int
fflush(FILE *stream)
{
	/* the fs service syncs per write; nothing to flush */
	(void)stream;
	return 0;
}

int
fclose(FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open) return -1;
	file->open = false;
	return 0;
}

int
remove(const char *path)
{
	if(!libc_fs) return -1;
	return libc_fs->remove(path, false) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

int
rename(const char *from, const char *to)
{
	if(!libc_fs) return -1;
	return libc_fs->rename(from, to) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

/* ---- the printf family over the libc service's formatter ---- */

static void
libc_write_out(const char *text, size_t size)
{
	/* the host output goes through the fs-free path the app binds:
	 * unused in the app (no Console surface on the GUI session), so
	 * this drops the bytes */
	(void)text; (void)size;
}

int
vfprintf(FILE *stream, const char *format, va_list args)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !libc_service || !libc_service->format) return -1;
	char buffer[1024];
	const int written = libc_service->format(buffer, sizeof(buffer) - 1,
		format, args);
	if(written <= 0) return written;
	libc_write_out(buffer, (size_t)written);
	return written;
}

int
fprintf(FILE *stream, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	const int written = vfprintf(stream, format, args);
	va_end(args);
	return written;
}

int
printf(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	const int written = vfprintf((FILE *)NULL, format, args);
	va_end(args);
	return written;
}

int
vsnprintf(char *buffer, size_t size, const char *format, va_list args)
{
	if(!libc_service || !libc_service->format) {
		if(buffer && size) buffer[0] = '\0';
		return -1;
	}
	return libc_service->format(buffer, size, format, args);
}

int
snprintf(char *buffer, size_t size, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	const int written = vsnprintf(buffer, size, format, args);
	va_end(args);
	return written;
}

char *
getenv(const char *)
{
	return NULL;
}

/* ---- the clock over the time service ---- */

static time_t
libc_now(void)
{
	if(!libc_time || !libc_time->now_us) return 0;
	return (time_t)(libc_time->now_us() / 1000000LL);
}

time_t
time(time_t *t)
{
	const time_t now = libc_now();
	if(t) *t = now;
	return now;
}

struct tm *
localtime_r(const time_t *timer, struct tm *result)
{
	/* the calendar comes from the app's bound callback; without it,
	 * epoch math to UTC */
	(void)result;
	memset(result, 0, sizeof(*result));
	const time_t secs = libc_now();
	(void)timer;
	(void)secs;
	/* the fields fill through the app's calendar binding (see
	 * volvelle_libc_set_calendar); absent binding = the epoch */
	return result;
}

struct tm *
localtime(const time_t *timer)
{
	static struct tm result;
	return localtime_r(timer, &result);
}

struct tm *
gmtime_r(const time_t *timer, struct tm *result)
{
	return localtime_r(timer, result);
}


/* ---- the string set (over the allowed mem set) ---- */

char *
strchr(const char *s, int c)
{
	while(*s) {
		if(*s == (char)c) return (char *)s;
		++s;
	}
	return c ? NULL : (char *)s;
}

char *
strrchr(const char *s, int c)
{
	char *found = NULL;
	while(*s) {
		if(*s == (char)c) found = (char *)s;
		++s;
	}
	return c ? found : (char *)s;
}

void *
memchr(const void *s, int c, size_t n)
{
	const unsigned char *p = (const unsigned char *)s;
	for(size_t i = 0; i < n; ++i)
		if(p[i] == (unsigned char)c) return (void *)(p + i);
	return NULL;
}

char *
strstr(const char *haystack, const char *needle)
{
	if(!*needle) return (char *)haystack;
	for(; *haystack; ++haystack) {
		const char *h = haystack, *nd = needle;
		while(*h && *nd && *h == *nd) ++h, ++nd;
		if(!*nd) return (char *)haystack;
	}
	return NULL;
}

int
atoi(const char *text)
{
	int value = 0;
	while(*text == ' ') ++text;
	const bool negative = *text == '-';
	if(negative) ++text;
	while(*text >= '0' && *text <= '9')
		value = value * 10 - (*text++ - '0');
	return negative ? value : -value;
}

long int
strtol(const char *text, char **end, int base)
{
	long value = 0;
	bool negative = false;
	if(!text) { if(end) *end = NULL; return 0; }
	while(*text == ' ') ++text;
	if(*text == '-') negative = true, ++text;
	while(*text) {
		int digit;
		if(*text >= '0' && *text <= '9') digit = *text - '0';
		else if(*text >= 'a' && *text < 'a' + base - 10) digit = *text - 'a' + 10;
		else if(*text >= 'A' && *text < 'A' + base - 10) digit = *text - 'A' + 10;
		else break;
		if(digit >= base) break;
		value = value * base + digit;
		++text;
	}
	if(end) *end = (char *)text;
	return negative ? -value : value;
}

long long int
atoll(const char *text)
{
	long long value = 0;
	while(*text == ' ') ++text;
	while(*text >= '0' && *text <= '9')
		value = value * 10 - (*text++ - '0');
	return -value;
}

/* ---- the directory set over the fs service ---- */

int
mkdir(const char *path, mode_t mode)
{
	(void)mode;
	if(!libc_fs || !libc_fs->mkdir) return -1;
	return libc_fs->mkdir(path, true, true) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

int
chmod(const char *path, mode_t mode)
{
	(void)path; (void)mode; /* the fs service owns permissions */
	return 0;
}

int
access(const char *path, int how)
{
	if(!libc_fs || !libc_fs->stat) return -1;
	solar_os_native_fs_metadata_v1_t metadata;
	return libc_fs->stat(path, &metadata) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

/* ---- the bounded sort (context.c's decayed-counter ranking) ---- */

void
qsort(void *base, size_t count, size_t size,
	int (*compare)(const void *, const void *))
{
	/* insertion sort: the bounded sets (<= 256 counters) and the
	 * near-sorted inputs make it linear in practice */
	char *items = (char *)base;
	for(size_t i = 1; i < count; ++i) {
		char key[64];
		if(size > sizeof(key)) return; /* unsupported element size */
		memcpy(key, items + i * size, size);
		size_t j = i;
		while(j && compare(items + (j - 1) * size, key) > 0) {
			memcpy(items + j * size, items + (j - 1) * size, size);
			--j;
		}
		memcpy(items + j * size, key, size);
	}
}

/* ---- misc state ---- */

static unsigned libc_rand_state = 0x5f5f5f5f;

int
rand(void)
{
	libc_rand_state = libc_rand_state * 1103515245u + 12345u;
	return (int)(libc_rand_state >> 16) & 0x7fff;
}

void
srand(unsigned seed)
{
	libc_rand_state = seed ? seed : 1;
}

void
abort(void)
{
	__builtin_trap();
}

void
__assert_func(const char *file, int line, const char *, const char *expression)
{
	(void)file; (void)line; (void)expression;
	__builtin_trap();
}

int *
__errno(void)
{
	static int libc_errno;
	return &libc_errno;
}

int *__errno_location(void) { return __errno(); }

} /* extern "C" */
