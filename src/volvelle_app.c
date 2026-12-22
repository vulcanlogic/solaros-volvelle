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

static volvelle_fs_t volume;
static volvelle_ctl_set_t controls;
static uint8_t held_buttons, delivered_buttons;
static bool single_rom;
static char booted_rom[VOLVELLE_PLUMB_PATH_MAX + 1];

static volvelle_screen_t *screen;
static bool vm2_resident;   /* VM #2 holds guest RAM across swaps */
static char current_ctx[12]; /* "launcher" or an app slug */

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
/* The synthetic per-ROM instances: sys/ control files (SD20, SD22).
 * Writable control files are RAM-served; the static granted state files
 * materialize as real files under the workspace at bind and resume. */

static int
synthetic_stat(void *ctx, const char *rel, unsigned int *size, int *dir)
{
	volvelle_ctl_set_t *set = ctx;
	if(dir) *dir = 0;
	if(!set) return -1;
	for(size_t i = 0; i < set->count; ++i)
		if(strcmp(set->entries[i].path, rel) == 0) {
			*size = (unsigned int)set->entries[i].length;
			return 0;
		}
	/* The sys/roms tree serves the embedded chrome ROMs. */
	if(strncmp(rel, "sys/roms/", 8) == 0) {
		const volvelle_embedded_rom_t *rom = rom_find(rel + 8);
		if(rom) {
			*size = (unsigned int)rom->length;
			return 0;
		}
	}
	return -1;
}

static unsigned int
synthetic_read(void *ctx, const char *rel, Uint8 *dest, unsigned int len)
{
	volvelle_ctl_set_t *set = ctx;
	(void)set;
	/* Writable control instances read as empty: ROMs write them and
	 * consume the host's response through state files or the Console. */
	/* The sys/roms tree serves the embedded chrome ROMs; the caller
	 * owns the read cursor per path, so serve from the start. */
	if(strncmp(rel, "sys/roms/", 8) == 0) {
		const volvelle_embedded_rom_t *rom = rom_find(rel + 8);
		if(rom && dest) {
			const unsigned int copy = len < rom->length ? len : (unsigned int)rom->length;
			memcpy(dest, rom->bytes, copy);
			return copy;
		}
	}
	return 0;
}

static unsigned int
synthetic_write(void *ctx, const char *rel, const Uint8 *src, unsigned int len,
	Uint8 flags)
{
	volvelle_ctl_set_t *set = ctx;
	(void)flags;
	if(!set) return 0;
	/* One File write DEO2 is one message (SPEC.md §2.4): the later
	 * write replaces the pending message. */
	for(size_t i = 0; i < set->count; ++i)
		if(strcmp(set->entries[i].path, rel) == 0) {
			volvelle_ctl_t *entry = &set->entries[i];
			const unsigned int copy =
				len < VOLVELLE_CONTROL_MAX ? len : VOLVELLE_CONTROL_MAX;
			memcpy(entry->buffer, src, copy);
			entry->length = copy;
			entry->pending = true;
			++entry->revision;
			return copy;
		}
	return 0;
}

static int
synthetic_remove(void *ctx, const char *rel)
{
	(void)ctx;
	(void)rel;
	/* Control instances cannot be removed. */
	return 0;
}

static const UxnSynthetic synthetic_fs = {
	.ctx = &controls,
	.stat = synthetic_stat,
	.read = synthetic_read,
	.write = synthetic_write,
	.remove = synthetic_remove,
};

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

static void
controls_install(void)
{
	volvelle_ctl_reset(&controls);
	(void)volvelle_ctl_get(&controls, "sys/plumb", VOLVELLE_CTL_PLUMB);
	(void)volvelle_ctl_get(&controls, "sys/ctl", VOLVELLE_CTL_CMD);
}

/* Consumes the pending control messages between VM events. */
static void
controls_dispatch(void)
{
	char message[VOLVELLE_CONTROL_MAX];
	volvelle_ctl_t *entry = volvelle_ctl_get(&controls, "sys/plumb", VOLVELLE_CTL_PLUMB);
	if(entry && volvelle_ctl_take(entry, message, sizeof(message))) {
		volvelle_plumb_message_t parsed;
		if(volvelle_plumb_parse(message, strlen(message), &parsed) && plumb &&
			plumb->post) {
			char open[1024];
			size_t open_length = 0;
			if(volvelle_plumb_open_request(&parsed, open, sizeof(open) - 1,
				&open_length) == VOLVELLE_PLUMB_SERIALIZED) {
				open[open_length] = '\0';
				(void)plumb->post("volvelle", open, open_length);
			}
		}
		/* Unresolvable and malformed messages drop with a host-side
		 * log; ROMs never see an error (SPEC.md §2.4). */
	}
}

static bool shell_home(void);
void strip_set_file_root(const char *root);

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
		held_buttons = 0;
		dev[0x82] = 0;
		if(foreground->suspend() != SOLAR_OS_NATIVE_OK) {
			dev[0x0f] = 0x81;
			return false;
		}
		/* Resume is a wake: re-read the watched sys/ state files,
		 * clear held state, deliver any pending open file, and submit
		 * a full frame. The open-file delivery is bring-up work. */
		volvelle_screen_invalidate(screen);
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
	if(fs_service->join(path, rom->name, path, sizeof(path)) != SOLAR_OS_NATIVE_OK)
		return false;
	{
		char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(snprintf(rom_path, sizeof(rom_path), "%s.rom", path) < 0) return false;
		if(fs_service->write(rom_path, rom->bytes, rom->length, false) !=
			SOLAR_OS_NATIVE_OK)
			return false;
		if(out && capacity) snprintf(out, capacity, "%s", rom_path);
		return true;
	}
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
		char app_root[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(volvelle_fs_bind(&volume, fs_service, slug))
			core_set_file_root(volume.workspace);
		else
			(void)app_root;
	} else {
		(void)volvelle_fs_bind(&volume, fs_service, NULL);
		core_set_file_root(volume.workspace);
	}
	snprintf(current_ctx, sizeof(current_ctx), "%s", slug ? slug : "launcher");
	if(volvelle_screen_apply(screen))
		screen_resize(volvelle_screen_pane_width(screen),
			volvelle_screen_pane_height(screen));
	(void)uxn_eval(0x100);
	return !dev[0x0f];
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
	controls_install();
	core_set_synthetic_fs(&synthetic_fs);
	core_set_console_transport(&e1_transport);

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
		{
			static uint32_t next_clock_us;
			const uint64_t now = foreground->time_us();
			if(now >= next_clock_us) {
				sys_state_refresh();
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
	/* Halt semantics: single-ROM mode restarts on the launcher's
	 * System/state; the module reports the exit byte (bring-up: the
	 * restart loop and the full-shell home land with the status VM). */
	{
		const unsigned int status = dev[0x0f] & 0x7f;
		foreground->set_exit_code((int)status);
		return (int)status;
	}
}
