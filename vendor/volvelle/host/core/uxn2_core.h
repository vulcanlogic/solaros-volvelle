/* SPDX-License-Identifier: MIT */
/*
 * Volvelle portable core — public surface over the vendored uxn2 VM + devices.
 *
 * uxn2_core.c is a derived copy of the uxn2 emulator (upstream:
 * git.sr.ht/~rabbits/uxn2, vendored from the Volvelle fork at
 * rns://…/public/uxn2, commit b1ca4a1) with the SDL application layer
 * removed. All retained VM/device code stays byte-identical to upstream
 * where possible; divergences are listed at the top of uxn2_core.c.
 *
 * This header is the seam every Volvelle host (volvelle-cli, volvelle-host,
 * and later the Linux/Android/T-Deck builds) compiles against.
 */
#ifndef VOLVELLE_UXN2_CORE_H
#define VOLVELLE_UXN2_CORE_H

#include <stddef.h>
#include <stdint.h>

/* second-instance symbol routing; see instance.h */
#ifdef VOLVELLE_INSTANCE_PREFIX
#include "instance.h"
#endif

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int8_t Sint8;
typedef int16_t Sint16;
typedef int32_t Sint32;

/* Device page and main memory (single allocation, BANKS_CAP bytes). */
extern Uint8 *ram, dev[0x100];

/* Screen framebuffer state: hosts poll screen_reqdraw and read
   screen_pixels[screen_width * screen_height] after screen_update(). */
extern int screen_reqdraw, screen_reqsize, screen_width, screen_height;
extern int screen_vector;
extern int *screen_pixels;
extern int screen_palette[16];

/* ROM lifecycle. has_args mirrors dev[0x17] (Console/args semantics). */
unsigned int system_boot(char *rom_path, const unsigned int has_args);
unsigned int system_reboot(const unsigned int soft);
void system_meta_parse(void);
/* Point reboot() at a different ROM (shell app swaps: the host changes
   the path, then full-reboots to load it). Copies the path. */
void core_set_boot_path(const char *rom_path);

/* Per-instance File device working root (app.md §5.1): relative paths
   resolve against it. Call before the ROM boots; NULL restores the cwd. */
void core_set_file_root(const char *root);
void core_set_capture(void (*fn)(void *ud, const char *path, int is_write, long bytes, int existed), void *ud);
void core_add_grant_root(const char *path);
void core_hide_prefix(const char *prefix);
void core_ro_prefix(const char *prefix);

/* Synthetic File-device namespace (factotum-like.md §3): relative paths
   under "factotum/" route to the host-provided service instead of the
   real filesystem. Hosts without a service registered keep the plain
   filesystem behavior — a ROM's factotum/ctl read then fails and the
   app degrades standalone-first (app.md §7.5). Per instance. */
typedef struct UxnSynthetic {
	void *ctx;
	/* stat: 0 ok (*size / *dir set), -1 missing */
	int (*stat)(void *ctx, const char *rel, unsigned int *size, int *dir);
	/* read: bytes delivered (0 = EOF or missing); the service owns the
	   per-path read cursor */
	unsigned int (*read)(void *ctx, const char *rel, Uint8 *dest, unsigned int len);
	/* write: bytes accepted (0 = failure); flags bit0 = append */
	unsigned int (*write)(void *ctx, const char *rel, const Uint8 *src, unsigned int len, Uint8 flags);
	/* remove: 1 ok, 0 failure */
	int (*remove)(void *ctx, const char *rel);
} UxnSynthetic;
void core_set_synthetic_fs(const UxnSynthetic *syn);

/* Console transport fulfillment (launcher.md §1.4, app.md §7.3): the
   host parses the ROM's `nc <host> <port>` request itself — no shell,
   no child process. The stream is a plain 8-bit-clean byte pipe: send
   through Console/out, receive vector-per-byte through the Console
   vector, status through Console 0x15 (live/dead) and 0x16 (code).
   NULL means the host has no transport: exec fails 0xff 0xff and ROMs
   degrade to the spool path (app.md §7.3). Optional per host. */
typedef struct UxnConsoleTransport {
	void *ud;
	/* Parses and fulfills the request (§1.4): returns a stream handle
	   >= 0 on success; on failure sets *code to 0xff (malformed or
	   unallowlisted), 0x01 (DNS resolution failure) or 0x02 (connection
	   failure — refused, unreachable, reset) and returns negative.
	   Connection completion is asynchronous: the dial sets 0x15 = 0x02
	   (connecting) immediately and the terminal outcome arrives as a
	   link-event wake (type 0). A second exec while a stream is open or
	   connecting fails with 0x16 = 0x04 (busy) before the connect is
	   ever called. */
	int (*connect)(void *ud, const char *request, Uint8 *code);
	/* Writes one byte to the stream; 0 on success, negative when the
	   stream is not live. */
	int (*write)(void *ud, int handle, Uint8 byte);
	/* Closes the stream. mode #08 semantics: close MUST NOT reconnect. */
	void (*close)(void *ud, int handle);
	/* Samples the stream state for the Console status ports: sets *live
	   (1 while the stream is usable) and *code (the exit code, 0 while
	   live, 0xff on a failed exec). Called from Console 0x15/0x16 DEI. */
	void (*poll)(void *ud, int handle, Uint8 *live, Uint8 *code);
} UxnConsoleTransport;
void core_set_console_transport(const UxnConsoleTransport *t);

