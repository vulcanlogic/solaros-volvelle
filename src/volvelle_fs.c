/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_fs.c — the File-device substrate over the fs service. */
#include "volvelle_fs.h"

#include <string.h>
#include "volvelle_compat.h"
#include "volvelle_solaros.h"

bool
volvelle_fs_bind(volvelle_fs_t *volume, const solar_os_native_fs_api_v1_t *fs,
	const char *slug)
{
	if(!volume || !fs || !fs->default_path || !fs->resolve) return false;
	memset(volume, 0, sizeof(*volume));
	volume->fs = fs;
	if(fs->default_path(VOLVELLE_DATA_ROOT_RELATIVE, volume->data_root,
		sizeof(volume->data_root)) != SOLAR_OS_NATIVE_OK)
		return false;
	{
		sp_buf_t buf = { volume->host_store, sizeof(volume->host_store), 0 };
		sp_puts(&buf, VOLVELLE_HOST_STORE);
	}
	if(slug) {
		/* Scratch buffer: the resolve output must never alias its cwd
		 * argument (the fortified libc rejects the overlap). */
		char scratch[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(!volvelle_slug_valid(slug)) return false;
		if(fs->resolve(volume->data_root, VOLVELLE_APPS_SUBDIR, scratch,
			sizeof(scratch)) != SOLAR_OS_NATIVE_OK)
			return false;
		if(fs->resolve(scratch, slug, volume->workspace,
			sizeof(volume->workspace)) != SOLAR_OS_NATIVE_OK)
			return false;
	} else {
		{
			sp_buf_t buf = { volume->workspace, sizeof(volume->workspace), 0 };
			sp_puts(&buf, volume->data_root);
		}
	}
	/* The per-ROM working root exists from install; create it on demand
	 * for the launch conveniences (mkdir -p semantics). */
	(void)fs->mkdir(volume->workspace, true, true);
	return true;
}

bool
volvelle_fs_resolve(const volvelle_fs_t *volume, const char *rom_path,
	char *out, size_t capacity)
{
	if(!volume || !volume->fs || !rom_path) return false;
	/* Absolute ROM paths are workspace-rooted in ROM space; relative
	 * paths join against the working root. The fs resolve() does the
	 * lexical work; the containment check then rejects any escape. */
	if(rom_path[0] == '/') {
		if(volume->fs->resolve(volume->workspace, rom_path + 1, out, capacity) !=
			SOLAR_OS_NATIVE_OK)
			return false;
	} else if(volume->fs->resolve(volume->workspace, rom_path, out, capacity) !=
		SOLAR_OS_NATIVE_OK)
		return false;
	return volvelle_path_contains(volume->workspace, out);
}

void
volvelle_ctl_reset(volvelle_ctl_set_t *set)
{
	if(!set) return;
	memset(set, 0, sizeof(*set));
}

volvelle_ctl_t *
volvelle_ctl_get(volvelle_ctl_set_t *set, const char *path, volvelle_ctl_kind_t kind)
{
	if(!set || !path || kind == VOLVELLE_CTL_NONE) return NULL;
	for(size_t i = 0; i < set->count; ++i)
		if(sp_strcmp(set->entries[i].path, path) == 0) return &set->entries[i];
	if(set->count >= sizeof(set->entries) / sizeof(set->entries[0])) return NULL;
	{
		volvelle_ctl_t *entry = &set->entries[set->count++];
		memset(entry, 0, sizeof(*entry));
		entry->path = path;
		entry->kind = kind;
		return entry;
	}
}

bool
volvelle_ctl_take(volvelle_ctl_t *ctl, char *out, size_t capacity)
{
	if(!ctl || !ctl->pending) return false;
	if(out) {
		const size_t copy = ctl->length < capacity - 1 ? ctl->length : capacity - 1;
		memcpy(out, ctl->buffer, copy);
		out[copy] = '\0';
	}
	ctl->length = 0;
	ctl->pending = false;
	++ctl->revision;
	return true;
}
