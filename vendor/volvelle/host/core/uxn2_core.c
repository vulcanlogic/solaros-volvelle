#define _XOPEN_SOURCE 500
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <limits.h>
#include <sys/stat.h>


#include "uxn2_core.h"

#ifndef VOLVELLE_NO_AUDIO
static void audio_reset(void);
#endif

#ifndef __plan9__
#define USED(x) (void)(x)
#endif

/*
Copyright (c) 2021-2026 Devine Lu Linvega, Andrew Alderwick

Permission to use, copy, modify, and distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE.

Vendored for Volvelle from the uxn2 fork (origin: git.sr.ht/~rabbits/uxn2,
volvelle fork rns://…/public/uxn2 at b1ca4a1). This is the SDL application
layer removed so the VM + devices build as a portable core library.
Divergences from upstream uxn2.c, all other code byte-identical:
  - <SDL.h> and the emulator main/event/render/audio-output layer removed;
    emu_redraw/emu_resize are no-ops and hosts poll screen_reqdraw instead
  - the Audio device section and its handler-table entries compile out
    under VOLVELLE_NO_AUDIO (headless builds; the SDL GUI build omits the
    macro and gets the upstream audio section back)
  - ram/dev/screen state made non-static for host access (see uxn2_core.h)
  - core_set_extensions() hooks probed after the upstream device tables in
    emu_dei/emu_deo, for harness (AgentTest 0xd0) and platform devices
  - core_wst/core_rst expose stack depths for stack-leak harness checks
*/

typedef void (*deo_handler)(void);
typedef Uint8 (*dei_handler)(void);

Uint8 *ram, dev[0x100];
static Uint8 ptr[2], stk[2][0x100];
/* live stack depths, refreshed at every DEI/DEO dispatch (after the
   instruction consumed its operands): ptr[] itself only commits at BRK
   (upstream behavior the device page and System/wst DEI rely on), but
   the host harness needs the in-flight depths */
static Uint8 core_live_ptr[2];
unsigned int uxn_eval(Uint16 pc);
static int console_vector, controller_vector, mouse_vector;
int screen_vector;
static int rX, rY, rA, rMX, rMY, rMA, rML, rDX, rDY, rL1, rL2;

/* clang-format off */

#define BANKS 0x10
#define BANKS_CAP BANKS * 0x10000
#define WIDTH (64 * 8)
#define HEIGHT (40 * 8)

#define CLAMP(v, a, b) { if(v < a) v = a; else if(v >= b) v = b; }

static inline Uint16 peek2(const Uint8 *d) { return ((Uint16)d[0] << 8) | d[1]; }
static inline void poke2(Uint8 *d, Uint16 v) { d[0] = v >> 8, d[1] = v; }

/* Rendering hosts plug in via core_set_frame_cb: the core calls the
   redraw hook at the end of each screen_redraw, and the resize hook when
   a ROM changes the Screen size. Unset hooks are no-ops (headless). */
static void (*core_cb_redraw)(void);
static void (*core_cb_resize)(int width, int height);

void
core_set_frame_cb(void (*redraw)(void), void (*resize)(int width, int height))
{
	core_cb_redraw = redraw, core_cb_resize = resize;
}

static void
emu_redraw(void)
{
	if(core_cb_redraw) core_cb_redraw();
}

static void
emu_resize(void)
{
	if(core_cb_resize) core_cb_resize(screen_width, screen_height);
}

/* Host-extension devices (uxn2_core.h). */
static Uint8 (*core_ext_dei)(Uint8 port);
static void (*core_ext_deo)(Uint8 port, Uint8 value);

void
core_set_extensions(Uint8 (*ext_dei)(Uint8 port), void (*ext_deo)(Uint8 port, Uint8 value))
{
	core_ext_dei = ext_dei, core_ext_deo = ext_deo;
}

Uint8
core_wst(void)
{
	return core_live_ptr[0];
}

Uint8
core_rst(void)
{
	return core_live_ptr[1];
}

/* clang-format on */

/*
@|System ------------------------------------------------------------ */

static char *system_boot_path;
static Uint16 system_meta_addr, system_icon_addr;
static Uint8 system_volvelle;
static char system_title[32];

static void
system_print(char *name, int r)
{
	Uint8 i;
	fprintf(stderr, "%s%c", name, ptr[r] - 8 ? ' ' : '|');
	for(i = ptr[r] - 8; i != ptr[r]; i++)
		fprintf(stderr, "%02x%c", stk[r][i], i == 0xff ? '|' : ' ');
	fprintf(stderr, "<%02x\n", ptr[r]);
}

static unsigned int
system_load(const char *rom_path)
{
	FILE *f = fopen(rom_path, "rb");
	if(f) {
		unsigned int i = 0, l = fread(ram + 0x100, 0x10000 - 0x100, 1, f);
		while(l && ++i < BANKS)
			l = fread(ram + i * 0x10000, 0x10000, 1, f);
		fclose(f);
	}
	return !!f;
}

unsigned int
system_boot(char *rom_path, const unsigned int has_args)
{
	ram = (Uint8 *)calloc(BANKS_CAP, sizeof(Uint8));
	system_boot_path = rom_path;
	dev[0x17] = has_args;
	return ram && system_load(rom_path);
}

void
core_set_boot_path(const char *rom_path)
{
	size_t len = strlen(rom_path);
	char *copy = malloc(len + 1);
	if(!copy) return;
	memcpy(copy, rom_path, len + 1);
	system_boot_path = copy;
}

unsigned int
system_reboot(const unsigned int soft)
{
	memset(dev, 0, 0x100);
	memset(stk[0], 0, 0x100);
	memset(stk[1], 0, 0x100);
	system_meta_addr = system_icon_addr = 0, system_volvelle = 0;
	if(soft)
		memset(ram + 0x100, 0, 0xff00);
	else
		memset(ram, 0, 0x10000);
	ptr[0] = ptr[1] = 0;
	console_vector = screen_vector = controller_vector = mouse_vector = 0;
#ifndef VOLVELLE_NO_AUDIO
	audio_reset();
#endif
	rX = rY = rA = rMX = rMY = rMA = rML = rDX = rDY = rL1 = rL2 = 0;
	return system_load(system_boot_path);
}

static void
system_deo_expansion(void)
{
	const Uint16 exp = peek2(dev + 2);
	Uint8 *aptr = ram + exp;
	unsigned int cmd = ram[exp];
	unsigned int length = peek2(aptr + 1);
	unsigned int bank = peek2(aptr + 3) * 0x10000;
	unsigned int addr = peek2(aptr + 5);
	if(length > 0x10000 - addr)
		length = 0x10000 - addr;
	if(cmd == 0x0) {
		if(bank < BANKS_CAP)
			memset(ram + bank + addr, ram[exp + 7], length);
	} else if(cmd == 1 || cmd == 2) {
		unsigned int dst_bank = peek2(aptr + 7) * 0x10000;
		unsigned int dst_addr = peek2(aptr + 9);
		if(length > 0x10000 - dst_addr)
			length = 0x10000 - dst_addr;
		if(bank < BANKS_CAP && dst_bank < BANKS_CAP)
			memmove(ram + dst_bank + dst_addr, ram + bank + addr, length);
	} else
		fprintf(stderr, "Unknown command: %02x\n", ram[exp]);
}

/* clang-format off */

static Uint8 system_dei_wst(void) { return ptr[0]; }
static Uint8 system_dei_rst(void) { return ptr[1]; }
static void system_deo_wst(void) { ptr[0] = dev[4]; }
static void system_deo_rst(void) { ptr[1] = dev[5]; }
static void system_deo_meta(void) { system_meta_addr = peek2(&dev[0x06]); }
static void system_deo_print(void) { system_print("WST", 0), system_print("RST", 1); }

void
system_meta_parse(void)
{
	Uint8 *meta, *end, count;
	int i = 0, j, volvelle;
	if(system_meta_addr < 0x100 || system_meta_addr - 0x100 >= 0x10000 - 0x100)
		return;
	meta = ram + system_meta_addr, end = meta + 256;
	meta++; /* version byte */
	while(meta < end && *meta && *meta != '\n' && i < 0x1e)
		system_title[i++] = *meta++;
	/* Volvelle ROMs use four NUL-terminated strings (name, author, date,
	   description); other ROMs pack the lines into one 0a-separated blob */
	volvelle = meta < end && *meta == '\0';
	system_title[i] = '\0';
	while(meta < end && *meta)
		meta++; /* discard remaining text lines */
	meta++; /* NUL terminator */
	if(volvelle)
		for(j = 0; j < 3; j++) {
			while(meta < end && *meta)
				meta++; /* author, date, description */
			meta++;
		}
	if(!(count = meta < end ? *meta++ : 0))
		return;
	for(j = 0; j < count && meta + 2 < end; j++) {
		int tag = *meta++;
		Uint16 value = peek2(meta);
		meta += 2;
		/* 83: 24x24 icon in the chr format */
		if(tag == 0x83 && value >= 0x100 && value + 144 <= 0x10000)
			system_icon_addr = value;
		/* 57: Volvelle platform — host cursor stays visible */
		else if(tag == 0x57)
			system_volvelle = 1;
	}
}

int
core_is_volvelle(void)
{
	return system_volvelle;
}

const char *
core_title(void)
{
	return system_title;
}