/* Inbound transport byte: pokes Console/read (0x12) and fires the
   console vector (vector-per-byte; the ROM ignores the type byte).
   Returns 0 when the vector is unset (the byte is dropped). */
int console_stream_byte(Uint8 byte);
/* Link-state transition without stream content: fires the vector with
   type 0; the ROM reads 0x15/0x16 in the handler. */
int console_stream_event(void);
int console_resize(unsigned int cols, unsigned int rows);

/* Console input delivery (Varvara Console device). */
unsigned int console_input(int c, unsigned int type);

#ifndef VOLVELLE_CONSOLE_ENUM
#define VOLVELLE_CONSOLE_ENUM
enum { CONSOLE_STD = 0x1, CONSOLE_ARG = 0x2, CONSOLE_EOA = 0x3, CONSOLE_END = 0x4 };
#endif
/* VM entry point: evaluate from a vector until BRK. */
unsigned int uxn_eval(Uint16 vector);

/* Host input delivery (Controller 0x80 / Mouse 0x90): each call pokes the
   device page and fires the vector. */
void controller_down(Uint8 mask);
void controller_up(Uint8 mask);
void controller_key(Uint8 key);
void mouse_down(Uint8 mask);
void mouse_up(Uint8 mask);
void mouse_pos(Uint16 x, Uint16 y);
void mouse_scroll(Uint16 x, Uint16 y);

/* Screen: hosts resize before boot and drive frames at their own cadence. */
void screen_resize(int width, int height);
void screen_update(void);

/* Stack depths (exposed for harness stack-leak checks). */
Uint8 core_wst(void);
Uint8 core_rst(void);

/* The Audio device (the SolarOS adaptation; the solaros-uxn
   audio-device design): the mixer renders on the platform's synth worker
   under the host mutex. The seam lives in the integrating module; headless
   builds (VOLVELLE_NO_AUDIO) carry internal stubs. */
int uxn_platform_audio_lock(void);
void uxn_platform_audio_unlock(void);
/* Called on a pitch write: lazy-opens the synth stream. */
void uxn_platform_audio_request(void);
/* The mixer + the event-loop note-end flush + the lazy-open probe. */
unsigned uxn_audio_render(Sint16 *samples, unsigned frames, unsigned rate);
unsigned uxn_audio_used(void);
void uxn_cli_audio(void);

/* The exported device dispatch (the same table the interpreter uses,
   for the platform and the test harness). */
Uint8 core_dei(Uint8 port);
void core_deo(Uint8 port, Uint8 value);

/* The platform seam: the filesystem layer routes through these calls
   (the SolarOS fs service; stateful File calls carry the device id so
   both Varvara File devices keep independent open states). The
   integrating module implements the seam. */
int uxn_platform_rom_open(const char *path);
int uxn_platform_rom_read(Uint8 *dest, unsigned len);
void uxn_platform_rom_close(void);
int uxn_platform_file_resolve(const char *joined, char *resolved, size_t resolved_size);
unsigned uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir);
unsigned uxn_platform_file_open_read(unsigned id, const char *path);
unsigned uxn_platform_file_open_write(unsigned id, const char *path, unsigned append);
unsigned uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len);
unsigned uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len);
void uxn_platform_file_close(unsigned id);
unsigned uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap, unsigned *size, unsigned *dir);
unsigned uxn_platform_file_delete(const char *path);
unsigned uxn_platform_file_make_dirs(const char *path);

/* Host-extension device hook: consulted only when the upstream device
   tables have no handler (ports 0xd0–0xff and other free pages). This is
   where the test harness (AgentTest 0xd0) plugs in, and later the Volvelle
   Console transport request and other platform extensions. */
void core_set_extensions(Uint8 (*ext_dei)(Uint8 port), void (*ext_deo)(Uint8 port, Uint8 value));

/* Rendering hosts plug in via core_set_frame_cb: the core calls the
   redraw hook at the end of each screen_redraw, and the resize hook when
   a ROM changes the Screen size. Unset hooks are no-ops (headless). */
void core_set_frame_cb(void (*redraw)(void), void (*resize)(int width, int height));

/* ROM/window identity from the metadata block (after system_meta_parse). */
int core_is_volvelle(void);
const char *core_title(void);

/* Copies the metadata tag 0x83 icon (24x24, nine 8x8 2bpp tiles, 144
   bytes); returns 0 when the ROM declares no icon. Render with icongen. */
int core_icon_bytes(unsigned char out[144]);

#ifndef VOLVELLE_NO_AUDIO
/* SDL audio device setup (upstream emu_init_audio) and event mapping. */
void core_audio_init(void);
int core_audio_event(Uint32 type);
#endif

#endif
