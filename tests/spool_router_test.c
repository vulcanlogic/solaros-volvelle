/* SPDX-License-Identifier: EUPL-1.2 */
/* spool_router_test — the mailbox/Watch + Publish conventions: the seq
 * counters, staging plus rename, and the 32-pending bound. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>

#include "solar_os_native_fs_abi.h"
#include "volvelle_solaros.h"

uint32_t volvelle_spool_router_test(const solar_os_native_fs_api_v1_t *fs,
	const char *workspace, const char *route, const char *bytes, size_t size);

static int
fake_resolve(const char *cwd, const char *argument, char *path, size_t capacity)
{
	if(argument[0] == '/')
		return snprintf(path, capacity, "%s", argument) < 0
			? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_OK;
	if(!cwd || !*cwd) cwd = ".";
	return snprintf(path, capacity, "%s/%s", cwd, argument) < 0
		? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_OK;
}

static int
fake_default_path(const char *relative, char *path, size_t capacity)
{
	return fake_resolve(".", relative, path, capacity);
}

static int
fake_mkdir(const char *path, bool parents, bool exist_ok)
{
	char scratch[SOLAR_OS_NATIVE_FS_PATH_MAX + 2];
	size_t length = 0;
	(void)parents; (void)exist_ok;
	for(const char *it = path; *it && length < sizeof(scratch) - 2; ++it) {
		scratch[length++] = *it;
		if(*it == '/') {
			scratch[length] = '\0';
			(void)mkdir(scratch, 0755);
		}
	}
	scratch[length] = '\0';
	return mkdir(scratch, 0755) == 0 || errno == EEXIST
		? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_IO;
}

static int
fake_write(const char *path, const void *bytes, size_t size, bool append)
{
	FILE *file = fopen(path, append ? "ab" : "wb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_IO;
	if(size && fwrite(bytes, 1, size, file) != size) {
		fclose(file);
		return SOLAR_OS_NATIVE_ERROR_IO;
	}
	fclose(file);
	return SOLAR_OS_NATIVE_OK;
}

/* Real-directory scandir with the cursor contract. */
static int
fake_scandir(const char *path, uint64_t cursor, uint32_t limit,
	solar_os_native_fs_entry_v1_t *entries, uint32_t *count, uint64_t *next,
	bool *more)
{
	DIR *dir = opendir(path);
	struct dirent *de;
	uint32_t index = 0, found = 0;
	if(!dir) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	while((de = readdir(dir))) {
		if(de->d_name[0] == '.') continue;
		if((uint64_t)index < cursor) { ++index; continue; }
		if(found >= limit) break;
		memset(&entries[found], 0, sizeof(entries[found]));
		for(size_t ci = 0; ci + 1 < sizeof(entries[found].name) && de->d_name[ci]; ++ci)
			entries[found].name[ci] = de->d_name[ci];
		entries[found].metadata.type = SOLAR_OS_NATIVE_FS_FILE;
		++found, ++index;
	}
	closedir(dir);
	*count = found;
	*next = cursor + found;
	*more = found == limit;
	return SOLAR_OS_NATIVE_OK;
}

static int
fake_read(const char *path, void *bytes, size_t capacity, size_t *read_bytes)
{
	FILE *file = fopen(path, "rb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	*read_bytes = fread(bytes, 1, capacity, file);
	fclose(file);
	return SOLAR_OS_NATIVE_OK;
}

static int
fake_rename(const char *from, const char *to)
{
	return rename(from, to) == 0
		? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_IO;
}

static const solar_os_native_fs_api_v1_t fake_fs = {
	.abi_version = SOLAR_OS_NATIVE_FS_ABI,
	.struct_size = sizeof(fake_fs),
	.resolve = fake_resolve,
	.join = fake_resolve,
	.default_path = fake_default_path,
	.mkdir = fake_mkdir,
	.read = fake_read,
	.scandir = fake_scandir,
	.rename = fake_rename,
	.write = fake_write,
};

int
main(void)
{
	if(system("rm -rf spool-rt") != 0) {
		/* a missing scratch dir is fine; failure surfaces below */
	}
	/* The sequence counters: per-route, monotonic, eight-digit. */
	const char *job = "id: 1\nschema: test\n\nbody\n--end--\n";
	assert(volvelle_spool_router_test(&fake_fs, "spool-rt", "mail/imap",
		job, strlen(job)) == 1);
	assert(volvelle_spool_router_test(&fake_fs, "spool-rt", "mail/imap",
		job, strlen(job)) == 2);
	/* A different route counts independently. */
	assert(volvelle_spool_router_test(&fake_fs, "spool-rt", "mail/winlink",
		job, strlen(job)) == 1);
	/* The staged files land in the route directories. */
	{
		FILE *first = fopen("spool-rt/spool/in/mail/imap/00000001.msg", "rb");
		assert(first != NULL);
		fclose(first);
	}
	/* Oversized messages refuse. */
	{
		char big[VOLVELLE_SPOOL_MESSAGE_MAX + 2];
		memset(big, 'x', sizeof(big) - 1);
		big[sizeof(big) - 1] = '\0';
		assert(volvelle_spool_router_test(&fake_fs, "spool-rt", "mail/imap",
			big, sizeof(big) - 1) == 0);
	}

	printf("spool_router_test: ok\n");
	return 0;
}