/* Renders the metadata tag 0x83 icon (24x24, nine 8x8 2bpp tiles) with
   the live palette. Upstream rendered this in emu_set_icon; SDL-free here
   so any renderer can consume it. */
int
core_icon_bytes(unsigned char out[144])
{
	int i;
	if(!system_icon_addr || system_icon_addr - 0x100 + 144 > 0x10000)
		return 0;
	for(i = 0; i < 144; i++)
		out[i] = ram[system_icon_addr + i];
	return 1;
}

/* clang-format on */

/*
@|Console ----------------------------------------------------------- */

#define CONSOLE_STD 0x1
#define CONSOLE_ARG 0x2
#define CONSOLE_EOA 0x3
#define CONSOLE_END 0x4

unsigned int
console_input(int c, unsigned int type)
{
	if(getenv("VOLVELLE_TRANSPORT_DEBUG"))
		fprintf(stderr, "[transport] input type=%u c=%02x\n", type, (unsigned char)c);
	dev[0x12] = c, dev[0x17] = type;
	if(console_vector)
		uxn_eval(console_vector);
	return type != CONSOLE_END;
}

/* --- Console transport (launcher.md §1.4) --------------------------------- */

static const UxnConsoleTransport *console_transport;
static int console_stream = -1; /* live stream handle, -1 when idle */
/* exec results (busy, malformed) are terminal codes the ROM reads
   immediately after the exec — the DEI hook must not re-poll them away
   (§1.4: 0x16 is written by each exec result); the hold serves once */
static Uint8 console_code_hold;

void core_set_console_transport(const UxnConsoleTransport *t)
{
	console_transport = t;
}

int
console_stream_byte(Uint8 byte)
{
	/* delivered vector-per-byte; the ROM ignores the type byte, so the
	   plain CONSOLE_STD delivery keeps one path for every backend */
	return console_input(byte, CONSOLE_STD);
}

/* Link-state transition without stream content: fires the console
   vector with the type byte 0 — the ROM reads 0x15 (live/dead) and
   0x16 (code) in the handler to tell data from a link event. */
int
console_stream_event(void)
{
	dev[0x17] = 0;
	if(console_vector)
		uxn_eval(console_vector);
	return console_vector != 0;
}

/* Terminal resize (platform_macos.md: TUI front-ends advertise
   dimensions on SIGWINCH): fires the console vector with the type
   byte 5 — the ROM reads the column count on 0x13 and the row count
   on 0x14 (the Console pad pair), then re-probes via its own ANSI
   chord (app.md §7.8: resize is never assumed). */
int
console_resize(unsigned int cols, unsigned int rows)
{
	if(!console_vector) return 0;
	dev[0x13] = (Uint8)cols;
	dev[0x14] = (Uint8)rows;
	dev[0x17] = 5;
	uxn_eval(console_vector);
	return 1;
}

/* Console/addr (0x1c/0x1d) points at a NUL-terminated request; copy it
   out of ROM memory bounded to the buffer, never trusting ROM layout. */
static void
console_read_request(char *out, unsigned int cap)
{
	unsigned int addr = peek2(&dev[0x1c]);
	unsigned int i;
	for(i = 0; i + 1 < cap; i++) {
		Uint8 b = addr + i < 0x10000 ? ram[(addr + i) & 0xffff] : 0;
		if(!b) break;
		out[i] = (char)b;
	}
	out[i] = 0;
}

static void
console_deo_exec(void)
{
	Uint8 mode = dev[0x1e];
	char request[264];
	Uint8 code = 0xff;
	if(mode & 0x08) {
		/* close-only: close MUST NOT reconnect (§1.4); a deliberate
		   close leaves 0x15 = 0x00 and 0x16 = 0x00 */
		if(console_transport && console_stream >= 0)
			console_transport->close(console_transport->ud, console_stream);
		console_stream = -1;
		dev[0x15] = 0, dev[0x16] = 0;
		return;
	}
	if(!console_transport) {
		/* hosts without the extension fail the exec; ROMs degrade to
		   spool/standalone (app.md §7.3). The wake fires only when
		   the link state actually changed (§1.4.3) */
		dev[0x16] = 0xff;
		if(dev[0x15]) { dev[0x15] = 0; console_stream_event(); }
		return;
	}
	/* one live stream per VM (§1.4.3): a second exec while a stream is
	   open or connecting fails with 0x16 = 0x04 — the existing stream's
	   state is untouched, and no wake fires (the ROM can poll 0x16 now) */
	if(console_stream >= 0) {
		dev[0x16] = 0x04;
		console_code_hold = 0x04;
		return;
	}
	console_read_request(request, sizeof request);
	console_stream = console_transport->connect(console_transport->ud, request, &code);
	if(console_stream < 0) {
		dev[0x16] = code;
		if(dev[0x15]) { dev[0x15] = 0; console_stream_event(); }
		return;
	}
	/* the dial: 0x15 = 0x02 connecting immediately (§1.4.4); the
	   terminal outcome arrives on the link-event wake */
	dev[0x15] = 0x02, dev[0x16] = 0;
}

static Uint8 console_dei_live(void)
{
	if(console_transport && console_stream >= 0)
		console_transport->poll(console_transport->ud, console_stream,
		    &dev[0x15], &dev[0x16]);
	return dev[0x15];
}

static Uint8 console_dei_code(void)
{
	console_dei_live();
	if(console_code_hold) {
		/* an exec result outranks the stream's own code until read */
		dev[0x16] = console_code_hold;
		console_code_hold = 0;
	}
	return dev[0x16];
}

/* clang-format off */

static void console_deo_vector(void) { console_vector = peek2(&dev[0x10]); }
static void console_deo_stdout(void)
{
	if(console_transport && console_stream >= 0) {
		/* mode #03 streaming: out goes to the transport, not the terminal */
		console_transport->write(console_transport->ud, console_stream, dev[0x18]);
		return;
	}
	fputc(dev[0x18], stdout), fflush(stdout);
}
static void console_deo_stderr(void) { fputc(dev[0x19], stderr), fflush(stderr); }
static void console_deo_hb(void) { fprintf(stderr, "%02x", dev[0x1a]); }
static void console_deo_lb(void) { fprintf(stderr, "%02x", dev[0x1b]); }

/* clang-format on */

/*
@|Screen ------------------------------------------------------------ */

#define screen_zoom 1

int screen_reqsize;
int screen_reqdraw;
int screen_width, screen_height, screen_wmar2, screen_hmar2;
int *screen_pixels, screen_palette[16];
static Uint8 *screen_layers;

static const Uint8 blend_lut[16][2][4] = {
	{{0, 0, 1, 2}, {0, 0, 4, 8}},
	{{0, 1, 2, 3}, {0, 4, 8, 12}},
	{{0, 2, 3, 1}, {0, 8, 12, 4}},
	{{0, 3, 1, 2}, {0, 12, 4, 8}},
	{{1, 0, 1, 2}, {4, 0, 4, 8}},
	{{1, 1, 2, 3}, {4, 4, 8, 12}},
	{{1, 2, 3, 1}, {4, 8, 12, 4}},
	{{1, 3, 1, 2}, {4, 12, 4, 8}},
	{{2, 0, 1, 2}, {8, 0, 4, 8}},
	{{2, 1, 2, 3}, {8, 4, 8, 12}},
	{{2, 2, 3, 1}, {8, 8, 12, 4}},
	{{2, 3, 1, 2}, {8, 12, 4, 8}},
	{{3, 0, 1, 2}, {12, 0, 4, 8}},
	{{3, 1, 2, 3}, {12, 4, 8, 12}},
	{{3, 2, 3, 1}, {12, 8, 12, 4}},
	{{3, 3, 1, 2}, {12, 12, 4, 8}}};

static void
system_deo_colorize(void)
{
	unsigned int i, shift, colors[4];
	for(i = 0, shift = 4; i < 4; ++i, shift ^= 4) {
		Uint8
			r = dev[0x8 + i / 2] >> shift & 0xf,
			g = dev[0xa + i / 2] >> shift & 0xf,
			b = dev[0xc + i / 2] >> shift & 0xf;
		colors[i] = 0x0f000000 | r << 16 | g << 8 | b;
		colors[i] |= colors[i] << 4;
	}
	for(i = 0; i < 16; i++)
		screen_palette[i] = colors[i < 4 ? i : i >> 2];
	screen_reqdraw = 1;
}

void
screen_resize(int width, int height)
{
	if(width != screen_width || height != screen_height) {
		int length;
		screen_width = width, screen_wmar2 = width + 0x10;
		poke2(&dev[0x22], screen_width);
		screen_height = height, screen_hmar2 = height + 0x10;
		poke2(&dev[0x24], screen_height);
		length = screen_wmar2 * screen_hmar2;
		screen_layers = realloc(screen_layers, length);
		memset(screen_layers, 0, length);
		screen_reqsize = screen_reqdraw = 1;
	}
}

