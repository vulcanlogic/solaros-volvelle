/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_libc.cpp — the stateful C library for the app component,
 * defined on the SolarOS services (the livescript module's pattern):
 * the heap over the memory service, the stdio layer over the fs
 * service, the string set over the allowed mem set, and the clock over
 * the time service. C linkage throughout: the C sources and the
 * vendored host layer resolve these at link time. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <cerrno>
#include <dirent.h>
#include <sys/stat.h>

#include "solar_os_native_client.h"

extern "C" {

/* The service handles, bound once from the app's main before anything
 * allocates, opens, or reads the clock. */
static const solar_os_native_memory_api_v1_t *libc_memory;
static const solar_os_native_fs_api_v1_t *libc_fs;
static const solar_os_native_time_api_v1_t *libc_time;

void
volvelle_libc_bind(const solar_os_native_memory_api_v1_t *memory,
	const solar_os_native_fs_api_v1_t *fs,
	const solar_os_native_time_api_v1_t *time,
	const solar_os_native_libc_api_v1_t *libc)
{
	(void)libc;
	libc_memory = memory;
	libc_fs = fs;
	libc_time = time;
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
	LibcBlock *b = (LibcBlock *)p;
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

void *malloc(size_t size) { return libc_block_alloc(size ? size : 1); }
void free(void *p) { libc_block_free(p); }

void *
realloc(void *p, size_t size)
{
	if(!p) return malloc(size ? size : 1);
	if(!size) { libc_block_free(p); return NULL; }
	LibcBlock *b = libc_block_of(p);
	if(size <= b->size) { b->size = size; return p; }
	void *q = malloc(size);
	if(!q) return NULL; /* the old block stays, as realloc promises */
	memcpy(q, p, b->size);
	libc_block_free(p);
	return q;
}

void *
calloc(size_t count, size_t size)
{
	void *p = malloc(count * size);
	if(p) memset(p, 0, count * size);
	return p;
}

/* ---- the stdio file layer over the fs service ---- */

struct LibcFile {
	bool open;
	bool write, append;
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint64_t offset;
};
#define LIBC_FILES_MAX 16
static LibcFile libc_files[LIBC_FILES_MAX];

static LibcFile *
libc_file_of(FILE *stream)
{
	const size_t index = (size_t)((LibcFile *)stream - (LibcFile *)libc_files);
	if(index >= LIBC_FILES_MAX) return NULL;
	LibcFile *file = &libc_files[index];
	return file->open ? file : NULL;
}

FILE *
fopen(const char *path, const char *mode)
{
	if(!libc_fs || !path || !mode) return NULL;
	LibcFile *file = NULL;
	for(size_t i = 0; i < LIBC_FILES_MAX; ++i)
		if(!libc_files[i].open) { file = &libc_files[i]; break; }
	if(!file) return NULL;
	memset(file, 0, sizeof(*file));
	snprintf(file->path, sizeof(file->path), "%s", path);
	const bool write = strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL;
	const bool append = strchr(mode, 'a') != NULL;
	solar_os_native_fs_metadata_v1_t metadata;
	const int result = libc_fs->stat(file->path, &metadata);
	if(write && append) {
		/* append: keep the existing bytes */
		if(result == SOLAR_OS_NATIVE_OK)
			file->offset = metadata.bytes;
		if(libc_fs->truncate(file->path, file->offset) != SOLAR_OS_NATIVE_OK)
			return NULL;
	} else if(write) {
		if(libc_fs->truncate(file->path, 0) != SOLAR_OS_NATIVE_OK &&
			libc_fs->mkdir(file->path, true, true) != SOLAR_OS_NATIVE_OK)
			return NULL;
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
	if(!file || !libc_fs || !size || !count) return 0;
	size_t got = 0;
	if(libc_fs->read_at(file->path, file->offset, dest, size * count, &got) !=
		SOLAR_OS_NATIVE_OK)
		return 0;
	file->offset += got;
	return got / (size ? size : 1);
}

size_t
fwrite(const void *src, size_t size, size_t count, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || !libc_fs) return 0;
	size_t written = 0;
	if(libc_fs->write_at(file->path, file->offset, src, size * count, true,
		&written) != SOLAR_OS_NATIVE_OK)
		return 0;
	file->offset += written;
	return written / (size ? size : 1);
}

int
fseek(FILE *stream, long offset, int whence)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !libc_fs) return -1;
	if(whence == SEEK_CUR) {
		if(offset < 0 && (uint64_t)(-offset) > file->offset) return -1;
		file->offset += offset;
	} else if(whence == SEEK_END) {
		solar_os_native_fs_metadata_v1_t metadata;
		if(libc_fs->stat(file->path, &metadata) != SOLAR_OS_NATIVE_OK)
			return -1;
		file->offset = metadata.bytes;
	} else
		file->offset = offset;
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
	/* the fs service syncs per write */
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
	if(!libc_fs || !path) return -1;
	return libc_fs->remove(path, false) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

int
rename(const char *from, const char *to)
{
	if(!libc_fs) return -1;
	return libc_fs->rename(from, to) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

int
fputc(int c, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || !file->write) return -1;
	const unsigned char byte = (unsigned char)c;
	size_t written = 0;
	libc_fs->write_at(file->path, file->offset, &byte, 1, true, &written);
	if(written) { file->offset += written; return c; }
	return -1;
}

int
fputs(const char *text, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || !file->write) return -1;
	const size_t length = strlen(text);
	size_t written = 0;
	libc_fs->write_at(file->path, file->offset, text, length, true, &written);
	file->offset += written;
	return written ? 0 : -1;
}

char *
fgets(char *dest, int count, FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || file->write || count <= 0) return NULL;
	int c, n = 0;
	while(n < count - 1 && (c = fgetc(stream)) != EOF) {
		dest[n++] = (char)c;
		if(c == '\n') break;
	}
	dest[n] = '\0';
	return n ? dest : NULL;
}

