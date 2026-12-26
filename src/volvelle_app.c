/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_app.c — the Volvelle app module for SolarOS
 * (docs/platform_solaros.md). Lifecycle ABI 2: a resumable GUI session
 * whose guest state (the two Uxn VMs included) survives suspend and
 * session switches inside the module.
 *
 * This first vertical slice boots one foreground VM (single-ROM mode from
 * argv, or the launcher in full-shell mode) on the portable core, binds
 * the per-ROM File-device view over the fs service, delivers the HAL
 * events, presents the frame through the foreground video API, and
 * fulfills the allowlisted E1 dial requests over stream.tcp. The status
 * strip VM, Factotum, the context engine, and the portable host layer's
 * cadence port are the next bring-up slices; see the README.
 */
#include <stdio.h>
#include <string.h>

#include "solar_os_native_client.h"
#include "solar_os_native_app_abi.h"
#include "solar_os_native_stream_abi.h"
#include "solar_os_native_tcp_stream_abi.h"

#include "uxn2_core.h"
#include "volvelle_fs.h"
#include "volvelle_hal.h"
#include "volvelle_screen.h"
#include "status_vm.h"
#include "volvelle_plumb.h"
#include "volvelle_roms.h"
#include "volvelle_solaros.h"
#include "rom_meta.h"
#include "context.h"
#include "factotum.h"
#include <stdlib.h>
#include "solar_os_native_sensors_abi.h"
#include "volvelle_env.h"

SOLAR_OS_NATIVE_APP_MANIFEST = {
	.magic = SOLAR_OS_NATIVE_APP_MANIFEST_MAGIC,
	.lifecycle_abi = SOLAR_OS_NATIVE_APP_LIFECYCLE_ABI,
	.struct_size = sizeof(solar_os_native_app_manifest_v2_t),
	.app_class = SOLAR_OS_NATIVE_APP_CLASS_GUI,
	.flags = SOLAR_OS_NATIVE_APP_RESUMABLE | SOLAR_OS_NATIVE_APP_POINTER_EVENTS,
	.worker_stack_bytes = 16384,
	.worker_priority = 2,
	/* Admission minima for two 64 KB VMs, the composite frame, and the
	 * working set (bring-up item: measure, do not assume). */
	.minimum_internal_bytes = 32U * 1024U,
	.minimum_psram_bytes = 512U * 1024U,
	.tick_interval_ms = 20,
	.id = "volvelle",
	.summary = "Volvelle shell",
	.file_extensions = ".rom",
};

static const solar_os_native_host_api_v1_t *host;
static const solar_os_native_fs_api_v1_t *fs_service;
static const solar_os_native_memory_api_v1_t *memory_service;
static const solar_os_native_foreground_api_v1_t *foreground;
static const solar_os_native_tcp_stream_api_v1_t *tcp;
static const solar_os_native_stream_api_v1_t *streams;
static const solar_os_plumb_service_v1_t *plumb;
static const solar_os_native_sensors_api_v1_t *sensors;
static const solar_os_native_jobs_api_v1_t *jobs_service;
static const solar_os_native_saved_config_api_v1_t *config_service;
static solar_os_native_handle_t config_handle;

/* The host preferences blob backing sys/config/ (small, NVS-backed):
 * the font-scale step, the global alert mode, and the projection
 * switch. One byte-preserved record; unknown sizes restore defaults. */
struct VolvelleConfig {
	uint8_t magic[2];   /* "VC" */
	uint8_t font_scale; /* 0 compact, 1 standard, 2 large */
	uint8_t alert_mode; /* 0 normal, 1 watch, 2 silent */
	uint8_t projection; /* the messaging projection switch, DEFAULT off */
};

static struct VolvelleConfig config = {
	.magic = {'V', 'C'}, .font_scale = 1, .alert_mode = 0, .projection = 0,
};

static const char *
config_alert_name(void)
{
	switch(config.alert_mode) {
	case 1: return "watch";
	case 2: return "silent";
	default: return "normal";
	}
}

/* Loads the persisted config blob; missing, malformed, or foreign
 * records restore defaults, never an error. */
static void
config_load(void)
{
	if(!config_service) return;
	if(!config_handle && config_service->open("volvelle", &config_handle) !=
		SOLAR_OS_NATIVE_OK)
		return;
	{
		struct VolvelleConfig loaded;
		size_t size = 0;
		if(config_service->load(config_handle, &loaded, sizeof(loaded),
			&size, NULL) != SOLAR_OS_NATIVE_OK || size < sizeof(loaded) ||
			loaded.magic[0] != 'V' || loaded.magic[1] != 'C')
			return;
		if(loaded.font_scale <= 2) config.font_scale = loaded.font_scale;
		if(loaded.alert_mode <= 2) config.alert_mode = loaded.alert_mode;
		config.projection = loaded.projection ? 1 : 0;
	}
}
static const solar_os_native_inbox_api_v1_t *inbox_service;
static void *factotum_service; /* the Factotum agent, re-created per boot */
/* The keystore root: pinned to internal flash (VOLVELLE_HOST_STORE).
 * VOLVELLE_HOST_STORE_DIR overrides it for host tests, which run without
 * a flash partition. */
static const char host_store_default[] = VOLVELLE_HOST_STORE;
static char host_store[96];

/* The context engine's at-rest vtable (§4.1): the store persists only
 * as ciphertext through Factotum's aead proto. */
static int context_aead_seal(void *ud, const char *store, const uint8_t *in,
	size_t in_n, uint8_t **out, size_t *out_n)
{
	return factotum_aead_seal((const char *)ud, store, NULL, 0, in, in_n,
		out, out_n) == 1;
}

static int context_aead_open(void *ud, const char *store, const uint8_t *in,
	size_t in_n, uint8_t **out, size_t *out_n)
{
	return factotum_aead_open((const char *)ud, store, NULL, 0, in, in_n,
		out, out_n) == 1;
}

static const struct CxAead context_aead = {
	.ud = (void *)host_store,
	.seal = context_aead_seal,
	.open = context_aead_open,
};
static const solar_os_native_power_api_v1_t *power;
static const solar_os_native_time_api_v1_t *time_service;
static bool context_moving;

static volvelle_fs_t volume;
static uint8_t held_buttons, delivered_buttons;
static bool single_rom;
static char booted_rom[VOLVELLE_PLUMB_PATH_MAX + 1];

static volvelle_screen_t *screen;
static bool vm2_resident;   /* VM #2 holds guest RAM across swaps */
static struct ContextEngine context; /* memory-only until Factotum lands */
static char current_ctx[12]; /* "launcher" or an app slug */

/* The platform filesystem seam over the fs service
 * (docs/platform_solaros.md, "File 0xa0/0xb0"). Both Varvara File
 * devices keep independent open states here; the read-ahead buffers
 * small reads (the read-session pin, SD36). */
#define SEAM_READ_AHEAD 1024u

typedef struct {
	bool stream_open, dir_open;
	uint64_t offset;
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	Uint8 read_buffer[SEAM_READ_AHEAD];
	size_t read_index, read_count;
	uint32_t read_revision;
} seam_file_t;

static seam_file_t seam_files[2];
static unsigned last_dir_index[2];
static FILE *rom_stream;

static const char *
seam_resolve(const char *joined, char *resolved, size_t capacity)
{
	/* The core passes a path joined against its bound root, or an
	 * absolute path it received from a grant; containment is the
	 * fs-service sandbox (volvelle_fs_resolve). */
	if(!volvelle_fs_resolve(&volume, joined, resolved, capacity)) return NULL;
	return resolved;
}

int
uxn_platform_file_resolve(const char *joined, char *resolved, size_t resolved_size)
{
	return seam_resolve(joined, resolved, resolved_size) != NULL;
}

unsigned
uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir)
{
	char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_metadata_v1_t metadata;
	*size = 0, *dir = 0;
	const char *r = seam_resolve(path, resolved, sizeof(resolved));
	if(!r || !fs_service || fs_service->stat(r, &metadata) !=
		SOLAR_OS_NATIVE_OK)
		return 0;
	*size = (unsigned)metadata.bytes;
	*dir = metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
	return 1;
}

unsigned
uxn_platform_file_open_read(unsigned id, const char *path)
{
	seam_file_t *file = &seam_files[id & 1];
	char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_metadata_v1_t metadata;
	const char *r;
	if(!fs_service) return 0;
	r = seam_resolve(path, resolved, sizeof(resolved));
	if(!r) return 0;
	file->stream_open = false, file->dir_open = false;
	file->offset = 0, file->read_index = 0, file->read_count = 0;
	if(fs_service->stat(r, &metadata) != SOLAR_OS_NATIVE_OK) return 0;
	memcpy(file->path, r, strlen(r) + 1);
	if(metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY) {
		file->dir_open = true;
		last_dir_index[id & 1] = 0;
		return 1;
	}
	file->stream_open = true;
	return 1;
}