static void
screen_redraw(void)
{
	if(screen_zoom == 1) {
		int y, *dst_ptr = screen_pixels;
		Uint8 *src_ptr = &screen_layers[8 * screen_wmar2 + 8];
		for(y = 0; y < screen_height; y++) {
			int *dst_end = dst_ptr + screen_width;
			while(dst_ptr < dst_end)
				*dst_ptr++ = screen_palette[*src_ptr++];
			src_ptr += 0x10;
		}
	} else {
		const int stride = screen_width * screen_zoom;
		const int zoom_stride = screen_zoom * stride;
		int x, y, k, l, row_base = 0, i_base = 8 * screen_wmar2 + 8;
		for(y = 0; y < screen_height; y++, row_base += zoom_stride, i_base += screen_wmar2) {
			int i = i_base, xs = 0;
			for(x = 0; x < screen_width; x++, i++, xs += screen_zoom) {
				const int c = screen_palette[screen_layers[i]];
				int oo = row_base + xs;
				for(k = 0; k < screen_zoom; k++, oo += stride)
					for(l = 0; l < screen_zoom; l++)
						screen_pixels[oo + l] = c;
			}
		}
	}
	emu_redraw();
	screen_reqdraw = 0;
}

void
screen_update(void)
{
	if(screen_vector)
		uxn_eval(screen_vector);
	if(screen_reqsize) {
		static int pixel_capacity;
		int need = screen_width * screen_height * screen_zoom * screen_zoom;
		if(need > pixel_capacity) {
			pixel_capacity = need;
			screen_pixels = realloc(screen_pixels, need * sizeof(unsigned int));
		}
		screen_reqsize = 0;
		emu_resize();
	}
	if(screen_reqdraw)
		screen_redraw();
}


static void
screen_deo_pixel(void)
{
	const int ctrl = dev[0x2e];
	const int hi = ctrl & 0x40;
	const int x = rX < 0 ? 0 : rX, y = rY < 0 ? 0 : rY;
	const Uint8 mask = hi ? 0x3 : 0xc;
	const Uint8 color = hi ? ((ctrl & 0x3) << 2) : (ctrl & 0x3);
	if(x < screen_width && y < screen_height) {
		/* fill mode */
		if(ctrl & 0x80) {
			const int x1 = (ctrl & 0x10) ? 8 : x + 8;
			const int x2 = (ctrl & 0x10) ? x : screen_width;
			const int y1 = (ctrl & 0x20) ? 8 : y + 8;
			const int y2 = (ctrl & 0x20) ? y : screen_height;
			const int hor = (x2 + 8) - x1;
			const int ver = (y2 + 8) - y1;
			Uint8 *row = &screen_layers[y1 * screen_wmar2 + x1];
			Uint8 *end = row + ver * screen_wmar2;
			for(; row < end; row += screen_wmar2) {
				Uint8 *dst = row, *dst_end = row + hor;
				while(dst < dst_end)
					*dst = (*dst & mask) | color, dst++;
			}
		}
		/* pixel mode */
		else {
			Uint8 *dst = &screen_layers[(y + 8) * screen_wmar2 + (x + 8)];
			*dst = (*dst & mask) | color;
			if(rMX) rX += ctrl & 0x10 ? -1 : 1;
			if(rMY) rY += ctrl & 0x20 ? -1 : 1;
		}
		screen_reqdraw = 1;
	}
}

static void
screen_deo_sprite(void)
{
	const int ctrl = dev[0x2f];
	const int flipx = ctrl & 0x10, flipy = ctrl & 0x20;
	const int dx = flipx ? -rDY : rDY, dy = flipy ? -rDX : rDX;
	const int row_start = flipx ? 0 : 7, row_delta = flipx ? 1 : -1;
	const int col_start = flipy ? 7 : 0, col_delta = flipy ? -1 : 1;
	const int layer = ctrl & 0x40, layer_mask = layer ? 0x3 : 0xc;
	const int is_2bpp = ctrl >> 7;
	const int addr_incr = rMA << is_2bpp;
	const int stride = screen_wmar2;
	const int blend = ctrl & 0xf;
	const int row_step = dy * stride;
	const Uint8 opaque_mask = blend % 5;
	const Uint8 *table = blend_lut[blend][layer >> 6];
	int i, j, x = rX, y = rY;
	int row_base = (y + 8) * stride;
	for(i = 0; i <= rML; i++, x += dx, y += dy, rA = (rA + addr_incr) & 0xffff, row_base += row_step) {
		if(x < -8 || y < -8 || x + 16 > stride || y + 16 > screen_hmar2) continue;
		Uint8 *dst = screen_layers + row_base + x + 8;
		const Uint8 *col = &ram[rA + col_start];
		if(opaque_mask)
			for(j = 0; j < 8; j++, dst += stride, col += col_delta) {
				Uint8 *d = dst;
				const int ch1 = *col, ch2 = is_2bpp ? (col[8] << 1) : 0;
				int row = row_start;
				for(int k = 0; k < 8; k++, d++, row += row_delta) {
					const int color = ((ch1 >> row) & 1) | ((ch2 >> row) & 2);
					*d = (*d & layer_mask) | table[color];
				}
			}
		else
			for(j = 0; j < 8; j++, dst += stride, col += col_delta) {
				Uint8 *d = dst;
				const int ch1 = *col, ch2 = is_2bpp ? (col[8] << 1) : 0;
				int row = row_start;
				for(int k = 0; k < 8; k++, d++, row += row_delta) {
					const int color = ((ch1 >> row) & 1) | ((ch2 >> row) & 2);
					if(color) *d = (*d & layer_mask) | table[color];
				}
			}
	}
	screen_reqdraw = 1;
	if(rMX) rX += flipx ? -rDX : rDX;
	if(rMY) rY += flipy ? -rDY : rDY;
}

/* clang-format off */

static Uint8 screen_dei_rx(void) { dev[0x29] = rX; return rX >> 8; }
static Uint8 screen_dei_ry(void) { dev[0x2b] = rY; return rY >> 8; }
static Uint8 screen_dei_ra(void) { dev[0x2d] = rA; return rA >> 8; }
static void screen_deo_vector(void) { screen_vector = peek2(&dev[0x20]); }
static void screen_deo_width(void) { screen_resize(peek2(&dev[0x22]) & 0xfff, screen_height & 0xfff); }
static void screen_deo_height(void) { screen_resize(screen_width & 0xfff, peek2(&dev[0x24]) & 0xfff); }
static void screen_deo_auto(void) { rMX = dev[0x26] & 0x1, rMY = dev[0x26] & 0x2, rMA = (dev[0x26] & 0x4) << 1, rML = dev[0x26] >> 4, rDX = rMX << 3, rDY = rMY << 2; }
static void screen_deo_x(void) { rX = (Sint16)peek2(&dev[0x28]); }
static void screen_deo_y(void) { rY = (Sint16)peek2(&dev[0x2a]); }
static void screen_deo_addr(void) { rA = peek2(&dev[0x2c]); }

/* clang-format on */

/*
@|Audio ------------------------------------------------------------- */

#ifndef VOLVELLE_NO_AUDIO

/* The Audio device: the four Varvara voices (pages 0x30-0x60) over
 * unsigned 8-bit mono samples in base RAM. SolarOS adaptation of the
 * solaros-uxn audio-device design: the mixer renders on the platform's
 * synth worker under the host mutex; the VM thread guards voice
 * mutations with the same lock. Pitch 60 plays one sample byte per
 * output frame; each semitone scales the rate by 2^(1/12); the base
 * rate is the synth stream's rate (upstream's reference emulator omits
 * audio, so these rate semantics are the documented choice). The
 * platform seam (uxn_platform_audio_*) lives in uxn2_core.h. */

#define AUDIO_BASE 0x30U
#define AUDIO_VOICES 4U
#define AUDIO_FULL 255U
#define AUDIO_HALF 128U

enum { AUDIO_ATTACK, AUDIO_DECAY, AUDIO_SUSTAIN, AUDIO_RELEASE, AUDIO_DONE };

typedef struct {
	Uint16 addr, length, adsr;
	Uint8 volume, note;
	Uint8 looping, playing, ended, finished;
	Uint8 stage, stage_to;
	Uint32 stage_frames;
	Sint32 gain_q16, step_q16;
	Uint32 position_q8;
} UxnAudio;

static UxnAudio audio_voices[AUDIO_VOICES];
static Uint8 audio_used;

/* Rate multiplier per note as Q8: 2^((note-60)/12), so pitch 60 plays one
 * sample byte per frame. */
static const Uint16 audio_rate_lut[128] = {
	    8,     8,     9,    10,    10,    11,    11,    12,
	   13,    13,    14,    15,    16,    17,    18,    19,
	   20,    21,    23,    24,    25,    27,    29,    30,
	   32,    34,    36,    38,    40,    43,    45,    48,
	   51,    54,    57,    60,    64,    68,    72,    76,
	   81,    85,    91,    96,   102,   108,   114,   121,
	  128,   136,   144,   152,   161,   171,   181,   192,
	  203,   215,   228,   242,   256,   271,   287,   304,
	  323,   342,   362,   384,   406,   431,   456,   483,
	  512,   542,   575,   609,   645,   683,   724,   767,
	  813,   861,   912,   967,  1024,  1085,  1149,  1218,
	 1290,  1367,  1448,  1534,  1625,  1722,  1825,  1933,
	 2048,  2170,  2299,  2435,  2580,  2734,  2896,  3069,
	 3251,  3444,  3649,  3866,  4096,  4340,  4598,  4871,
	 5161,  5468,  5793,  6137,  6502,  6889,  7298,  7732,
	 8192,  8679,  9195,  9742, 10321, 10935, 11585, 12274};