int
fgetc(FILE *stream)
{
	LibcFile *file = libc_file_of(stream);
	if(!file || !file->open || file->write) return -1;
	unsigned char byte;
	size_t got = 0;
	if(libc_fs->read_at(file->path, file->offset, &byte, 1, &got) !=
		SOLAR_OS_NATIVE_OK || !got)
		return -1;
	++file->offset;
	return (int)byte;
}

/* ---- the directories over the fs service ---- */

typedef struct {
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint64_t cursor;
} libc_dir_t;

static libc_dir_t libc_dirs[4];

DIR *
opendir(const char *path)
{
	if(!libc_fs || !path) return NULL;
	for(size_t i = 0; i < sizeof(libc_dirs) / sizeof(libc_dirs[0]); ++i) {
		libc_dir_t *d = &libc_dirs[i];
		if(d->path[0]) continue;
		snprintf(d->path, sizeof(d->path), "%s", path);
		d->cursor = 0;
		return (DIR *)d;
	}
	return NULL;
}

int
closedir(DIR *dir)
{
	libc_dir_t *d = (libc_dir_t *)dir;
	if(d && d >= libc_dirs && d < libc_dirs + sizeof(libc_dirs) / sizeof(libc_dirs[0]))
		d->path[0] = '\0';
	return 0;
}

/* ---- the string set over the allowed mem set ---- */

char *
strcpy(char *d, const char *s)
{
	char *start = d;
	while((*d++ = *s++));
	return start;
}

