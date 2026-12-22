/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_plumb.h — the sys/plumb seam between Volvelle ROMs and the
 * SolarOS plumb service (doc/design/plumb.md on the plumb branch; SPEC.md
 * §2.3). The message grammar is byte-compatible by design; this module
 * owns the module-side duties only: consuming the per-ROM control file,
 * translating workspace-rooted ROM paths, and re-serializing the open
 * request in the host-written form. Pure logic; the host tests run it
 * without the firmware. */
#ifndef VOLVELLE_PLUMB_H
#define VOLVELLE_PLUMB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The plumb service on the solar_os feature/plumb branch (expected to
 * merge): one `post` method stages a complete drop message and wakes the
 * consumer. Declared here until the firmware header lands, so this
 * checkout builds against main; the struct matches
 * include/solar_os_native_plumb_abi.h on the branch. */
#define SOLAR_OS_PLUMB_SERVICE "plumb"
#define SOLAR_OS_PLUMB_ABI 1U
typedef struct {
	uint32_t abi_version, struct_size;
	int (*post)(const char *sender, const char *message, size_t length);
} solar_os_plumb_service_v1_t;

/* Bounds mirrored from the plumb design document. */
#define VOLVELLE_PLUMB_MESSAGE_MAX 2048
#define VOLVELLE_PLUMB_KEY_MAX 255
#define VOLVELLE_PLUMB_VALUE_MAX 255
#define VOLVELLE_PLUMB_HEADER_MAX 32
#define VOLVELLE_PLUMB_PATH_MAX 255

/* Transport keys the resolver strips when building the open request:
 * they describe the journey, not the content. */
extern const char *const volvelle_plumb_transport_keys[];
extern const size_t volvelle_plumb_transport_key_count;

typedef struct {
	const char *key;   /* borrowed; NUL-terminated within value storage */
	const char *value;
} volvelle_plumb_header_t;

/* A parsed sys/plumb message. Pointers index into `storage`. */
typedef struct {
	char storage[VOLVELLE_PLUMB_MESSAGE_MAX + 1];
	size_t length;
	volvelle_plumb_header_t headers[VOLVELLE_PLUMB_HEADER_MAX];
	size_t header_count;
	const char *body;
	size_t body_length;
} volvelle_plumb_message_t;

/* Parses a sys/plumb control-file message: `key:value` headers with a
 * tolerated space or tab after the colon, one blank line, then the
 * optional free-form body. Tolerates a trailing carriage return. Rejects
 * duplicate keys, oversized keys and values, and control characters in
 * headers. Returns false for a malformed message; the caller drops it
 * with a host-side log, never a ROM error. */
bool volvelle_plumb_parse(const char *bytes, size_t length,
	volvelle_plumb_message_t *message);

/* Returns the first header value for key, or NULL. */
const char *volvelle_plumb_find(const volvelle_plumb_message_t *message,
	const char *key);

typedef enum {
	VOLVELLE_PLUMB_SERIALIZED = 0,
	VOLVELLE_PLUMB_TOO_LONG,
	VOLVELLE_PLUMB_BAD_KEY,
	VOLVELLE_PLUMB_BAD_VALUE,
} volvelle_plumb_status_t;

/* Re-serializes a message in the host-written open-request form:
 * reserved keys first in the order path, cursor, line, col, page, mode,
 * then other app-facing keys in first-appearance order; transport keys
 * stripped; one blank line; the body verbatim. Writes at most capacity
 * bytes and reports the needed length through *length. */
volvelle_plumb_status_t volvelle_plumb_open_request(
	const volvelle_plumb_message_t *message, char *out, size_t capacity,
	size_t *length);

/* Translates a ROM-originated path for the drop message: a path rooted
 * in ROM space ('/notes/todo.md') becomes a host path under the ROM's
 * workspace root; a relative path passes through for the resolver's
 * wdir join. Returns false when a resolved path would leave the
 * workspace (the containment rule belongs to this module, per the plumb
 * design document). */
bool volvelle_plumb_rom_path(const char *workspace_root, const char *rom_path,
	char *out, size_t capacity);

#endif