static void
audio_end_note(UxnAudio *v)
{
	v->playing = 0, v->finished = 1, v->gain_q16 = 0;
}

/* Enters the current stage, skipping zero-length ones. Leaves a running
 * ramp (stage_frames > 0) or an ended note behind. */
static void
audio_stage_enter(UxnAudio *v, unsigned rate)
{
	static const Uint8 stage_target[4] = {AUDIO_FULL, AUDIO_HALF, AUDIO_HALF, 0};
	while(v->stage <= AUDIO_RELEASE) {
		const unsigned nib = (v->adsr >> ((3 - v->stage) * 4)) & 0xf;
		const Uint8 target = stage_target[v->stage];
		const Uint32 frames = (Uint32)nib * rate / 15U;
		if(!frames) {
			v->gain_q16 = (Sint32)target << 16, v->stage++;
			continue;
		}
		v->stage_to = target;
		v->stage_frames = frames;
		v->step_q16 = (Sint32)(((Uint32)target << 16) - (Uint32)v->gain_q16) /
			(Sint32)frames;
		return;
	}
	audio_end_note(v);
	v->position_q8 = (Uint32)v->length << 8;
}

static void
audio_trigger(unsigned index)
{
	UxnAudio *v = &audio_voices[index];
	UxnAudio next;
	const unsigned base = AUDIO_BASE + index * 0x10U;
	next.addr = peek2(&dev[base + 0xc]);
	next.length = peek2(&dev[base + 0xa]);
	next.adsr = peek2(&dev[base + 0x8]);
	next.volume = dev[base + 0xe];
	next.note = dev[base + 0xf] & 0x7f;
	next.looping = !(dev[base + 0xf] & 0x80);
	next.ended = 0, next.finished = 0, next.stage_to = 0;
	next.stage_frames = 0, next.step_q16 = 0;
	next.position_q8 = 0;
	next.gain_q16 = next.adsr ? 0 : (Sint32)AUDIO_FULL << 16;
	next.stage = next.adsr ? AUDIO_ATTACK : AUDIO_DONE;
	if(!next.length) {
		/* Nothing to play: report the note as finished. */
		next.playing = 0, next.finished = 1;
	} else {
		next.playing = 1;
	}
	*v = next;
	audio_used = 1;
	uxn_platform_audio_request();
}

/* One mixer frame for one voice: envelope step, then sample cursor. */
static void
audio_voice_frame(UxnAudio *v, unsigned rate)
{
	if(v->stage <= AUDIO_RELEASE && !v->stage_frames)
		audio_stage_enter(v, rate);
	if(v->stage <= AUDIO_RELEASE) {
		v->gain_q16 += v->step_q16;
		if(!--v->stage_frames) {
			v->gain_q16 = (Sint32)v->stage_to << 16;
			v->stage++;
			audio_stage_enter(v, rate);
		}
	}
	if(v->playing && !v->ended) {
		v->position_q8 += audio_rate_lut[v->note];
		if(v->position_q8 >= (Uint32)v->length << 8) {
			if(v->looping) {
				do v->position_q8 -= (Uint32)v->length << 8;
				while(v->position_q8 >= (Uint32)v->length << 8);
			} else {
				v->ended = 1;
				if(!v->adsr) {
					audio_end_note(v);
				} else if(v->stage <= AUDIO_SUSTAIN) {
					/* Sample done: release from the current gain. */
					v->stage = AUDIO_RELEASE;
					audio_stage_enter(v, rate);
				}
			}
		}
	}
}

static void
audio_trigger_guarded(unsigned index)
{
	const int locked = uxn_platform_audio_lock();
	audio_trigger(index);
	if(locked) uxn_platform_audio_unlock();
}

/* Seeks the playback cursor to .Audio/position, as the port is r/w. Both
 * halves of the short share this handler, matching the Screen/x pattern. */
static void
audio_deo_position(unsigned index)
{
	const int locked = uxn_platform_audio_lock();
	const unsigned base = AUDIO_BASE + index * 0x10U;
	UxnAudio *v = &audio_voices[index];
	Uint32 position = peek2(&dev[base + 2]);
	if(position > v->length) position = v->length;
	v->position_q8 = position << 8;
	if(locked) uxn_platform_audio_unlock();
}

static void
audio_reset(void)
{
	memset(audio_voices, 0, sizeof(audio_voices));
	audio_used = 0;
}

/* DEI handlers refresh the short and return the queried byte. */
static Uint8
audio_dei_position(unsigned index)
{
	const int locked = uxn_platform_audio_lock();
	const unsigned base = AUDIO_BASE + index * 0x10U;
	UxnAudio *v = &audio_voices[index];
	unsigned position = v->position_q8 >> 8;
	if(position > v->length) position = v->length;
	dev[base + 2] = (Uint8)(position >> 8), dev[base + 3] = (Uint8)position;
	if(locked) uxn_platform_audio_unlock();
	return dev[base + 2];
}

static Uint8
audio_dei_output(unsigned index)
{
	const int locked = uxn_platform_audio_lock();
	const unsigned base = AUDIO_BASE + index * 0x10U;
	dev[base + 4] = (Uint8)(audio_voices[index].gain_q16 >> 16);
	if(locked) uxn_platform_audio_unlock();
	return dev[base + 4];
}

/* Mixes one block of interleaved signed 16-bit stereo PCM at the given
 * rate. Called under the host mutex from the module's synth callback; the
 * VM thread mutates the voices only under the same guard. The mixer reads
 * sample bytes from base RAM concurrently with the VM thread, matching
 * upstream's shared-ram audio thread. */
unsigned
uxn_audio_render(Sint16 *samples, unsigned frames, unsigned rate)
{
	unsigned vol_l[AUDIO_VOICES], vol_r[AUDIO_VOICES];
	unsigned finished = 0;
	unsigned i, f;
	int live = 0;
	if(!frames || !rate) return 0;
	for(i = 0; i < AUDIO_VOICES; i++) {
		UxnAudio *v = &audio_voices[i];
		/* Q8 reciprocal of volume/15, so sample paths divide by nothing. */
		vol_l[i] = (unsigned)(v->volume >> 4) * 256U / 15U;
		vol_r[i] = (unsigned)(v->volume & 0xf) * 256U / 15U;
		if(v->playing) live = 1;
		if(v->finished) finished |= 1U << i;
	}
	if(!live) {
		memset(samples, 0, (size_t)frames * 4U);
		return finished;
	}
	for(f = 0; f < frames; f++) {
		Sint32 left = 0, right = 0;
		for(i = 0; i < AUDIO_VOICES; i++) {
			UxnAudio *v = &audio_voices[i];
			int sample = 0;
			Sint32 gain_q8;
			if(!v->playing) continue;
			audio_voice_frame(v, rate);
			if(v->playing && !v->ended)
				sample = (int)ram[(Uint16)(v->addr + (v->position_q8 >> 8))] - 128;
			gain_q8 = v->gain_q16 >> 8;
			left += (sample * gain_q8 * (Sint32)vol_l[i]) >> 16;
			right += (sample * gain_q8 * (Sint32)vol_r[i]) >> 16;
		}
		*samples++ = left > 32767 ? 32767 : left < -32768 ? -32768 : (Sint16)left;
		*samples++ = right > 32767 ? 32767 : right < -32768 ? -32768 : (Sint16)right;
	}
	for(i = 0; i < AUDIO_VOICES; i++)
		if(audio_voices[i].finished) finished |= 1U << i;
	return finished;
}

unsigned
uxn_audio_used(void)
{
	return audio_used;
}

/* Fires the note-end vectors of voices that finished since the last
 * call. Call from the module event loop, never from inside a vector: the
 * interpreter is not reentrant. */
void
uxn_cli_audio(void)
{
	Uint8 pending[AUDIO_VOICES];
	unsigned i;
	const int locked = uxn_platform_audio_lock();
	for(i = 0; i < AUDIO_VOICES; i++)
		pending[i] = audio_voices[i].finished, audio_voices[i].finished = 0;
	if(locked) uxn_platform_audio_unlock();
	for(i = 0; i < AUDIO_VOICES; i++) {
		if(!pending[i]) continue;
		const Uint16 vector = peek2(&dev[(Uint8)(AUDIO_BASE + i * 0x10U)]);
		if(vector && !dev[0x0f]) uxn_eval(vector);
	}
}

#define AUDIO_VOICE(i) \
	static void audio##i##_deo_pitch(void) { audio_trigger_guarded(i); } \
	static void audio##i##_deo_position(void) { audio_deo_position(i); } \
	static Uint8 audio##i##_dei_position(void) { return audio_dei_position(i); } \
	static Uint8 audio##i##_dei_output(void) { return audio_dei_output(i); }
AUDIO_VOICE(0)
AUDIO_VOICE(1)
AUDIO_VOICE(2)
AUDIO_VOICE(3)

#else /* VOLVELLE_NO_AUDIO: weak stubs; the audio-live instance's strong
   definitions win at link, so a prefixed second instance never clashes. */

__attribute__((weak)) unsigned
uxn_audio_render(Sint16 *samples, unsigned frames, unsigned rate)
{
	(void)samples; (void)frames; (void)rate;
	return 0;
}
__attribute__((weak)) unsigned
uxn_audio_used(void)
{
	return 0;
}
__attribute__((weak)) void
uxn_cli_audio(void)
{
}

