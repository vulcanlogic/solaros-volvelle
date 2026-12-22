/* SPDX-License-Identifier: EUPL-1.2 */
/* host_core — the platform-neutral VM lifecycle and service cadence
 * (docs/platform_macos.md): VM #2 boots and swaps, the launch/plumb/ctl
 * dispatch, the Console transport fulfillment, the context engine and
 * notification cadences, and the halt/restart policy. A platform shell
 * (Cocoa/SDL today, a JNI service on Android) registers a
 * HostCorePlatform vtable for the pixel- and OS-coupled bits and drives
 * host_core_tick() from its event loop.
 */
#ifndef VOLVELLE_HOST_CORE_H
#define VOLVELLE_HOST_CORE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The pixel- and OS-coupled seams the shell implements. */
struct HostCorePlatform {
	/* the app-pane height (status strip aware) + reset-and-resize
	   (the ROM's boot-time size request re-fires this via the frame
	   callback, §3.2 "request, then trust what we read back") */
	int (*viewport_height)(void);
	void (*viewport_reset_resize)(void);
	/* window frame persistence (app.md §7.4) */
	void (*save_frame)(void);
	void (*restore_frame)(void);
	/* the ROM's menu manifest (hig.md §8.1; SDL/Cocoa only) */
	void (*load_menu)(const char *rom_path);
	/* per-app theme pump, window icon, dock icon after boot */
	void (*boot_chrome)(const char *ctx);
};

void host_core_set_platform(const struct HostCorePlatform *hooks);

/* Launch configuration from the shell's arg parsing. */
void host_core_configure(const char *launcher_path, const char *apps_dir, int shell_mode);
void host_core_set_args(int argstart, int argc, char **argv);
void host_core_set_restarts(int limit);
void host_core_set_rns_alive(int alive);

/* One-time service install: transport, context engine (capture hook,
 * privacy blacklist, ciphertext restore). */
void host_core_init(void);

/* VM #2 lifecycle (in-place replacement, launcher.md §1.1). */
void host_core_boot_vm2(const char *rom_path, const char *ctx);
void host_core_policy_for(const char *rom_path, const char *ctx, int installed);
void host_core_back_to_launcher(void);
void host_core_restart(unsigned int soft);
void host_core_deliver_args(void);

/* One service cadence: stdin, launch polling, sys/ctl+plumb dispatch,
 * transport pump, mesh loop, and the slow ticks. Returns 1 when a
 * dispatch booted a ROM — the shell skips its render step. */
int host_core_tick(void);

/* The ROM wrote System/state: 0 = no halt, 1 = restarted (continue),
 * 2 = exit now, *exit_code carries the ROM's exit byte. */
int host_core_halt_step(int *exit_code);

/* App resolution and the M1 index (launcher.md §4.2.1) — shared with
 * the shell's install/deep-link flows. */
int host_core_resolve_app(const char *id, char *out, size_t cap);
void host_core_write_app_index(void);
void host_core_context_mount(const char *ctx, const char *workdir);
void host_core_menu_invoke(void *ctx, unsigned int routine);
void host_core_standalone_ctx(const char *rom_path, const char *workdir);
void host_core_dbglog(const char *fmt, ...);

const char *host_core_ctx(void);
int host_core_shell_mode(void);
int host_core_attention(void); /* status-strip pulse frames (§6) */

/* Quit path: persist the ciphertext store, unmount the session views. */
void host_core_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif /* VOLVELLE_HOST_CORE_H */
