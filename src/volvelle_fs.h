/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_fs.h — the File-device substrate over the SolarOS fs service
 * (docs/platform_solaros.md, Device mapping). Resolves every ROM-visible
 * path through the fs service first, so the absolute paths handed to the
 * portable core's stdio layer stay inside the sandbox the service
 * defines. Also owns the per-ROM synthetic `sys/` control-file instances
 * (SPEC.md §2.2, SD22). */
#ifndef VOLVELLE_FS_H
#define VOLVELLE_FS_H

#include <stdbool.h>
#include <stddef.h>
#include "solar_os_native_fs_abi.h"

#define VOLVELLE_HOST_STORE_MAX 64

/* The per-ROM File-device view: a working root on the default volume
 * plus the resolved data root for the sys/ mounts. */
typedef struct {
	const solar_os_native_fs_api_v1_t *fs;
	char data_root[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char workspace[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char host_store[VOLVELLE_HOST_STORE_MAX];
} volvelle_fs_t;

/* Resolves the data root (`<default-volume>/volvelle`) and, when slug is
 * non-NULL, the ROM working root `apps/<slug>/` under it. Returns false
 * when the fs service is missing or a path does not resolve; the caller
 * reports honest unavailability. */
bool volvelle_fs_bind(volvelle_fs_t *volume, const solar_os_native_fs_api_v1_t *fs,
	const char *slug);

/* Resolves a ROM-relative path to its absolute host path inside the
 * workspace. Returns false on any escape; the caller reports it as the
 * missing-path behavior (success = 0), honest per SPEC.md §2.1. */
bool volvelle_fs_resolve(const volvelle_fs_t *volume, const char *rom_path,
	char *out, size_t capacity);

/* The synthetic `sys/` control-file instance set, RAM-served in-module
 * (SD20). sys_mount_t is one writable instance; the fixed set covers the
 * writable control files of the app mount policy (SPEC.md §2.4): */
#define VOLVELLE_CONTROL_MAX 512

typedef enum {
	VOLVELLE_CTL_NONE = 0,
	VOLVELLE_CTL_PLUMB,  /* one pending message, consumed atomically */
	VOLVELLE_CTL_CMD,    /* one command line (sys/ctl, sys/buzz) */
} volvelle_ctl_kind_t;

typedef struct {
	const char *path; /* relative to the workspace: sys/plumb, sys/ctl */
	volvelle_ctl_kind_t kind;
	char buffer[VOLVELLE_CONTROL_MAX];
	size_t length;
	uint32_t revision;
	bool pending;
} volvelle_ctl_t;

/* The app's per-ROM instance set. The instance table is fixed, so both
 * File devices of one VM share it, and a VM restart drains it. */
typedef struct {
	volvelle_ctl_t entries[8];
	size_t count;
} volvelle_ctl_set_t;

void volvelle_ctl_reset(volvelle_ctl_set_t *set);
/* Finds (creating on demand) the instance for a sys/ path. */
volvelle_ctl_t *volvelle_ctl_get(volvelle_ctl_set_t *set, const char *path,
	volvelle_ctl_kind_t kind);
/* Takes the pending message: copies it out and clears the instance. */
bool volvelle_ctl_take(volvelle_ctl_t *ctl, char *out, size_t capacity);

#endif