#endif /* VOLVELLE_NO_AUDIO */

/* clang-format on */

/*
@|Controller -------------------------------------------------------- */

void
controller_down(Uint8 mask)
{
	if(mask) {
		dev[0x82] |= mask;
		if(controller_vector)
			uxn_eval(controller_vector);
	}
}

void
controller_up(Uint8 mask)
{
	if(mask) {
		dev[0x82] &= (~mask);
		if(controller_vector)
			uxn_eval(controller_vector);
	}
}

void
controller_key(Uint8 key)
{
	if(key) {
		dev[0x83] = key;
		if(controller_vector)
			uxn_eval(controller_vector);
		dev[0x83] = 0;
	}
}

void
controller_deo_vector(void)
{
	controller_vector = peek2(&dev[0x80]);
}

/*
@|Mouse ------------------------------------------------------------- */

void
mouse_down(Uint8 mask)
{
	dev[0x96] |= mask;
	if(mouse_vector)
		uxn_eval(mouse_vector);
}

void
mouse_up(Uint8 mask)
{
	dev[0x96] &= (~mask);
	if(mouse_vector)
		uxn_eval(mouse_vector);
}

void
mouse_pos(Uint16 x, Uint16 y)
{
	dev[0x92] = x >> 8, dev[0x93] = x;
	dev[0x94] = y >> 8, dev[0x95] = y;
	if(mouse_vector)
		uxn_eval(mouse_vector);
}

void
mouse_scroll(Uint16 x, Uint16 y)
{
	dev[0x9a] = x >> 8, dev[0x9b] = x;
	dev[0x9c] = -y >> 8, dev[0x9d] = -y;
	if(mouse_vector)
		uxn_eval(mouse_vector);
	dev[0x9a] = 0, dev[0x9b] = 0;
	dev[0x9c] = 0, dev[0x9d] = 0;
}

void
mouse_deo_vector(void)
{
	mouse_vector = peek2(&dev[0x90]);
}

/*
@|File -------------------------------------------------------------- */

#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <string.h>

typedef struct {
	union {
		FILE *f;
		DIR *dir;
	} h;
	char *filepath;
	char *alloc; /* heap path composed with the instance root */
	char *rel; /* the ROM-relative path (context §3.2 capture subject) */
	int synth; /* routed to the synthetic namespace (factotum/) */
	int rejected; /* sandbox rejection: every op behaves as missing (§2.1) */
	int hidden; /* host-owned prefix: missing semantics everywhere (SD8) */
	int ro; /* read-only prefix: reads serve, writes fail (§2.2) */
	enum { IDLE,
		FILE_READ,
		FILE_WRITE,
		DIR_READ,
		DIR_WRITE } state;
} UxnFile;

/* The context-engine capture hook (context.md §3.2): every File-device
   read of >0 bytes and every write fires it with the ROM-relative path.
   The engine applies the exclusion list, blacklist, and dwell filter —
   the hook itself is unconditional. Per-instance; NULL = off. */
static void (*file_capture_fn)(void *ud, const char *path, int is_write, long bytes, int existed);
static void *file_capture_ud;

void
core_set_capture(void (*fn)(void *ud, const char *path, int is_write, long bytes, int existed), void *ud)
{
	file_capture_fn = fn;
	file_capture_ud = ud;
}

static UxnFile ufs[2];
static char *file_root; /* this instance's working root (NULL = the cwd) */
static char *file_root_real; /* realpath(file_root), computed once */

/* The sandbox (SPEC.md §2.1): the ROM names paths relative to its
   working root; a `..` component or an absolute name rejects the path,
   and the resolved target must remain inside the root or a granted
   mount (the sys/ view). A rejected path behaves exactly like a
   missing one — stat fills `!`, reads and writes return 0. */
#define FILE_MAX_NAME 256
#define FILE_GRANTS_MAX 8
static char *file_grants[FILE_GRANTS_MAX]; /* realpath'd allowed roots */
static int file_grants_n;

/* Host-owned prefixes (SPEC.md §2.2, SD8): hidden prefixes behave as
   missing paths in every operation INCLUDING listings — never indexed,
   never observable; read-only prefixes serve reads and reject writes. */
#define FILE_PREFIX_MAX 8
static char *file_hidden[FILE_PREFIX_MAX];
static int file_hidden_n;
static char *file_ro[FILE_PREFIX_MAX];
static int file_ro_n;

static int
file_prefix_match(char **list, int n, const char *path)
{
	for(int i = 0; i < n; i++) {
		size_t pl = strlen(list[i]);
		if(!strncmp(path, list[i], pl) && (path[pl] == 0 || path[pl] == '/'))
			return 1;
	}
	return 0;
}

void
core_hide_prefix(const char *prefix)
{
	if(!prefix || file_hidden_n >= FILE_PREFIX_MAX) return;
	for(int i = 0; i < file_hidden_n; i++)
		if(!strcmp(file_hidden[i], prefix)) return;
	file_hidden[file_hidden_n] = malloc(strlen(prefix) + 1);
	if(!file_hidden[file_hidden_n]) return;
	strcpy(file_hidden[file_hidden_n], prefix);
	file_hidden_n++;
}

void
core_ro_prefix(const char *prefix)
{
	if(!prefix || file_ro_n >= FILE_PREFIX_MAX) return;
	for(int i = 0; i < file_ro_n; i++)
		if(!strcmp(file_ro[i], prefix)) return;
	file_ro[file_ro_n] = malloc(strlen(prefix) + 1);
	if(!file_ro[file_ro_n]) return;
	strcpy(file_ro[file_ro_n], prefix);
	file_ro_n++;
}

void
core_add_grant_root(const char *path)
{
	char resolved[4096];
	if(!path || file_grants_n >= FILE_GRANTS_MAX) return;
	if(!realpath(path, resolved)) return;
	for(int i = 0; i < file_grants_n; i++)
		if(!strcmp(file_grants[i], resolved)) return;
	file_grants[file_grants_n] = malloc(strlen(resolved) + 1);
	if(!file_grants[file_grants_n]) return;
	strcpy(file_grants[file_grants_n], resolved);
	file_grants_n++;
}

static int
path_has_dotdot(const char *p)
{
	const char *s = p;
	while(*s) {
		if(s[0] == '.' && s[1] == '.' && (s == p || s[-1] == '/') && (s[2] == '/' || !s[2]))
			return 1;
		s++;
	}
	return 0;
}

/* Is `resolved` inside any allowed root? Exact-root equality passes. */
static int
path_inside_allowed(const char *resolved)
{
	size_t n = strlen(resolved);
	const char *roots[FILE_GRANTS_MAX + 1];
	int rn = 0;
	if(file_root_real) roots[rn++] = file_root_real;
	for(int i = 0; i < file_grants_n && rn < FILE_GRANTS_MAX + 1; i++)
		roots[rn++] = file_grants[i];
	if(!rn) return 1; /* no root bound: nothing to contain (bare runner) */
	for(int i = 0; i < rn; i++) {
		size_t rl = strlen(roots[i]);
		if(n == rl && !strncmp(resolved, roots[i], rl)) return 1;
		if(n > rl && !strncmp(resolved, roots[i], rl) && resolved[rl] == '/') return 1;
	}
	return 0;
}

/* Resolved-path containment for a target that may not exist yet
 * (creation): realpath the longest existing ancestor and require it
 * inside an allowed root; the non-existent remainder was already
 * lexically checked (no `..`). When nothing on the path exists, the
 * root itself is the containment base. Returns 1 when usable. */
static int
file_contained(const char *joined)
{
	char resolved[4096];
	char scratch[4096];
	if(realpath(joined, resolved)) return path_inside_allowed(resolved);
	size_t jl = strlen(joined);
	if(jl >= sizeof scratch) return 0;
	memcpy(scratch, joined, jl + 1);
	while(*scratch) {
		char *slash = strrchr(scratch, '/');
		if(!slash) break;
		*slash = 0;
		if(realpath(scratch, resolved)) return path_inside_allowed(resolved);
	}
	const char *base = file_root ? file_root : ".";
	return realpath(base, resolved) ? path_inside_allowed(resolved) : 0;
}

/* Synthetic namespace routing (factotum-like.md §3): registered by the
   host; file paths under the prefix route to it. The prefix is fixed —
   ROMs discover factotum/ at that name (app.md §7.5). */
static const UxnSynthetic *file_syn;
static const char file_syn_prefix[] = "factotum/";

void
core_set_synthetic_fs(const UxnSynthetic *syn)
{
	file_syn = syn;
}

/* Per-instance File device root (app.md §5.1: every ROM sees only its own
   working root). Relative paths resolve against it; absolute paths pass
   through. Call before the ROM boots. */
void
core_set_file_root(const char *root)
{
	char *copy;
	char resolved[4096];
	/* a new working root starts a fresh grant set (the old mounts do
	   not carry over) */
	for(int i = 0; i < file_grants_n; i++) free(file_grants[i]);
	file_grants_n = 0;
	if(file_root_real) {
		free(file_root_real);
		file_root_real = NULL;
	}
	if(!root) {
		if(realpath(".", resolved)) {
			file_root_real = malloc(strlen(resolved) + 1);
			if(file_root_real) strcpy(file_root_real, resolved);
		}
		file_root = NULL;
		return;
	}
	copy = malloc(strlen(root) + 1);
	if(!copy) return;
	strcpy(copy, root);
	file_root = copy;
	if(realpath(root, resolved)) {
		file_root_real = malloc(strlen(resolved) + 1);
		if(file_root_real) strcpy(file_root_real, resolved);
	}
}

