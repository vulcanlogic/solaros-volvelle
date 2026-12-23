/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_solaros.h — shared constants for the Volvelle SolarOS modules:
 * the data-root layout (docs/platform_solaros.md "Storage layout"), the
 * slug grammar, and the spool message bounds (utility.md §7.6). The
 * three packages compile this header; only the app links the host layer.
 */
#ifndef VOLVELLE_SOLAROS_H
#define VOLVELLE_SOLAROS_H

#include <stdbool.h>
#include <stdint.h>
#include "solar_os_native_service_abi.h"
#include <stddef.h>
#include <stdint.h>

/* The data root lives on the default volume; the fs service resolves it,
 * so the module never hardcodes a mount path. */
#define VOLVELLE_DATA_ROOT_RELATIVE "volvelle"
#define VOLVELLE_APPS_SUBDIR "apps"
#define VOLVELLE_SYS_SUBDIR "sys"
#define VOLVELLE_SPOOL_SUBDIR "spool"
/* The host-owned store is pinned to internal flash regardless of the
 * default volume: keyring, RNS identity, provenance grants. */
#define VOLVELLE_HOST_STORE "/flash/volvelle/host"

/* The slug grammar shared with plumb target names and the install
 * convenience (SPEC.md §6.4). */
bool volvelle_slug_valid(const char *slug);

/* Spool message grammar (utility.md §7.6): eight-digit counter filenames
 * with a .msg suffix, per-route and per-direction counters persisted by
 * the host in the .seq dotfile. */
#define VOLVELLE_SPOOL_SEQ_DIGITS 8
#define VOLVELLE_SPOOL_MESSAGE_MAX 2048
#define VOLVELLE_SPOOL_PENDING_MAX 32
#define VOLVELLE_SPOOL_HEADER_MAX 32
#define VOLVELLE_SPOOL_VALUE_MAX 255

/* Formats the eight-digit counter filename. Returns false when seq
 * exceeds the eight-digit space. */
bool volvelle_spool_seq_name(uint32_t seq, char *out, size_t capacity);

/* Validates one spool message: `key: value` headers (tolerant of the
 * space after the colon), one blank line, a flat body, and the final
 * `--end--` line, within the 2048-byte bound. Returns false for a
 * truncated body, a missing terminator, or an oversized message; the
 * consumer rejects and deletes such a file, never retries it. */
bool volvelle_spool_message_complete(const char *bytes, size_t length);

/* Lexical path containment: candidate stays inside root. Both are
 * normalized absolute paths; ".." beyond the root fails. */
bool volvelle_path_contains(const char *root, const char *candidate);

/* The messaging-library discovery ABI (the local firmware's
 * solar_os_native_message_provider_abi.h). Older firmware revisions
 * register library classes at install and carry no discovery table; the
 * shim lets this module compile against both. The guard defers to the
 * firmware's own declaration when present. */
#ifndef SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI
#define SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI 0x4d534701U
typedef struct {
	uint32_t abi_version, struct_size;
	int (*discover)(solar_os_native_handle_t library_lease);
} solar_os_native_message_provider_discovery_v1_t;
#endif

/* The saved-config (settings.blob) ABI shim, the same portability
 * pattern as the discovery shim: the firmware declaration wins. */
#ifndef SOLAR_OS_NATIVE_SAVED_CONFIG_SERVICE
#define SOLAR_OS_NATIVE_SAVED_CONFIG_SERVICE "settings.blob"
#define SOLAR_OS_NATIVE_SAVED_CONFIG_ABI 1U
typedef bool (*solar_os_native_saved_config_validate_fn)(const void *bytes, size_t size);
typedef struct {
	uint32_t abi_version, struct_size;
	int (*open)(const char *name, solar_os_native_handle_t *config);
	int (*load)(solar_os_native_handle_t config, void *bytes, size_t capacity,
		size_t *size, solar_os_native_saved_config_validate_fn validate);
	int (*save)(solar_os_native_handle_t config, const void *bytes, size_t size);
	int (*close)(solar_os_native_handle_t config);
} solar_os_native_saved_config_api_v1_t;
static inline const solar_os_native_saved_config_api_v1_t *
solar_os_native_saved_config_get(
	const void *(*lookup)(const char *, uint32_t, uint32_t), uint32_t minimum_size)
{
	const void *api = lookup ? lookup(SOLAR_OS_NATIVE_SAVED_CONFIG_SERVICE,
		SOLAR_OS_NATIVE_SAVED_CONFIG_ABI, minimum_size) : NULL;
	return api;
}
#endif

#endif
