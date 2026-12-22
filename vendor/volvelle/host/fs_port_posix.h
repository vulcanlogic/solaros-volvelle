/* POSIX file adapter for the Volvelle host environment (VolvelleFs).
 * SPDX-License-Identifier: EUPL-1.2
 *
 * The per-platform seam: on macOS the working root is a directory on a
 * POSIX filesystem (the per-app working root under apps/<id>/); on the
 * T-Deck Max the same vtable is implemented over LittleFS/NVS. Paths are
 * relative to the bound root and escapes are rejected before the syscalls.
 */
#ifndef VOLVELLE_FS_PORT_POSIX_H
#define VOLVELLE_FS_PORT_POSIX_H

#include "volvelle_env.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Binds @root as the working root; copies the path. The returned adapter
 * is statically owned (one per process — the VolvelleFs vtable has no
 * destructor contract). */
const VolvelleFs *fs_port_posix(const char *root);


#ifdef __cplusplus
}
#endif

#endif /* VOLVELLE_FS_PORT_POSIX_H */