static inline unsigned int
put_text(Uint8 *dest, unsigned int *length, const char *text)
{
	Uint8 *anchor = dest;
	while(*text && *length) {
		*dest = *text++, dest++;
		*length = *length - 1;
	}
	*dest = 0;
	return dest - anchor;
}

static inline unsigned int
put_size(Uint8 *dest, unsigned int *length, unsigned int len, unsigned int size)
{
	unsigned int i;
	for(i = 0, dest += len; i < len && *length; i++) {
		*(--dest) = "0123456789abcdef"[(Uint8)(size & 0xf)];
		size >>= 4;
		*length = *length - 1;
	}
	return len;
}

static unsigned int
put_fill(Uint8 *dest, unsigned int *length, unsigned int len, char c)
{
	unsigned int i;
	for(i = 0; i < len && *length; i++) {
		*dest++ = c;
		*length = *length - 1;
	}
	return len;
}

static unsigned int
put_stat(Uint8 *dest, unsigned int *length, unsigned int len, unsigned int size, unsigned int err, unsigned int dir)
{
	unsigned int max = 1 << (len << 2);
	if(dir)
		return put_fill(dest, length, len, '-');
	else if(err)
		return put_fill(dest, length, len, '!');
	else if(size < max)
		return put_size(dest, length, len, size);
	return put_fill(dest, length, len, '?');
}

static unsigned int
put_statfile(Uint8 *dest, unsigned int *length, char *pathbuf, unsigned int prefix_len, unsigned int cap, const char *basename)
{
	unsigned int err, dir;
	struct stat st;
	Uint8 *anchor = dest;
	char *p = pathbuf + prefix_len, *end = pathbuf + cap - 1;
	const char *b = basename;
	while(*b && p < end)
		*p++ = *b++;
	*p = 0;
	err = stat(pathbuf, &st);
	dir = !err && S_ISDIR(st.st_mode);
	dest += put_stat(dest, length, 4, err ? 0 : st.st_size, err, dir);
	dest += put_text(dest, length, "\t");
	dest += put_text(dest, length, basename);
	dest += put_text(dest, length, dir ? "/\n" : "\n");
	return dest - anchor;
}

static unsigned int
put_fdir(Uint8 *dest, unsigned int *length, const char *filepath, const char *relbase, DIR *dir)
{
	static char pathbuf[0x200];
	Uint8 *p = dest, *end = dest + *length - 1;
	struct dirent *de;
	unsigned int prefix_len = 0;
	char c = '/';
	const char *fp = filepath;
	while(*fp && prefix_len < sizeof pathbuf - 1)
		c = *fp++, pathbuf[prefix_len++] = c;
	if(c != '/' && prefix_len < sizeof pathbuf - 1)
		pathbuf[prefix_len++] = '/';
	while((de = readdir(dir)) && p < end) {
		const char *name = de->d_name;
		if(name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2])))
			continue;
		/* hidden prefixes never appear in listings (SD8): test the
		   ROM-relative joined name against the host-owned set */
		if(relbase) {
			static char entry[0x200];
			size_t bl = strlen(relbase), nl = strlen(name);
			if(bl + 1 + nl + 1 < sizeof entry) {
				memcpy(entry, relbase, bl);
				if(bl && relbase[bl - 1] != '/') entry[bl++] = '/';
				memcpy(entry + bl, name, nl + 1);
				if(file_prefix_match(file_hidden, file_hidden_n, entry))
					continue;
			}
		}
		p += put_statfile(p, length, pathbuf, prefix_len, sizeof pathbuf, name);
	}
	*p = 0;
	return p - dest;
}

static unsigned int
is_dir_path(const char *p)
{
	const char *end = p;
	while(*end) end++;
	return end > p && end[-1] == '/';
}

