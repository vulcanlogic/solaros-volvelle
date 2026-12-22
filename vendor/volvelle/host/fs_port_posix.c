/* POSIX file adapter for the Volvelle host environment (VolvelleFs).
 * SPDX-License-Identifier: EUPL-1.2
 */
#include "fs_port_posix.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static char fsRoot[PATH_MAX];

static int resolvePath(const char *rel, char *out, size_t cap)
{
	if (!rel || rel[0] == '/') {
		return -1; /* absolute paths never resolve through the root */
	}
	/* the §2.1 sandbox: no `..` component ever escapes the root */
	for (const char *s = rel; *s; s++) {
		if (s[0] == '.' && s[1] == '.' && (s == rel || s[-1] == '/') &&
		    (s[2] == '/' || !s[2])) {
			return -1;
		}
	}
	if ((size_t)snprintf(out, cap, "%s/%s", fsRoot, rel) >= cap) {
		return -1;
	}
	return 0;
}

static long fsList(void *ud, const char *path, VolvelleFsEntry *out, long cap)
{
	(void)ud;
	char full[PATH_MAX];
	if (resolvePath(path && path[0] ? path : ".", full, sizeof full) != 0) {
		return -1;
	}
	DIR *d = opendir(full);
	if (!d) {
		return -1;
	}
	long n = 0;
	struct dirent *e = 0;
	while ((e = readdir(d)) != 0 && n < cap) {
		const char *name = e->d_name;
		if (name[0] == '.') {
			continue; /* dotfiles skipped, mirroring FsPort.listEntries */
		}
		if (n >= cap) {
			break;
		}
		struct stat st;
		char child[PATH_MAX];
		snprintf(child, sizeof child, "%s/%s", full, name);
		const int isDir = stat(child, &st) == 0 && S_ISDIR(st.st_mode);
		VolvelleFsEntry *slot = &out[n];
		if (strlen(name) >= sizeof slot->name) {
			continue;
		}
		strcpy(slot->name, name);
		slot->dir = isDir;
		n++;
	}
	closedir(d);
	/* sorted by name */
	for (long i = 0; i + 1 < n; i++) {
		for (long j = 0; j + 1 < n - i; j++) {
			if (strcmp(out[j].name, out[j + 1].name) > 0) {
				const VolvelleFsEntry tmp = out[j];
				out[j] = out[j + 1];
				out[j + 1] = tmp;
			}
		}
	}
	return n;
}

static long fsRead(void *ud, const char *path, uint8_t *out, long cap)
{
	(void)ud;
	char full[PATH_MAX];
	if (resolvePath(path, full, sizeof full) != 0) {
		return -1;
	}
	FILE *f = fopen(full, "rb");
	if (!f) {
		return -1;
	}
	const long n = (long)fread(out, 1, (size_t)cap, f);
	fclose(f);
	return n;
}

static int mkdirs(const char *path)
{
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof tmp, "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
				return -1;
			}
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
		return -1;
	}
	return 0;
}

static int fsWrite(void *ud, const char *path, const uint8_t *data, long len)
{
	(void)ud;
	char full[PATH_MAX];
	if (resolvePath(path, full, sizeof full) != 0) {
		return -1;
	}
	/* create parent directories (WriteKV contract) */
	char parent[PATH_MAX];
	snprintf(parent, sizeof parent, "%s", full);
	char *slash = strrchr(parent, '/');
	if (slash) {
		*slash = '\0';
		if (mkdirs(parent) != 0) {
			return -1;
		}
	}
	FILE *f = fopen(full, "wb");
	if (!f) {
		return -1;
	}
	const size_t n = fwrite(data, 1, (size_t)len, f);
	fclose(f);
	return n == (size_t)len ? 0 : -1;
}

static int fsRemove(void *ud, const char *path)
{
	(void)ud;
	char full[PATH_MAX];
	if (resolvePath(path, full, sizeof full) != 0) {
		return -1;
	}
	/* unlink a file; also try to prune now-empty .kv parents so the
	 * working root stays clean (best effort, absence is fine) */
	if (unlink(full) != 0 && errno != ENOENT) {
		return -1;
	}
	char parent[PATH_MAX];
	snprintf(parent, sizeof parent, "%s", full);
	for (char *slash = strrchr(parent, '/'); slash; slash = strrchr(parent, '/')) {
		*slash = '\0';
		if (!strstr(parent, "/.kv") && !strstr(parent, "/.kv/") ) {
			break; /* only prune inside the .kv tree */
		}
		if (rmdir(parent) != 0) {
			break;
		}
	}
	return 0;
}

static int fsExists(void *ud, const char *path)
{
	(void)ud;
	char full[PATH_MAX];
	if (resolvePath(path, full, sizeof full) != 0) {
		return 0;
	}
	struct stat st;
	return stat(full, &st) == 0;
}

static const VolvelleFs posixFs = {
    0, fsList, fsRead, fsWrite, fsRemove, fsExists
};

const VolvelleFs *fs_port_posix(const char *root)
{
	if (!root) {
		return 0;
	}
	if ((size_t)snprintf(fsRoot, sizeof fsRoot, "%s", root) >= sizeof fsRoot) {
		return 0;
	}
	return &posixFs;
}
