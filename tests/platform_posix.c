/* SPDX-License-Identifier: EUPL-1.2 */
/* platform_posix.c — the uxn_platform seam over plain POSIX stdio: the
 * bare-runner reference implementation (the app module implements the
 * same seam over the SolarOS fs service). */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "uxn2_core.h"

#ifndef FILE_MAX_NAME
#define FILE_MAX_NAME 256
#endif

static FILE *streams[2];
static DIR *dirs[2];
static char dir_paths[2][FILE_MAX_NAME];

int
uxn_platform_rom_open(const char *path)
{
	return (streams[0] = fopen(path, "rb")) != NULL;
}

int
uxn_platform_rom_read(Uint8 *dest, unsigned len)
{
	return (unsigned)fread(dest, 1, len, streams[0]);
}

void
uxn_platform_rom_close(void)
{
	if(streams[0]) fclose(streams[0]);
	streams[0] = NULL;
}

int
uxn_platform_file_resolve(const char *joined, char *resolved, size_t size)
{
	/* the bare runner has no sandbox beyond the lexical checks the
	 * core already did; the path is already the composed target */
	if(realpath(joined, resolved)) return 1;
	if(errno != ENOENT) return 0;
	{
		/* creation target: resolve the longest existing ancestor */
		char scratch[FILE_MAX_NAME];
		char leaf[FILE_MAX_NAME];
		snprintf(scratch, sizeof(scratch), "%s", joined);
		snprintf(leaf, sizeof(leaf), "%s", joined);
		char *slash;
		while((slash = strrchr(scratch, '/'))) {
			*slash = 0;
			if(realpath(scratch, resolved)) {
				const char *tail = strrchr(leaf, '/');
				snprintf(resolved + strlen(resolved),
					size - strlen(resolved), "/%s", tail ? tail + 1 : leaf);
				return 1;
			}
		}
	}
	return 0;
}

unsigned
uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir)
{
	struct stat st;
	*size = 0, *dir = 0;
	if(stat(path, &st) != 0) return 0;
	*size = (unsigned)st.st_size;
	*dir = S_ISDIR(st.st_mode);
	return 1;
}

unsigned
uxn_platform_file_open_read(unsigned id, const char *path)
{
	if(dirs[id]) { closedir(dirs[id]); dirs[id] = NULL; }
	{
		struct stat st;
		if(stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			if((dirs[id] = opendir(path))) {
				snprintf(dir_paths[id], sizeof(dir_paths[id]), "%s", path);
				return 1;
			}
			return 0;
		}
	}
	if(streams[id]) fclose(streams[id]);
	return (streams[id] = fopen(path, "rb")) != NULL;
}

unsigned
uxn_platform_file_open_write(unsigned id, const char *path, unsigned append)
{
	if(dirs[id]) { closedir(dirs[id]); dirs[id] = NULL; }
	if(streams[id]) fclose(streams[id]);
	return (streams[id] = fopen(path, append ? "ab" : "wb")) != NULL;
}

unsigned
uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len)
{
	return streams[id] ? (unsigned)fread(dest, 1, len, streams[id]) : 0;
}

unsigned
uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len)
{
	if(!streams[id]) return 0;
	{
		const unsigned written = (unsigned)fwrite(src, 1, len, streams[id]);
		return fflush(streams[id]) == 0 ? written : 0;
	}
}

void
uxn_platform_file_close(unsigned id)
{
	if(streams[id]) fclose(streams[id]);
	if(dirs[id]) closedir(dirs[id]);
	streams[id] = NULL;
	dirs[id] = NULL;
}

unsigned
uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap, unsigned *size, unsigned *dir)
{
	struct dirent *de;
	if(!dirs[id]) return 0;
	while((de = readdir(dirs[id]))) {
		struct stat st;
		char path[FILE_MAX_NAME * 2];
		if(snprintf(path, sizeof(path), "%s/%s", dir_paths[id], de->d_name) < 0)
			return 0;
		if(stat(path, &st) != 0) continue;
		snprintf(name, name_cap, "%s", de->d_name);
		*size = (unsigned)st.st_size;
		*dir = S_ISDIR(st.st_mode);
		return 1;
	}
	return 0;
}

unsigned
uxn_platform_file_delete(const char *path)
{
	return unlink(path) == 0;
}

unsigned
uxn_platform_file_make_dirs(const char *path)
{
	char scratch[FILE_MAX_NAME];
	snprintf(scratch, sizeof(scratch), "%s", path);
	for(char *s = scratch + 1; *s; s++) {
		if(*s == '/') {
			*s = 0;
			mkdir(scratch, 0755);
			*s = '/';
		}
	}
	return 1;
}