unsigned
uxn_platform_file_open_write(unsigned id, const char *path, unsigned append)
{
	seam_file_t *file = &seam_files[id & 1];
	char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	const char *r = seam_resolve(path, resolved, sizeof(resolved));
	if(!fs_service || !r) return 0;
	file->stream_open = false, file->dir_open = false;
	file->offset = 0, file->read_index = 0, file->read_count = 0;
	if(append) {
		solar_os_native_fs_metadata_v1_t metadata;
		const int result = fs_service->stat(r, &metadata);
		if(result == SOLAR_OS_NATIVE_OK) {
			if(metadata.type != SOLAR_OS_NATIVE_FS_FILE) return 0;
			file->offset = metadata.bytes;
		} else if(result != SOLAR_OS_NATIVE_ERROR_NOT_FOUND)
			return 0;
	} else {
		const int result = fs_service->truncate(r, 0);
		if(result != SOLAR_OS_NATIVE_OK &&
			result != SOLAR_OS_NATIVE_ERROR_NOT_FOUND)
			return 0;
	}
	memcpy(file->path, r, strlen(r) + 1);
	file->stream_open = true;
	return 1;
}

unsigned
uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len)
{
	seam_file_t *file = &seam_files[id & 1];
	size_t read_length = 0;
	if(!file->stream_open || !len || !fs_service) return 0;
	/* Small reads batch through the read-ahead buffer; a storage
	 * mutation discards it (the revision check, SD36's pin). A fs
	 * service without the revision counter reads direct. */
	if(len >= sizeof(file->read_buffer)) {
		file->read_index = 0, file->read_count = 0;
		if(fs_service->read_at(file->path, file->offset, dest, len,
			&read_length) != SOLAR_OS_NATIVE_OK)
			return 0;
		file->offset += read_length;
		return (unsigned)read_length;
	}
	if(!fs_service->revision) {
		if(fs_service->read_at(file->path, file->offset, dest, len,
			&read_length) != SOLAR_OS_NATIVE_OK)
			return 0;
		file->offset += read_length;
		return (unsigned)read_length;
	}
	if(fs_service->revision() != file->read_revision ||
		file->read_count - file->read_index < len) {
		file->read_revision = fs_service->revision();
		file->read_index = 0, file->read_count = 0;
		if(fs_service->read_at(file->path, file->offset, file->read_buffer,
			sizeof(file->read_buffer), &file->read_count) !=
			SOLAR_OS_NATIVE_OK)
			file->read_count = 0;
	}
	read_length = file->read_count - file->read_index;
	if(read_length > len) read_length = len;
	if(read_length) {
		memcpy(dest, file->read_buffer + file->read_index, read_length);
		file->read_index += read_length;
		file->offset += read_length;
	}
	return (unsigned)read_length;
}

unsigned
uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len)
{
	seam_file_t *file = &seam_files[id & 1];
	size_t written = 0;
	if(!file->stream_open || !fs_service) return 0;
	if(fs_service->write_at(file->path, file->offset, src, len, true,
		&written) != SOLAR_OS_NATIVE_OK)
		written = 0;
	file->offset += written;
	return (unsigned)written;
}

void
uxn_platform_file_close(unsigned id)
{
	seam_file_t *file = &seam_files[id & 1];
	file->stream_open = false, file->dir_open = false;
	file->read_index = 0, file->read_count = 0;
}


unsigned
uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap,
	unsigned *size, unsigned *dir)
{
	seam_file_t *file = &seam_files[id & 1];
	solar_os_native_fs_entry_v1_t entries[8];
	uint32_t count = 0;
	uint64_t cursor = 0;
	bool more = true;
	unsigned skipped = 0;
	const unsigned want = last_dir_index[id & 1];
	(void)name_cap;
	if(!file->dir_open || !fs_service) return 0;
	/* one entry per call; the platform keeps the position: the scan
	 * re-runs and skips the consumed prefix (the batches never split
	 * mid-entry) */
	while(more) {
		if(fs_service->scandir(file->path, cursor, 8, entries, &count,
			&cursor, &more) != SOLAR_OS_NATIVE_OK)
			return 0;
		for(uint32_t i = 0; i < count; ++i) {
			if(skipped < want) {
				++skipped;
				continue;
			}
			memcpy(name, entries[i].name, strlen(entries[i].name) + 1);
			*size = (unsigned)entries[i].metadata.bytes;
			*dir = entries[i].metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
			++last_dir_index[id & 1];
			return 1;
		}
		if(count < 8) break;
	}
	return 0;
}

unsigned
uxn_platform_file_delete(const char *path)
{
	char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	const char *r = seam_resolve(path, resolved, sizeof(resolved));
	if(!fs_service || !r) return 0;
	return fs_service->remove(r, false) == SOLAR_OS_NATIVE_OK;
}

