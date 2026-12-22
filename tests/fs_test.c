/* SPDX-License-Identifier: EUPL-1.2 */
/* fs_test — the File-device substrate: root binding, ROM-relative path
 * resolution, and the per-ROM synthetic control instances. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "volvelle_fs.h"
#include "volvelle_fs.h"
#include "volvelle_solaros.h"

/* A minimal fake fs service: paths resolve as <cwd>/<argument> with the
 * same lexical rules as the real service. */
static int
fake_resolve(const char *cwd, const char *argument, char *path, size_t capacity)
{
	if(!cwd) cwd = "/";
	if(argument[0] == '/') argument++;
	if(snprintf(path, capacity, "%s/%s", cwd, argument) < 0)
		return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
	return SOLAR_OS_NATIVE_OK;
}

static int
fake_join(const char *base, const char *relative, char *out, size_t capacity)
{
	return fake_resolve(base, relative, out, capacity);
}

static int
fake_mkdir(const char *path, bool parents, bool exist_ok)
{
	(void)path; (void)parents; (void)exist_ok;
	return SOLAR_OS_NATIVE_OK;
}

static int
fake_default_path(const char *relative, char *path, size_t capacity)
{
	return fake_resolve("", relative, path, capacity);
}

static const solar_os_native_fs_api_v1_t fake_fs = {
	.abi_version = SOLAR_OS_NATIVE_FS_ABI,
	.struct_size = sizeof(fake_fs),
	.resolve = fake_resolve,
	.join = fake_join,
	.default_path = fake_default_path,
	.mkdir = fake_mkdir,
};

int
main(void)
{
	volvelle_fs_t volume;
	volvelle_ctl_set_t controls;
	volvelle_ctl_t *entry;
	char buffer[64];
	char resolved[512];

	/* Bind the per-ROM working root under the data root. */
	assert(volvelle_fs_bind(&volume, &fake_fs, "edit"));
	assert(strcmp(volume.data_root, "/volvelle") == 0);
	assert(strcmp(volume.workspace, "/volvelle/apps/edit") == 0);
	assert(strcmp(volume.host_store, "/flash/volvelle/host") == 0);
	/* No slug binds the shell data root itself. */
	assert(volvelle_fs_bind(&volume, &fake_fs, NULL));
	assert(strcmp(volume.workspace, "/volvelle") == 0);
	/* An invalid slug refuses. */
	assert(!volvelle_fs_bind(&volume, &fake_fs, "Edit"));

	/* ROM-relative resolution stays inside the workspace. */
	(void)volvelle_fs_bind(&volume, &fake_fs, "edit");
	assert(volvelle_fs_resolve(&volume, "drafts/x.md", resolved, sizeof(resolved)));
	assert(strcmp(resolved, "/volvelle/apps/edit/drafts/x.md") == 0);
	assert(volvelle_fs_resolve(&volume, "/drafts/x.md", resolved, sizeof(resolved)));
	assert(strcmp(resolved, "/volvelle/apps/edit/drafts/x.md") == 0);
	/* The sandbox: an escape fails as the missing-path behavior. */
	assert(!volvelle_fs_resolve(&volume, "../../sys/plumb", resolved, sizeof(resolved)));
	assert(!volvelle_fs_resolve(&volume, "/../../etc/passwd", resolved, sizeof(resolved)));

	/* Synthetic control instances: create on demand, one pending
	 * message, replace semantics, take clears. */
	volvelle_ctl_reset(&controls);
	entry = volvelle_ctl_get(&controls, "sys/plumb", VOLVELLE_CTL_PLUMB);
	assert(entry);
	assert(volvelle_ctl_get(&controls, "sys/plumb", VOLVELLE_CTL_PLUMB) == entry);
	/* A take on a clear instance reports nothing pending. */
	assert(!volvelle_ctl_take(entry, buffer, sizeof(buffer)));
	assert(volvelle_ctl_get(&controls, "sys/ctl", VOLVELLE_CTL_CMD));
	/* The fixed set has room for the app mount policy; a ninth entry
	 * refuses rather than growing unbounded. */
	{
		const char *extra_paths[7] = {
			"sys/clock/ctl", "sys/radio/ctl", "sys/buzz", "sys/fs/mv",
			"sys/rrcp/spool/ctl", "sys/ui", "sys/one",
		};
		for(int i = 0; i < 6; ++i)
			assert(volvelle_ctl_get(&controls, extra_paths[i], VOLVELLE_CTL_CMD));
		assert(!volvelle_ctl_get(&controls, "sys/overflow", VOLVELLE_CTL_CMD));
	}

	return 0;
}