static unsigned int
is_dir_real(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static unsigned int
file_write_dir(const char *p)
{
	static char buf[0x200];
	char *s = buf, *end = buf + sizeof buf - 1;
	unsigned int ok = 1;
	while(*p && ok && s < end) {
		*s++ = *p;
		if(*p++ == '/') {
			s[-1] = '\0';
			ok = is_dir_real(buf) || mkdir(buf, 0755) == 0;
			s[-1] = '/';
		}
	}
	return ok && !*p;
}

static void
file_reset(unsigned int id)
{
	switch(ufs[id].state) {
	case FILE_READ:
	case FILE_WRITE: fclose(ufs[id].h.f); break;
	case DIR_READ: closedir(ufs[id].h.dir); break;
	default: break;
	}
	/* the alloc is freed by the next file_init — file_reset may run
	   between the name write and the fopen, and the filepath still
	   points at the composed path */
	ufs[id].state = IDLE;
}

static unsigned int
file_open(unsigned int id, unsigned int want_write, Uint8 flags)
{
	UxnFile *u = &ufs[id];
	struct stat st;
	if(u->rejected) return 0;
	if(u->synth) {
		/* synthetic namespace: the service decides liveness */
		unsigned int size;
		int dir;
		if(!file_syn) return 0;
		if(want_write) {
			u->state = IDLE; /* writes go straight through on the next call */
			return 1;
		}
		if(file_syn->stat(file_syn->ctx, u->filepath, &size, &dir) != 0)
			return 0;
		u->state = IDLE;
		return 1;
	}
	if(want_write) {
		if(u->state == FILE_WRITE || u->state == DIR_WRITE)
			return 1;
		file_reset(id);
		file_write_dir(u->filepath);
		if(is_dir_path(u->filepath)) {
			u->state = is_dir_real(u->filepath) ? DIR_WRITE : IDLE;
		} else {
			u->h.f = fopen(u->filepath, (flags & 0x01) ? "ab" : "wb");
			if(getenv("VOLVELLE_DEBUG"))
				fprintf(stderr, "[file_open] fopen(%s) = %p\n", u->filepath, (void *)u->h.f);
			if(u->h.f)
				u->state = FILE_WRITE;
		}
	} else {
		if(u->state == FILE_READ || u->state == DIR_READ)
			return 1;
		file_reset(id);
		if(stat(u->filepath, &st) == 0 && S_ISDIR(st.st_mode)) {
			if((u->h.dir = opendir(u->filepath)))
				u->state = DIR_READ;
		} else if((u->h.f = fopen(u->filepath, "rb"))) {
			u->state = FILE_READ;
		}
	}
	return u->state != IDLE;
}

/* The ROM-visible path: the alloc for composed roots, the ram text
   otherwise. For synthetic paths this is the relative factotum/ tail. */
static const char *
file_rom_path(unsigned int id)
{
	return ufs[id].alloc ? ufs[id].alloc : (ufs[id].filepath ? ufs[id].filepath : "");
}

static int
file_path_is_synth(const char *rom_path)
{
	const char *a = file_syn_prefix, *b = rom_path;
	while(*a)
		if(*a++ != *b++) return 0;
	return 1;
}

static unsigned int
file_init(unsigned int id, Uint16 addr)
{
	file_reset(id);
	/* relative paths resolve against the instance root (app.md §5.1) */
	if(ufs[id].alloc) {
		free(ufs[id].alloc);
		ufs[id].alloc = NULL;
	}
	if(ufs[id].rel) {
		free(ufs[id].rel);
		ufs[id].rel = NULL;
	}
	/* keep the ROM-relative path: the capture subject is the path the
	   ROM wrote, never the host-resolved one (context.md §3.2) */
	{
		size_t rl = strlen((char *)&ram[addr]);
		ufs[id].rel = malloc(rl + 1);
		if(ufs[id].rel) memcpy(ufs[id].rel, &ram[addr], rl + 1);
	}
	if(file_syn && ram[addr] != '/' && file_path_is_synth((char *)&ram[addr])) {
		/* synthetic namespace: keep the relative path verbatim; the
		   service owns all semantics beyond the prefix */
		size_t nl = strlen((char *)&ram[addr]);
		ufs[id].alloc = malloc(nl + 1);
		if(ufs[id].alloc) {
			memcpy(ufs[id].alloc, &ram[addr], nl + 1);
			ufs[id].filepath = ufs[id].alloc;
			ufs[id].synth = 1;
		}
		return 0;
	}
	ufs[id].synth = 0;
	/* the sandbox (§2.1): relative names only, no `..` component, the
	   joined path under MAX_NAME — a rejection behaves exactly like a
	   missing path everywhere */
	if(ram[addr] == '/' || path_has_dotdot((char *)&ram[addr])) {
		ufs[id].rejected = 1;
		return 0;
	}
	ufs[id].rejected = 0;
	ufs[id].hidden = file_prefix_match(file_hidden, file_hidden_n, (char *)&ram[addr]);
	ufs[id].ro = file_prefix_match(file_ro, file_ro_n, (char *)&ram[addr]);
	if(file_root && ram[addr] != '/') {
		size_t rl = strlen(file_root), nl = strlen((char *)&ram[addr]);
		if(rl + 1 + nl + 1 > FILE_MAX_NAME) { /* §2.1: MAX_NAME, NUL included */
			ufs[id].rejected = 1;
			return 0;
		}
		ufs[id].alloc = malloc(rl + 1 + nl + 1);
		if(ufs[id].alloc) {
			memcpy(ufs[id].alloc, file_root, rl);
			ufs[id].alloc[rl] = '/';
			memcpy(ufs[id].alloc + rl + 1, &ram[addr], nl + 1);
			ufs[id].filepath = ufs[id].alloc;
		} else
			ufs[id].filepath = (char *)&ram[addr];
	} else {
		/* no root: the name itself is the joined path — MAX_NAME still
		   applies (§2.1: the joined path stays under 256 with NUL) */
		if(ram[addr] != '/' && strlen((char *)&ram[addr]) + 1 > FILE_MAX_NAME) {
			ufs[id].rejected = 1;
			return 0;
		}
		ufs[id].filepath = (char *)&ram[addr];
	}
	/* resolved-path containment (SD37): the target must resolve inside
	   the working root or a granted mount; checked immediately before
	   use (file_open) — the check-and-use upgrade to openat is recorded */
	if(!file_contained(ufs[id].filepath)) {
		ufs[id].rejected = 1;
		return 0;
	}
	return 0;
}

static unsigned int
file_read(unsigned int id, Uint16 addr, unsigned int len)
{
	void *dest = &ram[addr];
	unsigned int n, length = len;
	if(ufs[id].filepath == 0 || ufs[id].rejected || ufs[id].hidden)
		return 0;
	if(ufs[id].synth) {
		if(!file_syn) return 0;
		return file_syn->read(file_syn->ctx, ufs[id].filepath, (Uint8 *)dest, len);
	}
	if(addr + len > 0x10000)
		length = 0x10000 - addr;
	if(!file_open(id, 0, 0))
		return 0;
	if(ufs[id].state == FILE_READ)
		n = fread(dest, 1, length, ufs[id].h.f);
	else
		n = put_fdir(dest, &length, ufs[id].filepath, ufs[id].rel, ufs[id].h.dir);
	if(len > 0 && n == 0) file_reset(id);
	/* a content read of >0 bytes is an Access (§3.2) */
	if(n > 0 && file_capture_fn && ufs[id].rel)
		file_capture_fn(file_capture_ud, ufs[id].rel, 0, (long)n, 1);
	return n;
}

static unsigned int
file_write(unsigned int id, Uint16 addr, unsigned int len, Uint8 flags)
{
	int existed;
	if(ufs[id].filepath == 0 || ufs[id].rejected || ufs[id].hidden || ufs[id].ro)
		return 0;
	if(ufs[id].synth) {
		if(!file_syn) return 0;
		return file_syn->write(file_syn->ctx, ufs[id].filepath, &ram[addr], len, flags);
	}
	if(addr + len > 0x10000)
		len = 0x10000 - addr;
	{
		struct stat st;
		existed = stat(ufs[id].filepath, &st) == 0;
	}
	if(!file_open(id, 1, flags))
		return 0;
	if(ufs[id].state == FILE_WRITE) {
		unsigned int ret = fwrite(&ram[addr], 1, len, ufs[id].h.f);
		/* a write is a Modify, or a Create when the file did not exist */
		if(ret > 0 && file_capture_fn && ufs[id].rel)
			file_capture_fn(file_capture_ud, ufs[id].rel, 1, (long)ret, existed);
		return (ret > 0 && fflush(ufs[id].h.f) != 0) ? 0 : ret;
	}
	return is_dir_real(ufs[id].filepath);
}

static unsigned int
file_stat(unsigned int id, Uint16 addr, unsigned int len)
{
	unsigned int err, dir;
	unsigned int length = len;
	struct stat st;
	if(ufs[id].filepath == 0) return 0;
	if(ufs[id].rejected || ufs[id].hidden) /* missing semantics: the `!` fill */
		return put_stat(&ram[addr], &length, len, 0, 1, 0);
	if(ufs[id].synth) {
		unsigned int size;
		if(!file_syn) return 0;
		length = len;
		if(file_syn->stat(file_syn->ctx, ufs[id].filepath, &size, &dir) != 0)
			return put_stat(&ram[addr], &length, len, 0, 1, 0);
		if(dir) return put_stat(&ram[addr], &length, len, 0, 0, 1);
		return put_stat(&ram[addr], &length, len, size, 0, 0);
	}
	err = stat(ufs[id].filepath, &st);
	dir = !err && S_ISDIR(st.st_mode);
	return put_stat(&ram[addr], &length, len, err ? 0 : st.st_size, err, dir);
}

static unsigned int
file_delete(unsigned int id)
{
	if(ufs[id].filepath == 0 || ufs[id].rejected || ufs[id].hidden)
		return 0;
	if(ufs[id].synth) {
		if(!file_syn) return 0;
		return file_syn->remove ? file_syn->remove(file_syn->ctx, ufs[id].filepath) : 0;
	}
	return !unlink(ufs[id].filepath);
}

/* clang-format off */

static const char *filea_name_of(unsigned int id) { return ufs[id].alloc ? ufs[id].alloc : (ufs[id].filepath ? ufs[id].filepath : "(none)"); }
static void filea_deo_stat(void) {
	if(getenv("VOLVELLE_FILE_TRACE")) fprintf(stderr, "[file] stat len=%u path=\"%s\"\n", rL1, filea_name_of(0));
	poke2(&dev[0xa2], file_stat(0, peek2(&dev[0xa4]), rL1)); }
static void filea_deo_delete(void) { poke2(&dev[0xa2], file_delete(0)); }
static void filea_deo_name(void) {
	poke2(&dev[0xa2], file_init(0, peek2(&dev[0xa8])));
	if(getenv("VOLVELLE_FILE_TRACE")) fprintf(stderr, "[file] name success=%04x\n", (dev[0xa2] << 8) | dev[0xa3]); }
static void filea_deo_length(void) { rL1 = peek2(&dev[0xaa]); }
static void filea_deo_read(void) { poke2(&dev[0xa2], file_read(0, peek2(&dev[0xac]), rL1)); }
static void filea_deo_write(void) { poke2(&dev[0xa2], file_write(0, peek2(&dev[0xae]), rL1, dev[0xa7])); }
static void fileb_deo_stat(void) { poke2(&dev[0xb2], file_stat(1, peek2(&dev[0xb4]), rL2)); }
static void fileb_deo_delete(void) { poke2(&dev[0xb2], file_delete(1)); }
static void fileb_deo_name(void) { poke2(&dev[0xb2], file_init(1, peek2(&dev[0xb8]))); }
static void fileb_deo_length(void) { rL2 = peek2(&dev[0xba]); }
static void fileb_deo_read(void) { poke2(&dev[0xb2], file_read(1, peek2(&dev[0xbc]), rL2)); }
static void fileb_deo_write(void) { poke2(&dev[0xb2], file_write(1, peek2(&dev[0xbe]), rL2, dev[0xb7])); }

/* clang-format on */

/*
@|Datetime ---------------------------------------------------------- */

#include <time.h>

time_t datetime_seconds;
struct tm *datetime_t, datetime_zt = {0};

void
datetime_update(void)
{
	datetime_seconds = time(NULL);
	datetime_t = localtime(&datetime_seconds);
	if(datetime_t == NULL)
		datetime_t = &datetime_zt;
}

/* clang-format off */

static Uint8 datetime_dei_y(void) {
	datetime_update();
	const int v = (datetime_t->tm_year + 1900);
	dev[0xc1] = v;
	return v >> 8; }
static Uint8 datetime_dei_mon(void) { datetime_update(); return datetime_t->tm_mon; }
static Uint8 datetime_dei_day(void) { datetime_update(); return datetime_t->tm_mday; }
static Uint8 datetime_dei_hou(void) { datetime_update(); return datetime_t->tm_hour; }
static Uint8 datetime_dei_min(void) { datetime_update(); return datetime_t->tm_min; }
static Uint8 datetime_dei_sec(void) { datetime_update(); return datetime_t->tm_sec; }
static Uint8 datetime_dei_wday(void) { datetime_update(); return datetime_t->tm_wday; }
static Uint8 datetime_dei_yday(void) {
	datetime_update();
	const int v = datetime_t->tm_yday;
	dev[0xc9] = v;
	return v >> 8; }
static Uint8 datetime_dei_dst(void) { datetime_update(); return datetime_t->tm_isdst; }

/* clang-format on */

/*
@|Core -------------------------------------------------------------- */

static const dei_handler dei_handlers[256] = {
	[0x04] = system_dei_wst,
	[0x05] = system_dei_rst,
	[0x15] = console_dei_live,
	[0x16] = console_dei_code,
	[0x28] = screen_dei_rx,
	[0x2a] = screen_dei_ry,
	[0x2c] = screen_dei_ra,
#ifndef VOLVELLE_NO_AUDIO
	[0x34] = audio0_dei_output,
	[0x44] = audio1_dei_output,
	[0x54] = audio2_dei_output,
	[0x64] = audio3_dei_output,
	[0x32] = audio0_dei_position, [0x42] = audio1_dei_position,
	[0x52] = audio2_dei_position, [0x62] = audio3_dei_position,
#endif
	[0xc0] = datetime_dei_y,
	[0xc2] = datetime_dei_mon,
	[0xc3] = datetime_dei_day,
	[0xc4] = datetime_dei_hou,
	[0xc5] = datetime_dei_min,
	[0xc6] = datetime_dei_sec,
	[0xc7] = datetime_dei_wday,
	[0xc8] = datetime_dei_yday,
	[0xca] = datetime_dei_dst};

static const deo_handler deo_handlers[256] = {
	[0x03] = system_deo_expansion,
	[0x04] = system_deo_wst,
	[0x05] = system_deo_rst,
	[0x07] = system_deo_meta, /* DEO2 to port 0x06 dispatches to the high byte */
	[0x09] = system_deo_colorize,
	[0x0b] = system_deo_colorize,
	[0x0d] = system_deo_colorize,
	[0x0e] = system_deo_print,
	[0x11] = console_deo_vector,
	[0x18] = console_deo_stdout,
	[0x19] = console_deo_stderr,
	[0x1f] = console_deo_exec,
	[0x21] = screen_deo_vector,
	[0x23] = screen_deo_width,
	[0x25] = screen_deo_height,
	[0x26] = screen_deo_auto,
	[0x29] = screen_deo_x,
	[0x2b] = screen_deo_y,
	[0x2d] = screen_deo_addr,
	[0x2e] = screen_deo_pixel,
	[0x2f] = screen_deo_sprite,
#ifndef VOLVELLE_NO_AUDIO
	[0x32] = audio0_deo_position, [0x33] = audio0_deo_position,
	[0x42] = audio1_deo_position, [0x43] = audio1_deo_position,
	[0x52] = audio2_deo_position, [0x53] = audio2_deo_position,
	[0x62] = audio3_deo_position, [0x63] = audio3_deo_position,
	[0x3f] = audio0_deo_pitch, [0x4f] = audio1_deo_pitch,
	[0x5f] = audio2_deo_pitch, [0x6f] = audio3_deo_pitch,
#endif
	[0x81] = controller_deo_vector,
	[0x91] = mouse_deo_vector,
	[0xa5] = filea_deo_stat,
	[0xa6] = filea_deo_delete,
	[0xa9] = filea_deo_name,
	[0xab] = filea_deo_length,
	[0xad] = filea_deo_read,
	[0xaf] = filea_deo_write,
	[0xb5] = fileb_deo_stat,
	[0xb6] = fileb_deo_delete,
	[0xb9] = fileb_deo_name,
	[0xbb] = fileb_deo_length,
	[0xbd] = fileb_deo_read,
	[0xbf] = fileb_deo_write};

static inline Uint8
emu_dei(const Uint8 port)
{
	dei_handler h = dei_handlers[port];
	if(h) return h();
	if(core_ext_dei) return core_ext_dei(port);
	return dev[port];
}


static inline void
emu_deo(const Uint8 port, const Uint8 value)
{
	if(getenv("VOLVELLE_TRACE_DEO") && port <= 0x30)
		fprintf(stderr, "[deo] port=%02x value=%02x\n", port, value);
	deo_handler h = deo_handlers[port];
	dev[port] = value;
	if(h) h();
	if(core_ext_deo) core_ext_deo(port, value);
}

/* Exported device dispatch for the platform and the test harness: the
 * same table the interpreter uses, without running the VM. */
__attribute__((weak)) Uint8
core_dei(Uint8 port)
{
	return emu_dei(port);
}

__attribute__((weak)) void
core_deo(Uint8 port, Uint8 value)
{
	emu_deo(port, value);
}

/* clang-format off */

/*
@|Uxn --------------------------------------------------------------- */

#define Lb(o)       stk[r][(Uint8)(_ptr[r]-o)]
#define Lx(m,o,o2)  m ? Lb(o2) << 8 | Lb(o2+1) : Lb(o)
#define Pb(s,v)     stk[s][_ptr[s]++] = v;
#define Px(m,s,v)   if(m) {const int t=(v);Pb(s,t>>8) Pb(s,t)} else Pb(s,v)
#define Lda(m,u,o)  Pb(r,_ram[o]) if(m) Pb(r,_ram[(u)(o+1)])
#define Sta(u,o,v)  if(d) _ram[o]=v>>8, _ram[(u)(o+1)]=v; else _ram[o]=v;
#define MUTE        (void)x;(void)y;(void)z;(void)r;(void)d;

#define OP(opc,X,Y,Z,k1,k2,P) \
	case opc|0x00: { const int d=0,r=0,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x20: { const int d=1,r=0,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x40: { const int d=0,r=1,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x60: { const int d=1,r=1,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x80: { const int d=0,r=0,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xa0: { const int d=1,r=0,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xc0: { const int d=0,r=1,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xe0: { const int d=1,r=1,x=X,y=Y,z=Z; P MUTE } break;

unsigned int
uxn_eval(Uint16 vector)
{
	Uint16 pc = vector;
	Uint8 *const _ram = ram, _ptr[2] = {ptr[0], ptr[1]};
	for(;;)
	switch(_ram[pc++]) {
	/* BRK */ case 0x00: ptr[0] = _ptr[0], ptr[1] = _ptr[1]; return 1;
	/* JCI */ case 0x20: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2; if(stk[0][--_ptr[0]]) pc+=a; } break;
	/* JMI */ case 0x40: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2+a; } break;
	/* JSI */ case 0x60: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2; Px(1,1,pc); pc+=a; } break;
	/* LIT */ case 0x80: { const Uint8 r=0; Lda(0,Uint16,pc); pc+=1; } break;
	/* LI2 */ case 0xa0: { const Uint8 r=0; Lda(1,Uint16,pc); pc+=2; } break;
	/* LIr */ case 0xc0: { const Uint8 r=1; Lda(0,Uint16,pc); pc+=1; } break;
	/* L2r */ case 0xe0: { const Uint8 r=1; Lda(1,Uint16,pc); pc+=2; } break;
	/* INC */ OP(0x01, Lx(d,1,2), 0,         0,1,2, Px(d,r,x+1))
	/* POP */ OP(0x02, 0,         0,         0,1,2, {})
	/* NIP */ OP(0x03, Lx(d,1,2), 0,         0,2,4, Px(d,r,x))
	/* SWP */ OP(0x04, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,x) Px(d,r,y))
	/* ROT */ OP(0x05, Lx(d,1,2), Lx(d,2,4), Lx(d,3,6),3,6, Px(d,r,y) Px(d,r,x) Px(d,r,z))
	/* DUP */ OP(0x06, Lx(d,1,2), 0,         0,1,2, Px(d,r,x) Px(d,r,x))
	/* OVR */ OP(0x07, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y) Px(d,r,x) Px(d,r,y))
	/* EQU */ OP(0x08, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,x==y))
	/* NEQ */ OP(0x09, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y!=x))
	/* GTH */ OP(0x0a, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y>x))
	/* LTH */ OP(0x0b, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y<x))
	/* JMP */ OP(0x0c, Lx(d,1,2), 0,         0,1,2, pc=d?x:pc+(Sint8)x;)
	/* JCN */ OP(0x0d, Lx(d,1,2), Lb((d+2)), 0,2,3, if(y) pc=d?x:pc+(Sint8)x;)
	/* JSR */ OP(0x0e, Lx(d,1,2), 0,         0,1,2, Px(1,!r,pc) pc=d?x:pc+(Sint8)x;)
	/* STH */ OP(0x0f, Lx(d,1,2), 0,         0,1,2, Px(d,!r,x))
	/* LDZ */ OP(0x10, Lx(0,1,1), 0,         0,1,1, Lda(d,Uint8,x))
	/* STZ */ OP(0x11, Lx(0,1,1), Lx(d,2,3), 0,2,3, Sta(Uint8,x,y))
	/* LDR */ OP(0x12, Lx(0,1,1), 0,         0,1,1, Uint16 t=pc+(Sint8)x; Lda(d,Uint16,t))
	/* STR */ OP(0x13, Lx(0,1,1), Lx(d,2,3), 0,2,3, Uint16 t=pc+(Sint8)x; Sta(Uint16,t,y))
	/* LDA */ OP(0x14, Lx(1,2,2), 0,         0,2,2, Lda(d,Uint16,x))
	/* STA */ OP(0x15, Lx(1,2,2), Lx(d,3,4), 0,3,4, Sta(Uint16,x,y))
	/* DEI */ OP(0x16, Lx(0,1,1), 0,         0,1,1, core_live_ptr[0] = _ptr[0]; core_live_ptr[1] = _ptr[1]; Pb(r,emu_dei(x)) if(d) Pb(r,dev[(x+d)&0xff]))
	/* DEO */ OP(0x17, Lx(0,1,1), Lx(d,2,3), 0,2,3, if(d) dev[x]=y>>8; core_live_ptr[0] = _ptr[0]; core_live_ptr[1] = _ptr[1]; emu_deo(x+d,y);)
	/* ADD */ OP(0x18, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y+x))
	/* SUB */ OP(0x19, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y-x))
	/* MUL */ OP(0x1a, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y*x))
	/* DIV */ OP(0x1b, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,x?y/x:0))
	/* AND */ OP(0x1c, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y&x))
	/* ORA */ OP(0x1d, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y|x))
	/* EOR */ OP(0x1e, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y^x))
	/* SFT */ OP(0x1f, Lx(0,1,1), Lx(d,2,3), 0,2,3, Px(d,r,(y>>(x&0xf))<<(x>>4)))
	}
	return 0;
}

/* clang-format on */