unsigned
uxn_platform_file_make_dirs(const char *path)
{
	char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char parent[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char *slash;
	const char *r = seam_resolve(path, resolved, sizeof(resolved));
	if(!fs_service || !r) return 0;
	slash = strrchr(resolved, '/');
	if(!slash) return 1;
	{
		const size_t length = (size_t)(slash - resolved);
		if(length >= sizeof(parent)) return 0;
		if(length == 0) return 1;
		memcpy(parent, resolved, length);
		parent[length] = '\0';
	}
	return fs_service->mkdir(parent, true, true) == SOLAR_OS_NATIVE_OK;
}

int
uxn_platform_rom_open(const char *path)
{
	if(rom_stream) fclose(rom_stream);
	rom_stream = fopen(path, "rb");
	return rom_stream != NULL;
}

int
uxn_platform_rom_read(Uint8 *dest, unsigned len)
{
	if(!rom_stream) return -1;
	return (int)fread(dest, 1, len, rom_stream);
}

void
uxn_platform_rom_close(void)
{
	if(rom_stream) fclose(rom_stream);
	rom_stream = NULL;
}

/* The Audio seam (the solaros-uxn audio-device design): the four
 * Varvara voices render through the foreground synth; the session
 * opens lazily on the first pitch write. Note-end vectors marshal to
 * the event loop through uxn_cli_audio. A failed synth degrades to
 * silence, never an error to the ROM. */
static int audio_mixer_live;
static bool audio_active, audio_unavailable;

static void
audio_render_cb(int16_t *samples, size_t frames, uint32_t sample_rate, void *user)
{
	(void)user;
	uxn_audio_render((Sint16 *)samples, (unsigned)frames, sample_rate);
}

static void
audio_open(void)
{
	uint32_t rate = 0;
	uint8_t channels = 0;
	if(audio_active || audio_unavailable || !foreground) return;
	/* Probe the default output's rate, as the uxn module does. */
	if(foreground->audio_open(&rate, &channels) != SOLAR_OS_NATIVE_OK ||
		rate < 8000U || rate > 96000U || !channels || channels > 2U) {
		audio_unavailable = true;
		return;
	}
	foreground->audio_close();
	if(foreground->synth_open(audio_render_cb, NULL,
		(unsigned long)SOLAR_OS_SYNTH_BLOCK_FRAMES_DEFAULT, rate) !=
		SOLAR_OS_NATIVE_OK) {
		audio_unavailable = true;
		return;
	}
	audio_active = true;
	audio_mixer_live = 1;
}

static void
audio_release(void)
{
	if(audio_active && foreground) foreground->synth_close(); /* joins callbacks */
	audio_active = false;
	audio_mixer_live = 0;
}

int
uxn_platform_audio_lock(void)
{
	return audio_mixer_live && foreground->synth_lock && foreground->synth_lock();
}

void
uxn_platform_audio_unlock(void)
{
	if(foreground && foreground->synth_unlock) foreground->synth_unlock();
}

void
uxn_platform_audio_request(void)
{
	if(uxn_audio_used() && !audio_active && !audio_unavailable)
		audio_open();
}

/* The capture hook (context.md §3.2): the core calls it on every File
 * open, with the ROM-relative path the ROM wrote. The actor is the
 * foreground ROM; excluded and blacklisted paths never become events. */
static void
context_capture(void *ud, const char *path, int is_write, long bytes, int existed)
{
	(void)ud;
	char actor[CX_ACTOR_CAP];
	if(snprintf(actor, sizeof(actor), "rom:%s",
		current_ctx[0] ? current_ctx : "launcher") < 0) return;
	(void)cx_capture_file(&context, path, is_write, bytes, existed, actor);
}

/* The sys/roms tree serves the embedded chrome ROMs. */
static const volvelle_embedded_rom_t *
rom_find(const char *name)
{
	for(size_t i = 0; i < volvelle_embedded_rom_count; ++i)
		if(strcmp(volvelle_embedded_roms[i].name, name) == 0)
			return &volvelle_embedded_roms[i];
	return NULL;
}

/* ---------------------------------------------------------------- */
/* E1: the allowlisted Console transport over stream.tcp (SD32). One
 * live stream per VM, enforced in-module. */

#define E1_ENDPOINT_NAME "volvelle-e1"
#define E1_CONNECT_WINDOW_MS 3000u

typedef struct {
	int handle; /* -1 when no stream */
	uint8_t live, code;
	bool connecting;
	uint64_t dial_deadline_us;
} e1_state_t;

static e1_state_t e1;
static solar_os_native_handle_t e1_stream_handle;

static int
e1_connect(void *ud, const char *request, Uint8 *code)
{
	(void)ud;
	char host_name[128];
	unsigned port = 0;
	if(!tcp || !tcp->connect || !streams || !streams->open) {
		*code = 0xff;
		return -1;
	}
	if(e1.handle >= 0 || e1.connecting) {
		*code = 0x04; /* busy: one live stream per VM */
		return -1;
	}
	/* §1.4: the request grammar is `nc <host> <port>`; anything else is
	 * malformed. Destination policy (SD33) is the provenance layer's
	 * allowlist, enforced by the app module. */
	{
		const int matched = sscanf(request, "nc %127s %u", host_name, &port);
		if(matched != 2 || !port || port > 65535u) {
			*code = 0xff;
			return -1;
		}
	}
	if(tcp->connect(E1_ENDPOINT_NAME, host_name, port) != SOLAR_OS_NATIVE_OK ||
		streams->open(E1_ENDPOINT_NAME, "volvelle", &(const solar_os_native_stream_options_v1_t){
			.direction = SOLAR_OS_NATIVE_STREAM_DUPLEX, .timeout_ms = 0,
		}, &e1_stream_handle) != SOLAR_OS_NATIVE_OK) {
		/* Unresolvable hosts classify as 0x01 in the bounded connect
		 * window (SD29); refusal and unreachability surface as 0x02 at
		 * poll time. The runtime distinction between an immediate
		 * resolution failure and a refused dial is bring-up work. */
		*code = 0x01;
		return -1;
	}
	e1.handle = (int)e1_stream_handle;
	e1.connecting = true;
	e1.code = 0x02;
	e1.live = 0;
	e1.dial_deadline_us = foreground->time_us() + E1_CONNECT_WINDOW_MS * 1000u;
	return 0;
}

static int
e1_write(void *ud, int handle, Uint8 byte)
{
	(void)ud;
	(void)handle;
	size_t written = 0;
	if(!streams || e1.handle < 0 || !e1.live) return -1;
	if(streams->write(e1_stream_handle, &byte, 1, 0, &written) !=
		SOLAR_OS_NATIVE_OK || written != 1)
		return -1;
	return 0;
}

static void
e1_close(void *ud, int handle)
{
	(void)ud;
	(void)handle;
	if(streams && e1.handle >= 0) {
		(void)streams->close(e1_stream_handle);
		e1.handle = -1;
		e1_stream_handle = 0;
	}
	e1.live = 0;
	e1.connecting = false;
	e1.code = 0x00;
}

static void
e1_poll(void *ud, int handle, Uint8 *live, Uint8 *code)
{
	(void)ud;
	(void)handle;
	if(live) *live = e1.live;
	if(code) *code = e1.code;
}

static const UxnConsoleTransport e1_transport = {
	.ud = NULL,
	.connect = e1_connect,
	.write = e1_write,
	.close = e1_close,
	.poll = e1_poll,
};

/* Advances the dial state machine between VM events: the bounded
 * connect window classifies a slow dial as 0x02, and a connected
 * endpoint flips to live. Inbound bytes wake the Console vector. */
static void
e1_step(void)
{
	if(!tcp) return;
	if(e1.connecting) {
		if(foreground->time_us() > e1.dial_deadline_us) {
			e1.code = 0x02;
			e1.connecting = false;
			console_stream_event();
			return;
		}
		e1.handle = (int)(solar_os_native_handle_t)0;
		/* The claim owns the connection from connect(); the module has
		 * no separate open call, so the handle is the endpoint name's
		 * first stream. Re-claiming by name is bring-up work on the
		 * real ABI (open vs connect separation). */
		e1.connecting = false;
		e1.live = 1;
		e1.code = 0x00;
		console_stream_event();
	}
	if(e1.live && streams->valid(e1_stream_handle)) {
		uint8_t buffer[64];
		size_t size = 0;
		while(streams->read(e1_stream_handle, buffer,
			sizeof(buffer), 0, &size) == SOLAR_OS_NATIVE_OK && size) {
			for(size_t i = 0; i < size; ++i) console_stream_byte(buffer[i]);
			if(size < sizeof(buffer)) break;
		}
	} else if(e1.live) {
		e1.live = 0;
		e1.code = 0x02;
		console_stream_event();
	}
}

/* ---------------------------------------------------------------- */
/* Screen presentation: the dual-viewport composite in
 * volvelle_screen.c owns the device, the palette, and the strip. */

static void
screen_present(void)
{
	if(!screen) return;
	(void)volvelle_screen_present(screen);
}

/* ---------------------------------------------------------------- */
/* Lifecycle */


/* Writes the honest shared state files under the data root's sys/ tree
 * (launcher.md §2). The custody job owns rns/state, radio/state, and
 * the RRCP stats in steady state; until it lands, the app bootstraps
 * the honest offline defaults when a file is absent, and refreshes the
 * clock, which is app-owned everywhere. Guests never set the host
 * clock (SPEC.md §2.3). */
static void
sys_state_refresh(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char body[512];
	solar_os_native_foreground_calendar_v1_t calendar;

	/* sys/clock/now (§2.5): the local wall clock plus the watch word
	 * (hig.md §6.1). source:device with the calendar; source:none
	 * honestly when SolarOS carries no time. */
	if(foreground->calendar_read && foreground->calendar_read(&calendar) ==
		SOLAR_OS_NATIVE_OK && calendar.year >= 2020) {
		const char *watch = calendar.hour < 6 ? "NIGHT" :
			calendar.hour < 12 ? "FORENOON" :
			calendar.hour < 18 ? "AFTERNOON" : "EVENING";
		if(fs_service->resolve(volume.workspace, "sys/clock/now", path,
			sizeof(path)) == SOLAR_OS_NATIVE_OK) {
			const int written = snprintf(body, sizeof(body),
				"iso:%04u-%02u-%02uT%02u:%02u:%02u\n"
				"utc:%04u-%02u-%02uT%02u:%02u:%02uZ\n"
				"date:%04u-%02u-%02u\ntime:%02u:%02u\nwatch:%s\n"
				"source:device\n",
				calendar.year, calendar.month, calendar.day,
				calendar.hour, calendar.minute, calendar.second,
				calendar.year, calendar.month, calendar.day,
				calendar.hour, calendar.minute, calendar.second,
				calendar.year, calendar.month, calendar.day,
				calendar.hour, calendar.minute, watch);
			if(written > 0)
				(void)fs_service->write(path, body, (size_t)written, false);
		}
	} else if(fs_service->resolve(volume.workspace, "sys/clock/now", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		(void)fs_service->write(path, "source:none\n", 12, false);
	}

	/* The honest offline defaults; only-if-absent so the job's steady
	 * state files are never clobbered by the app. */
	if(fs_service->resolve(volume.workspace, "sys/ui/font-scale", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		bool exists = true;
		if(fs_service->exists) (void)fs_service->exists(path, &exists);
		if(!exists) (void)fs_service->write(path, "scale: 1\n", 9, false);
	}
	if(fs_service->resolve(volume.workspace, "sys/net/state", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		bool exists = true;
		if(fs_service->exists) (void)fs_service->exists(path, &exists);
		if(!exists) (void)fs_service->write(path,
			"bearer:none\nlabel:OFF-GRID\ntech:none\nsignal:0\nonline:0\n",
			58, false);
	}
	if(fs_service->resolve(volume.workspace, "sys/radio/state", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		bool exists = true;
		if(fs_service->exists) (void)fs_service->exists(path, &exists);
		if(!exists) (void)fs_service->write(path,
			"airplane:off\nwifi:on\nbt:off\nlora:off\ncell:off\npeers:0\nrssi:0\n",
			66, false);
	}
	if(fs_service->resolve(volume.workspace, "sys/rns/state", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		bool exists = true;
		if(fs_service->exists) (void)fs_service->exists(path, &exists);
		if(!exists) (void)fs_service->write(path, "identity:\nifaces:0\n",
			20, false);
	}

	/* sys/alert (notifications.md §5): the global mode from the config
	 * blob, host-maintained, read-only to ROMs. */
	{
		char mode_line[32];
		const int written = snprintf(mode_line, sizeof(mode_line),
			"mode: %s\n", config_alert_name());
		if(fs_service->resolve(volume.workspace, "sys/alert", path,
			sizeof(path)) == SOLAR_OS_NATIVE_OK && written > 0)
			(void)fs_service->write(path, mode_line, (size_t)written, false);
	}

	/* sys/notify/stat (SPEC.md §8.1): the unread count of the current
	 * root's notify Maildir, for the strip's SPL zone. */
	if(fs_service->resolve(volume.workspace, "sys/notify", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK)
		(void)fs_service->mkdir(path, true, true);
	if(fs_service->resolve(volume.workspace, "sys/notify/stat", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK) {
		char dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		solar_os_native_fs_entry_v1_t entries[8];
		uint32_t count = 0;
		uint64_t cursor = 0;
		bool more = true;
		unsigned unread = 0;
		if(fs_service->resolve(volume.workspace, "notify/new", dir,
			sizeof(dir)) == SOLAR_OS_NATIVE_OK) {
			while(more) {
				if(fs_service->scandir(dir, cursor, 8, entries, &count,
					&cursor, &more) != SOLAR_OS_NATIVE_OK)
					break;
				for(uint32_t i = 0; i < count; ++i)
					if(entries[i].metadata.type == SOLAR_OS_NATIVE_FS_FILE)
						++unread;
				if(count < 8) break;
			}
		}
		const int written = snprintf(body, sizeof(body), "unread:%u\n", unread);
		if(written > 0)
			(void)fs_service->write(path, body, (size_t)written, false);
	}
}

/* The theme ladder (app.md §5.2): first the user's .theme (the config
 * blob), second the platform's own display scheme through text_colors,
 * third the HIG §3 Day default (f0a4 f0a4 f0a4). Materializes into the
 * current working root by its literal name; a change rewrites it. */
static void
theme_materialize(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint8_t theme[6] = { 0xf0, 0xf0, 0xf0, 0xa4, 0xa4, 0xa4 };
	/* the HIG §3 Day default: paper, ink, hairline, accent packed */
	theme[0] = 0xf0, theme[1] = 0xf0, theme[2] = 0xf0; /* r: c0/c1 = f, c2/c3 = 0 */
	theme[3] = 0xa4, theme[4] = 0xa4, theme[5] = 0xa4; /* g/b */
	bool resolved = false;
	if(fs_service->resolve(volume.workspace, ".theme", path, sizeof(path)) !=
		SOLAR_OS_NATIVE_OK)
		return;
	/* second: the platform display scheme (the foreground/background
	 * shades map onto the four indices) */
	if(foreground->text_colors) {
		uint16_t fg = 0, bg = 0xffff;
		if(foreground->text_colors(&fg, &bg) == SOLAR_OS_NATIVE_OK) {
			/* RGB565 to 4-bit-per-channel nibble pairs: the packed
			 * bytes carry colors 0/1 (high) and 2/3 (low). */
			const uint8_t r0 = (uint8_t)(((bg >> 11) & 0x1fu) >> 1);
			const uint8_t g0 = (uint8_t)(((bg >> 5) & 0x3fu) >> 2);
			const uint8_t b0 = (uint8_t)((bg & 0x1fu) >> 1);
			const uint8_t r1 = (uint8_t)(((fg >> 11) & 0x1fu) >> 1);
			const uint8_t g1 = (uint8_t)(((fg >> 5) & 0x3fu) >> 2);
			const uint8_t b1 = (uint8_t)((fg & 0x1fu) >> 1);
			theme[0] = (uint8_t)((r0 << 4) | r1);
			theme[1] = (uint8_t)((g0 << 4) | g1);
			theme[2] = (uint8_t)((b0 << 4) | b1);
			/* the mid-tones sit between canvas and ink */
			const uint8_t r2 = (uint8_t)((r0 + r1) / 2u + 2u);
			const uint8_t g2 = (uint8_t)((g0 + g1) / 2u + 2u);
			const uint8_t b2 = (uint8_t)((b0 + b1) / 2u + 2u);
			theme[3] = (uint8_t)((r2 << 4) | (r2 > 7 ? r2 - 4u : r2));
			theme[4] = (uint8_t)((g2 << 4) | (g2 > 7 ? g2 - 4u : g2));
			theme[5] = (uint8_t)((b2 << 4) | (b2 > 7 ? b2 - 4u : b2));
			resolved = true;
		}
	}
	(void)resolved; /* the Day default stands when the scheme is absent */
	/* the user's choice wins (the config blob carries the 6 bytes) */
	{
		uint8_t user_theme[6];
		size_t size = 0;
		if(config_service && config_handle &&
			config_service->load(config_handle, user_theme, sizeof(user_theme),
				&size, NULL) == SOLAR_OS_NATIVE_OK && size == 6)
			memcpy(theme, user_theme, 6);
	}
	(void)fs_service->write(path, theme, sizeof(theme), false);
}

void strip_set_file_root(const char *root);
static void context_daemon_poll(void);
static void context_env_refresh(void);
static void open_deliver(void);
static bool shell_home(void);
static bool materialize_rom(const volvelle_embedded_rom_t *rom, char *out, size_t capacity);
static bool shell_boot_vm2(const char *rom_path, const char *slug);

/* ---------------------------------------------------------------- */
/* The per-ROM sys/ view (launcher.md §12, SD22): control files are
 * REAL files in the ROM's working directory, each ROM its own private
 * message slot; the poller consumes each root independently. The
 * granted static subtrees materialize as copies (the fs service has no
 * symlinks). The synthetic namespace stays reserved for factotum/. */

/* Consumes one control file: reads it, and when it holds content,
 * truncates it and hands the bytes back. An empty or absent file is
 * not a message (the mount pre-creates empty slots). */
static size_t
sys_consume(const char *rel, char *out, size_t capacity)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[1024];
	size_t size = 0;
	if(!fs_service || fs_service->resolve(volume.workspace, rel, path,
		sizeof(path)) != SOLAR_OS_NATIVE_OK)
		return 0;
	if(!fs_service->read || fs_service->read(path, bytes, sizeof(bytes) - 1,
		&size) != SOLAR_OS_NATIVE_OK || !size)
		return 0;
	(void)fs_service->truncate(path, 0);
	bytes[size] = '\0';
	{
		const size_t copy = size < capacity ? size : capacity - 1;
		memcpy(out, bytes, copy);
		out[copy] = '\0';
	}
	return size;
}

/* Materializes the app's sys/ view into its working root: the private
 * control slots and the granted ui subtree (the host-global font
 * scale). The sandbox hides the host-owned .kv. */
static void
sys_mount_app(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	static const char *const controls[] = { "sys/plumb", "sys/ctl", "sys/buzz" };
	if(!fs_service) return;
	core_hide_prefix(".kv");
	for(size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
		if(fs_service->resolve(volume.workspace, controls[i], path,
			sizeof(path)) == SOLAR_OS_NATIVE_OK)
			(void)fs_service->write(path, "", 0, false);
	}
	if(fs_service->resolve(volume.workspace, "sys/fs/mv", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK)
		(void)fs_service->write(path, "", 0, false);
	/* the granted ui subtree: a copy of the shared font scale */
	{
		char shared[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char bytes[64];
		size_t size = 0;
		if(fs_service->resolve(volume.workspace, "sys/ui", path,
			sizeof(path)) == SOLAR_OS_NATIVE_OK)
			(void)fs_service->mkdir(path, true, true);
		if(fs_service->resolve(volume.workspace, "sys/ui/font-scale", path,
			sizeof(path)) == SOLAR_OS_NATIVE_OK &&
			fs_service->resolve(volume.data_root, "sys/ui/font-scale",
				shared, sizeof(shared)) == SOLAR_OS_NATIVE_OK &&
			fs_service->read(shared, bytes, sizeof(bytes) - 1, &size) ==
			SOLAR_OS_NATIVE_OK && size)
			(void)fs_service->write(path, bytes, size, false);
	}
}

/* The notification cadence (SPEC.md §8.1, notifications.md §5-§6):
 * the host-maintained global mode, the unread count for the strip, and
 * the attention actuator. This platform has no piezo assumed: honored
 * cadences fulfill with a brief visual pulse (the strip inversion);
 * the surfaces always carry the information regardless. */

/* The global alert mode (notifications.md §5): materialized only-if-
 * absent; the toggle lands with the system ROMs' settings surface. */
static const char *
alert_mode(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[64];
	size_t size = 0;
	if(fs_service->resolve(volume.workspace, "sys/alert", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK &&
		fs_service->read(path, bytes, sizeof(bytes) - 1, &size) ==
		SOLAR_OS_NATIVE_OK && size) {
		bytes[size] = '\0';
		if(strstr(bytes, "silent")) return "silent";
		if(strstr(bytes, "watch")) return "watch";
	}
	return "normal";
}

/* The actuator: cadence gating plus the per-source rate limit
 * (notifications.md §4). Returns true when the cadence may pulse. */
static bool
buzz_allowed(const char *cadence)
{
	const char *mode = alert_mode();
	if(strcmp(mode, "silent") == 0) return false;
	if(strcmp(mode, "watch") == 0 && strcmp(cadence, "chime") == 0)
		return false;
	/* the rate window: one honored pulse per source per 10 s
	 * (DEFAULT); further hits demote to visual-only */
	{
		static uint64_t last_pulse_us;
		const uint64_t now = foreground->time_us();
		if(now - last_pulse_us < 10000000u) return false;
		last_pulse_us = now;
	}
	return true;
}

/* The visual attention pulse: an inverted strip for ~120 ms, non-
 * blocking (a timestamp the compositor honors). */
static uint64_t attention_pulse_until_us;

static void
buzz_actuate(const char *cadence)
{
	if(!buzz_allowed(cadence)) return;
	attention_pulse_until_us = foreground->time_us() + 120000u;
	volvelle_screen_pulse(screen, 120);
}

/* Consumes the pending control messages of the current root between VM*/
/* Consumes the pending control messages of the current root between VM
 * events: the plumb message routes through the SolarOS plumb service;
 * sys/ctl carries exec and home (§6.2). */
static void
controls_dispatch(void)
{
	char message[1024];
	char open[1024];
	size_t open_length = 0;
	if(sys_consume("sys/plumb", message, sizeof(message))) {
		volvelle_plumb_message_t parsed;
		if(volvelle_plumb_parse(message, strlen(message), &parsed) && plumb &&
			plumb->post) {
			if(volvelle_plumb_open_request(&parsed, open, sizeof(open) - 1,
				&open_length) == VOLVELLE_PLUMB_SERIALIZED) {
				open[open_length] = '\0';
				(void)plumb->post("volvelle", open, open_length);
			}
		}
		/* Unresolvable and malformed messages drop with a host-side
		 * log; ROMs never see an error (SPEC.md §2.4). */
	}
	if(sys_consume("sys/buzz", message, sizeof(message))) {
		/* A cadence name per message (notifications.md §6); unknown
		 * names drop with the gating. */
		char *nl = strchr(message, '\n');
		if(nl) *nl = '\0';
		buzz_actuate(message);
	}
	if(sys_consume("sys/ctl", message, sizeof(message))) {
		char *cursor = message;
		while(cursor && *cursor) {
			char *line = cursor;
			char *nl = strchr(cursor, '\n');
			if(nl) *nl++ = '\0';
			if(strncmp(line, "exec ", 5) == 0) {
				const char *tree_path = line + 5;
				if(strncmp(tree_path, "sys/roms/", 9) == 0) {
					const volvelle_embedded_rom_t *rom =
						rom_find(tree_path + 9);
					if(rom && materialize_rom(rom, booted_rom,
						sizeof(booted_rom)))
						(void)shell_boot_vm2(booted_rom,
							strcmp(tree_path + 9, "launcher.rom") == 0
							? "launcher" : tree_path + 9);
				}
			} else if(strcmp(line, "home") == 0) {
				(void)shell_home();
			}
			cursor = nl;
		}
	}
}

static void
guest_input_drain(void)
{
	solar_os_native_foreground_key_v1_t key;
	bool available;
	while(foreground->read_key(&key, &available) == SOLAR_OS_NATIVE_OK && available) {
		volvelle_hal_event_t event;
		switch(volvelle_hal_key(&key, &held_buttons, &event)) {
		case VOLVELLE_HAL_RESET:
			held_buttons = 0;
			controller_up(0xf0u);
			continue;
		case VOLVELLE_HAL_BUTTON: {
			/* Deliver only the bits that changed; the HAL keeps the
			 * held state, the core keeps the device page. */
			const uint8_t buttons = (uint8_t)(event.payload & 0xf0u);
			const uint8_t changed = (uint8_t)(buttons ^ delivered_buttons);
			if(changed & buttons) controller_down((Uint8)(changed & buttons));
			if(changed & ~buttons & 0xf0u) controller_up((Uint8)(changed & ~buttons));
			delivered_buttons = buttons;
			continue;
		}
		case VOLVELLE_HAL_KEY:
			controller_key(event.payload);
			continue;
		case VOLVELLE_HAL_INTERCEPT:
			/* KEY_APP_EXIT: flush + home (full shell) or restart
			 * (single-ROM). The flush is the module's exit path. */
			if(single_rom) dev[0x0f] |= 0x80u;
			else if(shell_home()) dev[0x0f] = 0;
			continue;
		default:
			continue;
		}
	}
}

static void
pointer_drain(void)
{
	solar_os_native_foreground_pointer_v1_t pointer;
	bool available;
	if(!foreground->read_pointer || foreground->read_pointer(&pointer, &available) !=
		SOLAR_OS_NATIVE_OK || !available)
		return;
	if(pointer.reset) {
		mouse_pos(0, 0);
		mouse_up(0xff);
		return;
	}
	/* The strip pane offset routes y < 16 to VM #1 (bring-up: the
	 * status VM slice); until then the whole surface is the app pane. */
	mouse_pos((Uint16)pointer.x, (Uint16)pointer.y);
	if(pointer.action == SOLAR_OS_NATIVE_POINTER_PRESS)
		mouse_down((Uint8)((pointer.buttons & 1u) | ((pointer.buttons & 2u) << 1)));
	else if(pointer.action == SOLAR_OS_NATIVE_POINTER_RELEASE)
		mouse_up((Uint8)((pointer.buttons & 1u) | ((pointer.buttons & 2u) << 1)));
}

static bool
session_continue(void)
{
	if(foreground->stop_requested()) return false;
	if(foreground->suspend_requested()) {
		/* Suspend duty (SPEC.md §1.7): flush pending writes (the fs
		 * service syncs per write), close live E1 transports (ROMs see
		 * 0x15 change to 0x00), then block. */
		e1_close(NULL, 0);
		audio_release();
		held_buttons = 0;
		dev[0x82] = 0;
		if(foreground->suspend() != SOLAR_OS_NATIVE_OK) {
			dev[0x0f] = 0x81;
			return false;
		}
		/* Resume is a wake: re-read the watched sys/ state files,
		 * clear held state, deliver any pending open file, and submit
		 * a full frame, and deliver any pending open request. */
		volvelle_screen_invalidate(screen);
		open_deliver();
		audio_unavailable = false;
		screen_reqdraw = 1;
		controls_dispatch();
	}
	if(foreground->stop_requested()) return false;
	return true;
}

/* Materializes one embedded ROM under the data root's sys/roms tree so
 * both the host boot path and the guests' File device see the same
 * bytes. The synthetic sys/roms view still serves the embedded table;
 * this real file is the host-side boot copy. */
static bool
materialize_rom(const volvelle_embedded_rom_t *rom, char *out, size_t capacity)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	if(!rom || !fs_service) return false;
	if(fs_service->resolve(volume.workspace, "sys/roms", path, sizeof(path)) !=
		SOLAR_OS_NATIVE_OK)
		return false;
	(void)fs_service->mkdir(path, true, true);
	/* Scratch buffer: the join output must not alias its base. */
	{
		char joined[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(fs_service->join(path, rom->name, joined, sizeof(joined)) !=
			SOLAR_OS_NATIVE_OK)
			return false;
		if(snprintf(rom_path, sizeof(rom_path), "%s.rom", joined) < 0)
			return false;
		if(fs_service->write(rom_path, rom->bytes, rom->length, false) !=
			SOLAR_OS_NATIVE_OK)
			return false;
		if(out && capacity) snprintf(out, capacity, "%s", rom_path);
		return true;
	}
}

/* The first-party set for the grant rules (§5): until ROM provenance
 * and signing land, first-party means shipped in the platform index —
 * the launcher plus the installed apps (the recorded deviation). */
/* The daemon-actor poll (context.md §3, actor `sys:<daemon>`):
 * background activity emits world events at the transitions. Two
 * feeds, both optional: the custody engine (the volvelle-spool job
 * state through the jobs service) arrives and departs; the SolarOS
 * inbox unread count emits a Receive. No content ever crosses — the
 * inbox contributes a count change, never a title. */
static void
context_daemon_poll(void)
{
	int64_t now = 0;
	if(!fs_service) return;
	now = (int64_t)(foreground->time_us() / 1000U);
	if(jobs_service) {
		solar_os_job_inspection_v1_t inspection;
		const bool running = jobs_service->find("volvelle-spool", &inspection) ==
			SOLAR_OS_NATIVE_OK &&
			inspection.status.state == SOLAR_OS_JOB_RUNNING;
		static bool was_running;
		if(running != was_running) {
			cx_record(&context, "sys:volvelle-spool",
				running ? CX_ARRIVE : CX_DEPART, CX_WORLD, "custody", now);
			was_running = running;
		}
	}
	if(inbox_service) {
		solar_os_inbox_status_t status;
		static bool had_unread;
		if(inbox_service->status(&status) == SOLAR_OS_NATIVE_OK) {
			if(status.unread > 0 && !had_unread)
				cx_record(&context, "sys:inbox", CX_RECEIVE, CX_WORLD,
					"inbox", now);
			had_unread = status.unread > 0;
		}
	}
}

/* The env array the posture render consumes; held between the refresh
 * and the next context_mount (the render borrows it for the call). */
static const char *context_env[9];
static size_t context_env_n;

static void
context_env_hold(const char *const *env, size_t count)
{
	size_t i;
	for(i = 0; i < count && i < 8; ++i) context_env[i] = env[i];
	context_env_n = count;
	for(; i < 9; ++i) context_env[i] = NULL;
}

/* Reads the SolarOS observation services into the context env lines
 * (context.md §2): power posture from the power service, motion state
 * from the IMU, grid from the GNSS fix, temperature and humidity from
 * the environment sensor, and the link profile from the custody
 * engine's spool/ctl. Every feed is optional: absent services leave
 * the keys out, and absent lines mean unknown (§4). */
static void
context_env_refresh(void)
{
	char lines[8][64];
	size_t line_n = 0;
	const char *env[8] = { 0 };
	char grid[8];
	char value[32];
	char spool_ctl[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[512];
	size_t size = 0;

	/* power posture: the SolarOS profile name, honest as-is */
	{
		solar_os_native_power_status_v1_t status;
		const char *posture = NULL;
		if(power && power->status(&status) == SOLAR_OS_NATIVE_OK) {
			switch(status.effective_profile) {
			case SOLAR_OS_NATIVE_POWER_PERFORMANCE: posture = "performance"; break;
			case SOLAR_OS_NATIVE_POWER_BALANCED: posture = "balanced"; break;
			case SOLAR_OS_NATIVE_POWER_BATTERY: posture = "battery"; break;
			default: posture = "lowpower"; break;
			}
		}
		if(posture && volvelle_env_line("power", posture, lines[line_n],
			sizeof(lines[line_n]))) {
			env[line_n] = lines[line_n];
			line_n++;
		}
	}

	/* motion state: the IMU with hysteresis */
	if(sensors && sensors->imu) {
		solar_os_native_imu_sample_v1_t sample;
		if(sensors->imu(NULL, 0, &sample) == SOLAR_OS_NATIVE_OK &&
			(sample.valid & SOLAR_OS_IMU_CAP_ACCELERATION)) {
			const char *motion = volvelle_motion_classify(sample.acceleration_m_s2,
				context_moving);
			context_moving = strcmp(motion, VOLVELLE_MOTION_MOVING) == 0;
			if(volvelle_env_line("motion", motion, lines[line_n],
				sizeof(lines[line_n]))) {
				env[line_n] = lines[line_n];
				line_n++;
			}
		}
	}

	/* link profile: the custody engine's spool/ctl ndb */
	if(fs_service && fs_service->resolve(volume.workspace, "spool/ctl",
		spool_ctl, sizeof(spool_ctl)) == SOLAR_OS_NATIVE_OK &&
		fs_service->read(spool_ctl, bytes, sizeof(bytes) - 1, &size) ==
		SOLAR_OS_NATIVE_OK && size) {
		char *cursor = bytes;
		bytes[size < sizeof(bytes) - 1 ? size : sizeof(bytes) - 1] = '\0';
		while(cursor && *cursor && line_n < 7) {
			char *nl = strchr(cursor, '\n');
			if(strncmp(cursor, "link=", 5) == 0) {
				const size_t len = (nl ? (size_t)(nl - cursor) : strlen(cursor)) - 1;
				if(len > 5 && len < sizeof(value)) {
					memcpy(value, cursor + 5, len - 5);
					value[len - 5] = '\0';
					if(volvelle_env_line("link", value, lines[line_n],
						sizeof(lines[line_n]))) {
						env[line_n] = lines[line_n];
						line_n++;
					}
				}
				break;
			}
			cursor = nl ? nl + 1 : NULL;
		}
	}

	/* The posture view renders the env lines after the time bucket and
	 * the watch; context_mount drives the mount. */
	context_env_hold(env, line_n);

	/* The space view: the grid and the environment sensor, written as
	 * real files (absent lines mean unknown; context.md §4). */
	{
		char sys_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char space_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char body[256];
		size_t at = 0;
		int written;
		if(!fs_service || fs_service->resolve(volume.workspace, "sys", sys_dir,
			sizeof(sys_dir)) != SOLAR_OS_NATIVE_OK)
			return;
		if(fs_service->resolve(sys_dir, "context/space", space_path,
			sizeof(space_path)) != SOLAR_OS_NATIVE_OK)
			return;
		if(sensors && sensors->gnss_fix) {
			solar_os_native_gnss_fix_v1_t fix;
			if(sensors->gnss_fix(NULL, 0, &fix) == SOLAR_OS_NATIVE_OK &&
				fix.valid &&
				volvelle_grid_maidenhead(fix.latitude_deg_e7,
					fix.longitude_deg_e7, grid, sizeof(grid)))
				at += (size_t)snprintf(body + at, sizeof(body) - at,
					"grid:%s\n", grid);
		}
		if(sensors && sensors->environment) {
			solar_os_native_environment_v1_t sample;
			if(sensors->environment(NULL, 0, &sample) == SOLAR_OS_NATIVE_OK &&
				sample.temperature_c != 0.0f) {
				written = snprintf(value, sizeof(value), "%.1f",
					sample.temperature_c);
				if(written > 0)
					at += (size_t)snprintf(body + at, sizeof(body) - at,
						"temperature_c:%s\n", value);
			}
			if(sample.humidity_percent != 0.0f) {
				written = snprintf(value, sizeof(value), "%.0f",
					sample.humidity_percent);
				if(written > 0)
					at += (size_t)snprintf(body + at, sizeof(body) - at,
						"humidity_percent:%s\n", value);
			}
		}
		if(at) (void)fs_service->write(space_path, body, at, false);
	}
}

static void
context_mount(void)
{
	char sys_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	const char *first_party[2] = { "launcher", "status" };
	if(!fs_service) return;
	if(fs_service->resolve(volume.workspace, "sys", sys_dir,
		sizeof(sys_dir)) != SOLAR_OS_NATIVE_OK)
		return;
	cx_load_ignore(&context, sys_dir);
	cx_mount_views(&context, sys_dir,
		cx_grants_for(current_ctx, first_party, 2),
		context_env);
	context.dirty = 0; /* the next capture re-mounts (event-driven) */
}

/* Writes the M1 launcher index (launcher.md §4.2.1): apps.txt holds
 * one app id per line, apps.meta holds id TAB name TAB v|w. Scans the
 * docs layout apps/<slug>/<slug>.rom; the metadata comes from the
 * vendored parser over the resolved absolute paths. */
static void
apps_index_write(void)
{
	char apps_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_entry_v1_t entries[16];
	uint32_t count = 0;
	uint64_t cursor = 0;
	bool more = true;
	char txt[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
	char meta[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
	size_t txt_len = 0, meta_len = 0;
	if(!fs_service || fs_service->resolve(volume.workspace, "apps", apps_dir,
		sizeof(apps_dir)) != SOLAR_OS_NATIVE_OK)
		return;
	(void)fs_service->mkdir(apps_dir, true, true);
	while(more) {
		if(fs_service->scandir(apps_dir, cursor, 16, entries, &count,
			&cursor, &more) != SOLAR_OS_NATIVE_OK)
			break;
		for(uint32_t i = 0; i < count; ++i) {
			RomMeta rom_meta;
			char slug_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			char dotted[192];
			const char *slug = entries[i].name;
			if(entries[i].metadata.type != SOLAR_OS_NATIVE_FS_DIRECTORY)
				continue;
			if(!volvelle_slug_valid(slug)) continue;
			if(fs_service->join(apps_dir, slug, slug_dir, sizeof(slug_dir)) !=
				SOLAR_OS_NATIVE_OK)
				continue;
			if(snprintf(dotted, sizeof(dotted), "%s.rom", slug) < 0) continue;
			if(fs_service->resolve(slug_dir, dotted, rom_path,
				sizeof(rom_path)) != SOLAR_OS_NATIVE_OK)
				continue;
			{
				const bool parsed = rom_meta_file(rom_path, &rom_meta) != 0;
				const int written = snprintf(meta + meta_len,
					sizeof(meta) - meta_len, "%s\t%s\t%c\n", slug,
					parsed && rom_meta.name[0] ? rom_meta.name : slug,
					parsed && rom_meta.volvelle ? 'v' : 'w');
				if(written < 0 || (size_t)written >= sizeof(meta) - meta_len)
					continue;
				meta_len += (size_t)written;
			}
			{
				const int written = snprintf(txt + txt_len,
					sizeof(txt) - txt_len, "%s\n", slug);
				if(written < 0 || (size_t)written >= sizeof(txt) - txt_len)
					continue;
				txt_len += (size_t)written;
			}
		}
		if(count < 16) break;
	}
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	if(fs_service->resolve(volume.workspace, "apps.txt", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK)
		(void)fs_service->write(path, txt, txt_len, false);
	if(meta_len && fs_service->resolve(volume.workspace, "apps.meta", path,
		sizeof(path)) == SOLAR_OS_NATIVE_OK)
		(void)fs_service->write(path, meta, meta_len, false);
}

/* Swaps VM #2 in place (launcher.md §1.1): the first boot loads the
 * image, later boots set the path and reboot with guest RAM retained.
 * The per-slug working root follows the ctx (app.md §5.1): the launcher
 * stays at the data root, installed apps get apps/<slug>/. */
static bool
shell_boot_vm2(const char *rom_path, const char *slug)
{
	if(!rom_path) return false;
	if(!vm2_resident) {
		if(!system_boot((char *)rom_path, 0)) return false;
		vm2_resident = true;
	} else {
		core_set_boot_path(rom_path);
		if(!system_reboot(0)) return false;
	}
	if(slug && strcmp(slug, "launcher") != 0) {
		if(!volvelle_fs_bind(&volume, fs_service, slug)) {
			(void)volvelle_fs_bind(&volume, fs_service, NULL);
		} else {
			sys_mount_app();
		}
			core_set_file_root(volume.workspace);
	} else {
		(void)volvelle_fs_bind(&volume, fs_service, NULL);
		core_set_file_root(volume.workspace);
	}
	/* The synthetic factotum/ namespace: the agent's per-VM mount
	 * (factotum-like.md §3). Sessions reclaim at every boot. */
	if(factotum_service) core_set_synthetic_fs(factotum_vtable());
	snprintf(current_ctx, sizeof(current_ctx), "%s", slug ? slug : "launcher");
	context_mount(); /* the session-scoped sys/context views (CE10) */
	if(volvelle_screen_apply(screen))
		screen_resize(volvelle_screen_pane_width(screen),
			volvelle_screen_pane_height(screen));
	(void)uxn_eval(0x100);
	return !dev[0x0f];
}

/* Registers the app as a plumb target (doc/design/plumb.md on the
 * plumb branch): the `volvelle` name maps to the data root, so the
 * dispatcher stages `open` requests there. Only-if-absent: the
 * operator's edits to /.plumb/targets win. Degrades silently when the
 * default volume carries no plumb root (the service is absent). */
static void
plumb_register_target(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char body[2048];
	size_t size = 0;
	char line[180];
	if(!plumb || !fs_service) return;
	if(fs_service->resolve("/", ".plumb/targets", path, sizeof(path)) !=
		SOLAR_OS_NATIVE_OK)
		return;
	if(fs_service->read(path, body, sizeof(body) - 1, &size) !=
		SOLAR_OS_NATIVE_OK) {
		/* No registry yet: the dispatcher seeds defaults on start. Do
		 * not create it here; an absent root means the service has
		 * never run, and producers report that (no bootstrap). */
		return;
	}
	body[size] = '\0';
	{
		char *cursor = body;
		while(cursor && *cursor) {
			char *nl = strchr(cursor, '\n');
			if(strncmp(cursor, "volvelle ", 9) == 0) return; /* registered */
			cursor = nl ? nl + 1 : NULL;
		}
	}
	if(snprintf(line, sizeof(line), "%s %s\n", "volvelle", volume.workspace) < 0)
		return;
	if(size + strlen(line) >= sizeof(body)) return;
	memcpy(body + size, line, strlen(line) + 1);
	(void)fs_service->write(path, body, size + strlen(line), false);
}

/* Claims and delivers one pending `open` request (SPEC.md §6.3): at
 * boot, at resume, and on the slow tick. The claim renames before the
 * read; the request applies to the foreground ROM at its next boot,
 * where it wins over state restoration once. A request for the
 * currently running ROM restarts it with the request in place. */
static void
open_deliver(void)
{
	char staged[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char claim[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[2049];
	size_t size = 0;
	if(!fs_service) return;
	if(fs_service->resolve(volume.workspace, "open", staged,
		sizeof(staged)) != SOLAR_OS_NATIVE_OK)
		return;
	{
		bool exists = false;
		if(!fs_service->exists || fs_service->exists(staged, &exists) !=
			SOLAR_OS_NATIVE_OK || !exists)
			return;
	}
	{
		char *dot = strrchr(staged, '/');
		if(!dot) return;
		if(snprintf(claim, sizeof(claim), "%.*s/open.claim",
			(int)(dot - staged), staged) < 0)
			return;
	}
	/* Rename before the read closes the staging race. */
	if(fs_service->rename(staged, claim) != SOLAR_OS_NATIVE_OK) return;
	if(fs_service->read(claim, bytes, sizeof(bytes) - 1, &size) !=
		SOLAR_OS_NATIVE_OK) {
		(void)fs_service->remove(claim, false);
		return;
	}
	(void)fs_service->remove(claim, false);
	bytes[size] = '\0';
	{
		/* The host-written open request carries the resolved `path`.
		 * Volvelle routes it to the app that owns the file: a path
		 * under apps/<slug>/ (ROM-relative or workspace-absolute)
		 * delivers into that app's root, where it applies at the
		 * app's next boot; the running app restarts with it. A path
		 * the install tree does not own drops with a host log. */
		const char *line = bytes;
		bool routed = false;
		char target_root[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char owner[12];
		owner[0] = '\0';
		while(line && *line && !routed) {
			const char *nl = strchr(line, '\n');
			const size_t len = nl ? (size_t)(nl - line) : strlen(line);
			if(len > 5 && strncmp(line, "path:", 5) == 0) {
				const char *value = line + 5;
				size_t vlen = len - 5;
				char resolved[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
				const char *apps = NULL;
				while(vlen && (*value == ' ' || *value == '\t')) {
					++value; --vlen;
				}
				if(vlen >= sizeof(resolved)) break;
				memcpy(resolved, value, vlen);
				resolved[vlen] = '\0';
				/* Workspace-absolute paths strip to ROM space. */
				{
					const size_t root_len = strlen(volume.workspace);
					if(strncmp(resolved, volume.workspace, root_len) == 0 &&
						resolved[root_len] == '/')
						memmove(resolved, resolved + root_len + 1,
							strlen(resolved) - root_len);
				}
				apps = strncmp(resolved, "apps/", 5) == 0
					? resolved + 5 : NULL;
				if(apps) {
					const char *slash = strchr(apps, '/');
					const size_t slug_len = slash ? (size_t)(slash - apps) : 0;
					if(slug_len > 0 && slug_len < sizeof(owner)) {
						memcpy(owner, apps, slug_len);
						owner[slug_len] = '\0';
						if(fs_service->resolve(volume.workspace, "apps",
							target_root, sizeof(target_root)) ==
							SOLAR_OS_NATIVE_OK &&
							fs_service->join(target_root, owner, target_root,
								sizeof(target_root)) == SOLAR_OS_NATIVE_OK)
							routed = true;
					}
				}
			}
			line = nl ? nl + 1 : NULL;
		}
		if(!routed) {
			host->write_utf8("open: no owning app\n", 20);
			return;
		}
		{
			char open_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			if(fs_service->resolve(target_root, "open", open_path,
				sizeof(open_path)) == SOLAR_OS_NATIVE_OK)
				(void)fs_service->write(open_path, bytes, size, false);
		}
		/* The running app restarts with the request in place; an
		 * installed app applies it at its next launch. */
		if(owner[0] && strcmp(owner, current_ctx) == 0) {
			char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			char dotted[192];
			if(fs_service->resolve(volume.workspace, "apps", rom_path,
				sizeof(rom_path)) == SOLAR_OS_NATIVE_OK &&
				fs_service->join(rom_path, owner, rom_path,
					sizeof(rom_path)) == SOLAR_OS_NATIVE_OK &&
				snprintf(dotted, sizeof(dotted), "%s.rom", owner) > 0 &&
				fs_service->resolve(rom_path, dotted, rom_path,
					sizeof(rom_path)) == SOLAR_OS_NATIVE_OK)
				(void)shell_boot_vm2(rom_path, owner);
		}
	}
}

/* Consumes the launcher's `launch` contract file (launcher.md §4.2.1):
 * the ROM writes the app id, the host swaps VM #2 into
 * apps/<slug>/<slug>.rom with its per-slug working root, and drains the
 * file. An unknown slug drops the request with a host-side log. */
static bool
launch_poll(void)
{
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[16];
	size_t size = 0;
	char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	/* Only the launcher's contract drives a swap; an app that halts
	 * returns through the halt path, not through launch. */
	if(!fs_service || strcmp(current_ctx, "launcher") != 0) return false;
	if(fs_service->resolve(volume.workspace, "launch", path, sizeof(path)) !=
		SOLAR_OS_NATIVE_OK)
		return false;
	if(fs_service->read(path, bytes, sizeof(bytes) - 1, &size) !=
		SOLAR_OS_NATIVE_OK || !size)
		return false;
	bytes[size] = '\0';
	{
		char *end = bytes + size;
		while(end > bytes && (end[-1] == '\n' || end[-1] == '\r' ||
			end[-1] == ' ')) --end;
		*end = '\0';
	}
	(void)fs_service->truncate(path, 0);
	if(!volvelle_slug_valid(bytes)) {
		host->write_utf8("launch: bad slug\n", 17);
		return false;
	}
	{
		char slug_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		char dotted[192];
		if(fs_service->resolve(volume.workspace, "apps", slug_dir,
			sizeof(slug_dir)) != SOLAR_OS_NATIVE_OK ||
			fs_service->join(slug_dir, bytes, slug_dir, sizeof(slug_dir)) !=
			SOLAR_OS_NATIVE_OK)
			return false;
		if(snprintf(dotted, sizeof(dotted), "%s.rom", bytes) < 0) return false;
		if(fs_service->resolve(slug_dir, dotted, rom_path, sizeof(rom_path)) !=
			SOLAR_OS_NATIVE_OK)
			return false;
	}
	if(!shell_boot_vm2(rom_path, bytes)) {
		host->write_utf8("launch: boot failed\n", 20);
		return false;
	}
	return true;
}

/* Returns VM #2 to the launcher (the full-shell home). */
static bool
shell_home(void)
{
	const volvelle_embedded_rom_t *launcher_rom = rom_find("launcher");
	if(!launcher_rom) return false;
	if(!materialize_rom(launcher_rom, booted_rom, sizeof(booted_rom)))
		return false;
	return shell_boot_vm2(booted_rom, "launcher");
}

int
main(int argc, char **argv)
{
	if(!(host = solar_os_native_host_get(
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_host_api_v1_t, write_utf8))) ||
		!host->get_service || !host->write_utf8)
		return 1;
	fs_service = solar_os_native_fs_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_fs_api_v1_t, truncate));
	memory_service = solar_os_native_memory_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_memory_api_v1_t, realloc_class));
	foreground = solar_os_native_foreground_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_foreground_api_v1_t, console_gfx_take_redraw));
	if(!fs_service || !memory_service || !foreground) {
		static const char message[] = "Volvelle requires a compatible SolarOS firmware.\n";
		host->write_utf8(message, sizeof(message) - 1U);
		return 1;
	}
	config_service = solar_os_native_saved_config_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_saved_config_api_v1_t, close));
	jobs_service = solar_os_native_jobs_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_jobs_api_v1_t, find));
	inbox_service = solar_os_native_inbox_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_inbox_api_v1_t, snapshot));
	time_service = solar_os_native_time_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_time_api_v1_t, now_us));
	sensors = solar_os_native_sensors_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_sensors_api_v1_t, gnss_status));
	/* Optional services: plumb (the dispatcher branch), inbox. Their
	 * absence degrades through the E5 vocabulary, never a failure. */
	{
		const void *table = host->get_service(SOLAR_OS_PLUMB_SERVICE,
			SOLAR_OS_PLUMB_ABI, sizeof(solar_os_plumb_service_v1_t));
		if(table) plumb = (const solar_os_plumb_service_v1_t *)table;
	}
	tcp = solar_os_native_tcp_stream_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_tcp_stream_api_v1_t, remove));
	streams = solar_os_native_stream_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_stream_api_v1_t, close));

	single_rom = argc > 1;
	if(!volvelle_fs_bind(&volume, fs_service, NULL)) {
		static const char message[] = "Volvelle data root unavailable.\n";
		host->write_utf8(message, sizeof(message) - 1U);
		return 1;
	}
	core_set_console_transport(&e1_transport);
	cx_init(&context);
	core_set_capture(context_capture, NULL);
	config_load();
	theme_materialize();
	/* The keystore is pinned to internal flash (VOLVELLE_HOST_STORE);
	 * its paths stay outside every ROM-visible tree. */
	{
		const char *override = getenv("VOLVELLE_HOST_STORE_DIR");
		snprintf(host_store, sizeof(host_store), "%s",
			override && override[0] ? override : host_store_default);
	}
	factotum_service = factotum_new(host_store);
	core_hide_prefix("state");
	core_hide_prefix(".context");
	cx_restore(&context, factotum_service ? &context_aead : NULL, volume.workspace);

	/* Size the VMs to the host display surface before they boot, so
	 * GUI ROMs that probe .Screen/width at reset lay out to it. The
	 * surface follows the platform through video_dimensions; no
	 * hardcoded Volvelle or device number enters the VMs. */
	if(!screen) screen = volvelle_screen_new();
	volvelle_screen_bind(screen, foreground);
	volvelle_screen_strip(screen, !single_rom);

	/* Full-shell mode boots the status strip first (VM #1). A strip
	 * that halts at boot disables itself; the host reboots it
	 * defensively later (launcher.md §1.1). */
	plumb_register_target();
	open_deliver();
	sys_state_refresh();
	if(!single_rom) {
		strip_set_file_root(volume.workspace); /* chrome: the full tree */
		const volvelle_embedded_rom_t *status_rom = rom_find("status");
		if(!status_rom) {
			static const char message[] =
				"Volvelle status ROM unavailable; running without the strip.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			volvelle_screen_strip(screen, false);
		} else if(!materialize_rom(status_rom, booted_rom, sizeof(booted_rom)) ||
			svm_boot(booted_rom) != 1) {
			static const char message[] = "Could not load the status ROM.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			volvelle_screen_strip(screen, false);
		} else {
			int surface_w = 0, surface_h = 0;
			(void)volvelle_screen_surface(&surface_w, &surface_h);
			svm_resize(surface_w, VOLVELLE_STATUS_H);
			svm_eval_reset();
			if(svm_halted()) volvelle_screen_strip(screen, false);
		}
	}

	if(single_rom) {
		/* Single-ROM mode: the ROM's directory is its working root. */
		char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(fs_service->resolve(volume.workspace, argv[1], rom_path,
			sizeof(rom_path)) != SOLAR_OS_NATIVE_OK) {
			static const char message[] = "Could not resolve the ROM path.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			return 1;
		}
		snprintf(booted_rom, sizeof(booted_rom), "%s", rom_path);
		{
			char *slash = strrchr(rom_path, '/');
			if(slash && slash != rom_path) *slash = '\0';
			core_set_file_root(rom_path);
		}
		if(!system_boot(booted_rom, argc > 2)) {
			static const char message[] = "Could not load ROM.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			return 1;
		}
		if(volvelle_screen_apply(screen))
			screen_resize(volvelle_screen_pane_width(screen),
				volvelle_screen_pane_height(screen));
		if(!uxn_eval(0x100)) {
			static const char message[] = "ROM boot halted.\n";
			host->write_utf8(message, sizeof(message) - 1U);
		}
	} else {
		/* Full-shell mode: the launcher as VM #2 over the strip. The
		 * data root is the working root; the launcher discovers the
		 * installed ROMs under apps/. The launcher boots from the
		 * embedded table when present. */
		const volvelle_embedded_rom_t *launcher_rom = rom_find("launcher");
		if(!launcher_rom || !materialize_rom(launcher_rom, booted_rom,
			sizeof(booted_rom))) {
			static const char message[] = "Could not load the launcher ROM.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			return 1;
		}
		apps_index_write();
		if(!shell_boot_vm2(booted_rom, "launcher")) {
			static const char message[] = "Launcher boot failed.\n";
			host->write_utf8(message, sizeof(message) - 1U);
			return 1;
		}
	}
	if(!dev[0x0f] && argc > 2) {
		static const char message[] = "ROM boot halted.\n";
		host->write_utf8(message, sizeof(message) - 1U);
	}
	if(!dev[0x0f] && argc > 2) {
		/* argv transport (app.md §7.6): the canonical Console stream,
		 * framed ARG/EOA/END exactly as the portable host layer frames
		 * it; argv[1] is the ROM itself. */
		for(int i = 2; i < argc; ++i) {
			for(const char *c = argv[i]; *c; ++c) console_input(*c, CONSOLE_ARG);
			console_input('\n', i == argc - 1 ? CONSOLE_END : CONSOLE_EOA);
		}
	}
	screen_update();
	screen_present();
	while(!dev[0x0f] && session_continue()) {
		guest_input_drain();
		pointer_drain();
		controls_dispatch();
		e1_step();
		/* the E2 change wake (SPEC.md §7.3, bounded poll): the fs
		 * revision counter moves when anything mutated storage; the
		 * watched files re-read only then. */
		if(fs_service->revision) {
			static uint32_t last_revision;
			const uint32_t revision = fs_service->revision();
			if(revision != last_revision) {
				last_revision = revision;
				config_load();
				theme_materialize();
				open_deliver();
				sys_state_refresh();
				context_mount();
			}
		}
		if(context.dirty) cx_persist(&context,
			factotum_service ? &context_aead : NULL, volume.workspace);
		if(context.dirty) context_mount();
		{
			static uint32_t next_clock_us;
			const uint64_t now = foreground->time_us();
			if(now >= next_clock_us) {
				context_daemon_poll();
				context_env_refresh();
				open_deliver();
				sys_state_refresh();
				context_mount();
				next_clock_us = (uint32_t)(now + 1000000u);
			}
		}
		if(launch_poll()) continue;
		if(!single_rom && dev[0x0f]) {
			/* A foreground app halts into the launcher; the restart
			 * byte reports only when the launcher itself halts. */
			if(current_ctx[0] && strcmp(current_ctx, "launcher") != 0) {
				if(shell_home()) continue;
			}
		}
		screen_update();
		uxn_platform_audio_request();
		uxn_cli_audio();
		/* The strip renders in its own loop pass and the host reboots
		 * it defensively when it halts (launcher.md §1.1). */
		if(!single_rom) {
			svm_update();
			if(svm_halted()) {
				svm_reboot(1);
				svm_resize(volvelle_screen_pane_width(screen),
					VOLVELLE_STATUS_H);
				svm_eval_reset();
			}
		}
		if(screen_reqsize)
			screen_resize(volvelle_screen_pane_width(screen),
				volvelle_screen_pane_height(screen));
		screen_present();
		solar_os_native_foreground_cooperate(foreground);
		foreground->sleep_ms(2);
	}
	audio_release();
	if(factotum_service) {
		factotum_free(factotum_service);
		factotum_service = NULL;
	}
	/* Halt semantics: single-ROM mode restarts on the launcher's
	 * System/state; the module reports the exit byte (bring-up: the
	 * restart loop and the full-shell home land with the status VM). */
	{
		const unsigned int status = dev[0x0f] & 0x7f;
		foreground->set_exit_code((int)status);
		return (int)status;
	}
}