char *
strchr(const char *s, int c)
{
	while(*s != (char)c) {
		if(!*s) return NULL;
		++s;
	}
	return (char *)s;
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

char *
strstr(const char *h, const char *n)
{
	if(!*n) return (char *)h;
	for(; *h; ++h) {
		const char *hp = h, *np = n;
		while(*hp && *np && *hp == *np) ++hp, ++np;
		if(!*np) return (char *)h;
	}
	return NULL;
}

int
strcmp(const char *a, const char *b)
{
	while(*a && *a == *b) ++a, ++b;
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int
strncmp(const char *a, const char *b, size_t n)
{
	while(n && *a && *a == *b) { ++a, ++b, --n; }
	return n ? (int)(unsigned char)*a - (int)(unsigned char)*b : 0;
}

void *
memchr(const void *s, int c, size_t n)
{
	const unsigned char *p = (const unsigned char *)s;
	for(size_t i = 0; i < n; ++i)
		if(p[i] == (unsigned char)c) return (void *)(p + i);
	return NULL;
}

/* ---- the misc state: errno, the environment, the traps ---- */

static int libc_errno;

int *
__errno(void)
{
	return &libc_errno;
}

int *
__errno_location(void)
{
	return __errno();
}

char *
getenv(const char *)
{
	return NULL;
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

int
atoi(const char *text)
{
	int value = 0;
	bool negative = false;
	while(*text == ' ') ++text;
	if(*text == '-') negative = true, ++text;
	while(*text >= '0' && *text <= '9')
		value = value * 10 - (*text++ - '0');
	return negative ? value : -value;
}

/* ---- the bounded sort (context.c's decayed-counter ranking) ---- */

void
qsort(void *base, size_t count, size_t size,
	int (*compare)(const void *, const void *))
{
	/* insertion sort: the bounded sets (<= 256 counters) and the
	 * near-sorted inputs make it linear in practice */
	char *items = (char *)base;
	char key[128];
	if(size > sizeof(key)) return; /* unsupported element size */
	for(size_t i = 1; i < count; ++i) {
		memcpy(key, items + i * size, size);
		size_t j = i;
		while(j && compare(items + (j - 1) * size, key) > 0) {
			memcpy(items + j * size, items + (j - 1) * size, size);
			--j;
		}
		memcpy(items + j * size, key, size);
	}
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

clock_t
clock(void)
{
	return (clock_t)(libc_time && libc_time->now_us ? libc_time->now_us() / 1000u : 0u);
}

/* The wall-clock conversion: the app binds the calendar through
 * volvelle_libc_set_calendar; absent binding, the fields stay zero. */
static uint16_t calendar_year;
static uint8_t calendar_month, calendar_day, calendar_hour;
static uint8_t calendar_minute, calendar_second, calendar_weekday;

void
volvelle_libc_set_calendar(uint16_t year, uint8_t month, uint8_t day,
	uint8_t hour, uint8_t minute, uint8_t second, uint8_t weekday)
{
	calendar_year = year, calendar_month = month, calendar_day = day;
	calendar_hour = hour, calendar_minute = minute, calendar_second = second;
	calendar_weekday = weekday;
}

struct tm *
localtime_r(const time_t *, struct tm *result)
{
	memset(result, 0, sizeof(*result));
	result->tm_year = calendar_year - 1900;
	result->tm_mon = calendar_month ? calendar_month - 1 : 0;
	result->tm_mday = calendar_day;
	result->tm_hour = calendar_hour;
	result->tm_min = calendar_minute;
	result->tm_sec = calendar_second;
	result->tm_wday = calendar_weekday;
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


int
snprintf(char *buffer, size_t size, const char *format, ...)
{
	/* the format verbs the app uses: %s, %u, %d, %08u, %02u, %04u,
	 * %lu, %zu — the bounded hand walk */
	__builtin_va_list args;
	__builtin_va_start(args, format);
	size_t at = 0;
	for(const char *f = format; *f && at + 1 < size; ++f) {
		if(*f != '%') { buffer[at++] = *f; continue; }
		++f;
		if(*f == '0' && f[1] >= '0' && f[1] <= '9') {
			const unsigned pad = f[1] - '0';
			if(f[2] == 'u') {
				unsigned v = (unsigned)__builtin_va_arg(args, unsigned);
				char digits[10];
				unsigned n = 0;
				do { digits[n++] = '0' + v % 10u; v /= 10u; } while(v);
				while(pad > n && at + 1 < size) buffer[at++] = '0';
				while(n && at + 1 < size) buffer[at++] = digits[--n];
				f += 2;
			} else {
				buffer[at++] = *f;
			}
		} else if(*f == 's') {
			const char *s = __builtin_va_arg(args, const char *);
			if(!s) s = "(null)";
			while(*s && at + 1 < size) buffer[at++] = *s++;
		} else if(*f == 'u') {
			unsigned v = (unsigned)__builtin_va_arg(args, unsigned);
			char digits[10];
			unsigned n = 0;
			do { digits[n++] = '0' + v % 10u; v /= 10u; } while(v);
			while(n && at + 1 < size) buffer[at++] = digits[--n];
		} else if(*f == 'd') {
			int v = __builtin_va_arg(args, int);
			if(v < 0 && at + 1 < size) { buffer[at++] = '-'; v = -v; }
			char digits[10];
			unsigned n = 0;
			do { digits[n++] = '0' + v % 10; v /= 10; } while(v);
			while(n && at + 1 < size) buffer[at++] = digits[--n];
		} else {
			buffer[at++] = *f;
		}
	}
	__builtin_va_end(args);
	buffer[at] = '\0';
	return (int)at;
}

int
sscanf(const char *text, const char *format, ...)
{
	/* the one call shape: "nc %127s %u" — the host and port from the
	 * Console transport request */
	__builtin_va_list args;
	__builtin_va_start(args, format);
	int fields = 0;
	while(*text == ' ') ++text;
	if(*format == 'n' && format[1] == 'c') {
		format += 2;
		while(*text == ' ') ++text;
		if(!*text) { __builtin_va_end(args); return 0; }
		{
			char *out = __builtin_va_arg(args, char *);
			const unsigned cap = (unsigned)__builtin_va_arg(args, unsigned);
			unsigned n = 0;
			while(*text && *text != ' ' && n + 1 < cap)
				out[n++] = *text++;
			out[n] = '\0';
			if(n) ++fields;
		}
		while(*format && *format != '%') ++format;
		if(*format == '%') {
			++format;
			if(*format == 'u') {
				unsigned *out = (unsigned *)__builtin_va_arg(args, unsigned *);
				unsigned v = 0;
				while(*text >= '0' && *text <= '9')
					v = v * 10u + (unsigned)(*text++ - '0');
				*out = v;
				++fields;
			}
		}
	}
	__builtin_va_end(args);
	return fields;
}

int
fprintf(FILE *stream, const char *format, ...)
{
	/* the app's diagnostics drop (no Console surface on the GUI
	 * session); the ROM-facing surfaces carry everything */
	(void)stream; (void)format;
	return 0;
}

int
access(const char *path, int how)
{
	if(!libc_fs || !libc_fs->stat) return -1;
	solar_os_native_fs_metadata_v1_t metadata;
	return libc_fs->stat(path, &metadata) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

int
clock_gettime(clockid_t, struct timespec *ts)
{
	if(ts) ts->tv_sec = (time_t)time(NULL), ts->tv_nsec = 0;
	return 0;
}

float
fabsf(float value)
{
	return value < 0.0f ? -value : value;
}

float
sqrtf(float value)
{
	/* the bounded Newton-Raphson (the observation feed's magnitudes
	 * converge in three iterations) */
	if(value <= 0.0f) return 0.0f;
	float guess = value > 1.0f ? value / 2.0f : value;
	for(int i = 0; i < 3; ++i)
		guess = (guess + value / guess) / 2.0f;
	return guess;
}

struct _reent *__getreent(void)
{
	static struct { int dummy; } libc_reent_storage;
	return (struct _reent *)&libc_reent_storage;
}


int
mkdir(const char *path, mode_t mode)
{
	(void)mode;
	if(!libc_fs || !libc_fs->mkdir) return -1;
	return libc_fs->mkdir(path, true, true) == SOLAR_OS_NATIVE_OK ? 0 : -1;
}

} /* extern "C" */
