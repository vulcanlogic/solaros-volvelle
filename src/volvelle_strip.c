/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_strip.c — the prefixed accessors the app needs beyond the
 * svm_* surface of the vendored status VM. Compiled with the same
 * VOLVELLE_INSTANCE_PREFIX=st_ defines as status_vm.c and the second
 * core instance (see build.py ST_INSTANCE_DEFINES); the prefix must
 * stay defined wherever these mapped symbols expand. */
#define VOLVELLE_INSTANCE_PREFIX st_
#include "uxn2_core.h"

void
strip_set_file_root(const char *root)
{
	core_set_file_root(root);
}
