/* SPDX-License-Identifier: EUPL-1.2 */
/* host_core — the platform-neutral VM lifecycle and service cadence.
 * See host_core.h. Everything here is POSIX + the portable core; the
 * shell registers pixel/OS hooks and drives the tick. */
#include "host_core.h"

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>

#include "core/uxn2_core.h"
#include "sys_tree.h"
#include "policy.h"
#include "context.h"
#include "notify.h"
#include "factotum.h"
#include "rom_meta.h"
#include "host_graph.h"
#include "rns_host.h"
#include "rns_node.h"

void host_core_dbglog(const char *fmt, ...);
#define dbglog host_core_dbglog

static const struct HostCorePlatform *plat;
static int64_t now_ms(void);
static void boot_vm2(const char *rom_path, const char *ctx);
static int resolve_app(const char *id, char *out, size_t cap);
static void set_ctx_from_rom(const char *rom);
static void context_mount_for(const char *ctx, const char *workdir);
static const char *hc_launcher_path = "build/launcher.rom";
static const char *hc_apps_dir = "build/apps";
static int hc_shell_mode;
static int hc_restarts_limit = -1, hc_restarts_done;
static const char *hc_standalone_rom; /* the direct-ROM run's path: restart-on-halt re-derives its ctx (single-ROM passes no argv) */
static int argstart, g_argc;
static char **g_argv;
static int stdin_done;
static int stdin_seen; /* any stdin bytes read this run */
static int args_ended; /* deliver_args ran to its terminating END */
static int in_launcher = 1;
static char ctx_id[16];
static int rns_alive;
static int vm2_ram;
static void *g_factotum; /* the Factotum service, re-created per boot */
static int attention_frames;

void
host_core_set_platform(const struct HostCorePlatform *hooks) { plat = hooks; }

void
host_core_configure(const char *launcher_path, const char *apps_dir, int shell_mode)
{
	if(launcher_path) hc_launcher_path = launcher_path;
	if(apps_dir) hc_apps_dir = apps_dir;
	hc_shell_mode = shell_mode;
}

void
host_core_set_args(int a, int argc, char **argv) { argstart = a, g_argc = argc, g_argv = argv; }

void
host_core_set_restarts(int limit) { hc_restarts_limit = limit; }

void
host_core_set_rns_alive(int alive) { rns_alive = alive; }

const char *
host_core_ctx(void) { return ctx_id; }

int
host_core_shell_mode(void) { return hc_shell_mode; }

int
host_core_attention(void) { return attention_frames; }



/* --- Console transport fulfillment (launcher.md §1.4) --------------------- */

/* BSD-socket byte streams for `nc <host> <port>` requests. The core
   calls exec; this vtable owns the sockets and the main loop pumps
   readiness + inbound bytes into the console vector. Allowlist: the
   first word must be `nc` — a ROM-supplied string is never passed to
   any shell. */
#define TRANSPORT_STREAMS 4
#define TRANSPORT_PEND_CAP 256
#define TRANSPORT_CONNECT_WINDOW_MS 10000 /* §1.4: the bounded connect window */

struct TransportStream {
	int fd;
	int connecting;
	Uint8 live, code;
	long long connect_started; /* unix ms, the dial window */
	char pend[TRANSPORT_PEND_CAP];
	int pend_n;
};
static struct TransportStream transport_streams[TRANSPORT_STREAMS] = {
	[0 ... TRANSPORT_STREAMS - 1] = { .fd = -1 }
};

static void
transport_reset(struct TransportStream *s)
{
	if(s->fd >= 0) close(s->fd);
	s->fd = -1;
	s->connecting = 0;
	s->pend_n = 0;
}

static int transport_dbg(void)
{
	static int dbg = -1;
	if(dbg < 0) dbg = getenv("VOLVELLE_TRANSPORT_DEBUG") ? 1 : 0;
	return dbg;
}

/* The policy layer (§2.7): the current VM #2 ROM's grants. Set per boot
   in boot_vm2; the transport consults it at exec time — the caller of
   the console transport is the foreground ROM by construction. */
static struct PolicyGrants hc_grants;
static char hc_rom_sha[POLICY_SHA_HEX];
static int hc_grants_set;

static int
transport_connect(void *ud, const char *request, Uint8 *code)
{
	(void)ud;
	*code = 0xff; /* malformed or unallowlisted unless proven otherwise */
	/* the policy gate (§1.4.6, §2.7, SD33): the caller's grants decide
	   whether the dial exists at all — denial is 0x15 = 0x00, 0x16 =
	   0xfe so a ROM can distinguish it from a malformed request */
	if(!hc_grants_set || hc_grants.transport == POLICY_DENY) {
		if(transport_dbg()) fprintf(stderr, "[transport] denied by policy (rom %.16s)\n", hc_rom_sha);
		*code = 0xfe;
		return -1;
	}
	if(transport_dbg()) fprintf(stderr, "[transport] connect '%s'\n", request);
	char verb[16], host[64], port[8];
	/* bounded parse: verb host port — nothing else is allowlisted */
	if(sscanf(request, "%15s %63s %7s", verb, host, port) != 3) {
		if(transport_dbg()) fprintf(stderr, "[transport] parse fail\n");
		return -1;
	}
	if(strcmp(verb, "nc") != 0) {
		if(transport_dbg()) fprintf(stderr, "[transport] verb '%s' rejected\n", verb);
		return -1;
	}
	/* the destination gate (§2.7, SD33): public destinations only by
	   DEFAULT; loopback, private LAN ranges, and link-local metadata
	   require an explicit transport-local grant */
	if(policy_dest_local(host) != 0 && hc_grants.transport != POLICY_GRANT) {
		if(transport_dbg()) fprintf(stderr, "[transport] local destination '%s' denied\n", host);
		*code = 0xfe;
		return -1;
	}
	{
		int i, fd, n;
		struct addrinfo hints, *res = NULL;
		struct TransportStream *s = NULL;
		for(i = 0; i < TRANSPORT_STREAMS; i++)
			if(transport_streams[i].fd < 0) { s = &transport_streams[i]; break; }
		if(!s) return -1; /* table full: no new stream */
		for(n = 0; port[n]; n++) if(port[n] < '0' || port[n] > '9') return -1;
		if(n == 0 || n > 5 || atoi(port) < 1 || atoi(port) > 65535) return -1;
		for(n = 0; host[n]; n++) if(n >= (int)sizeof host - 1) return -1;
		memset(&hints, 0, sizeof hints);
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		if(getaddrinfo(host, port, &hints, &res) != 0 || !res) {
			if(transport_dbg())
				fprintf(stderr, "[transport] resolution fail for '%s' port '%s'\n", host, port);
			*code = 0x01; /* §1.4: DNS resolution failure */
			return -1;
		}
		/* the dial-time destination re-check (§2.7, SD33): a DNS name
		   resolving into a loopback, private-LAN, or link-local range is
		   still a local destination — classified on the resolved address */
		if(hc_grants.transport != POLICY_GRANT) {
			struct addrinfo *a;
			for(a = res; a; a = a->ai_next) {
				char nb[64];
				void *addr = NULL;
				if(a->ai_family == AF_INET)
					addr = &((struct sockaddr_in *)a->ai_addr)->sin_addr;
				else if(a->ai_family == AF_INET6)
					addr = &((struct sockaddr_in6 *)a->ai_addr)->sin6_addr;
				if(addr && inet_ntop(a->ai_family, addr, nb, sizeof nb)
				   && policy_dest_local(nb) == 1) {
					if(transport_dbg())
						fprintf(stderr, "[transport] resolved %s is local: denied\n", nb);
					freeaddrinfo(res);
					*code = 0xfe;
					return -1;
				}
			}
		}
		fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
		if(fd < 0) { freeaddrinfo(res); *code = 0x02; return -1; }
		{
			int flags = fcntl(fd, F_GETFL, 0);
			fcntl(fd, F_SETFL, flags | O_NONBLOCK);
			{ int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); }
		}
		if(connect(fd, res->ai_addr, res->ai_addrlen) != 0 && errno != EINPROGRESS) {
			close(fd);
			freeaddrinfo(res);
			*code = 0x02; /* §1.4: connection failure (refused, unreachable) */
			return -1;
		}
		freeaddrinfo(res);
		s->fd = fd;
		s->connecting = 1;
		s->live = 0;
		s->code = 0;
		s->pend_n = 0;
		/* the bounded connect window (§1.4): the dial's outcome — live,
		   refused, or the timeout code — lands within it */
		s->connect_started = now_ms();
		return i;
	}
}

static int
transport_write(void *ud, int handle, Uint8 byte)
{
	(void)ud;
	struct TransportStream *s;
	if(handle < 0 || handle >= TRANSPORT_STREAMS) return -1;
	s = &transport_streams[handle];
	if(!s->live) {
		if(transport_dbg()) fprintf(stderr, "[transport] write to dead stream %d\n", handle);
		return -1;
	}
	if(s->pend_n >= TRANSPORT_PEND_CAP) return -1; /* backpressure: dropped */
	s->pend[s->pend_n++] = (char)byte;
	return 0;
}

static void
transport_close(void *ud, int handle)
{
	(void)ud;
	struct TransportStream *s;
	if(handle < 0 || handle >= TRANSPORT_STREAMS) return;
	s = &transport_streams[handle];
	if(s->fd >= 0) shutdown(s->fd, SHUT_WR);
	transport_reset(s);
	s->live = 0;
}

static void
transport_poll(void *ud, int handle, Uint8 *live, Uint8 *code)
{
	(void)ud;
	struct TransportStream *s;
	if(handle < 0 || handle >= TRANSPORT_STREAMS) {
		*live = 0;
		*code = 0xff;
		return;
	}
	s = &transport_streams[handle];
	*live = s->connecting ? 0x02 : s->live;
	*code = s->code;
}

static const UxnConsoleTransport host_transport = {
	NULL, transport_connect, transport_write, transport_close, transport_poll
};

/* Main-loop pump: connect completions, inbound bytes into the console
   vector, pending-byte flushes, and hangups (status bytes 0x15/0x16). */
static void
transport_pump(void)
{
	struct pollfd fds[TRANSPORT_STREAMS];
	int i, n = 0, map[TRANSPORT_STREAMS];
	for(i = 0; i < TRANSPORT_STREAMS; i++) {
		struct TransportStream *s = &transport_streams[i];
		if(s->fd < 0) continue;
		map[n] = i;
		fds[n].fd = s->fd;
		fds[n].events = POLLIN | (s->connecting ? POLLOUT : 0) |
		    (s->pend_n > 0 ? POLLOUT : 0);
		fds[n].revents = 0;
		n++;
	}
	if(n > 0) poll(fds, (nfds_t)n, 0);
	for(i = 0; i < n; i++) {
		struct TransportStream *s = &transport_streams[map[i]];
		short re = fds[i].revents;
		if(s->connecting && (re & (POLLOUT | POLLERR | POLLHUP))) {
			int err = 0;
			socklen_t len = sizeof err;
			getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &err, &len);
			if(err == 0) {
				s->connecting = 0;
				s->live = 1;
				s->code = 0;
				if(transport_dbg()) fprintf(stderr, "[transport] connected\n");
				console_stream_event(); /* link-up: ROM reads 0x15 */
			} else {
				s->connecting = 0;
				s->live = 0;
				/* §1.4: refused/reset = 0x02, the window's end = 0x03 */
				s->code = 0x02;
				transport_reset(s);
				console_stream_event();
			}
			continue;
		}
		if(s->connecting && now_ms() - s->connect_started >= TRANSPORT_CONNECT_WINDOW_MS) {
			s->connecting = 0;
			s->live = 0;
			s->code = 0x03; /* the bounded connect window expired */
			transport_reset(s);
			console_stream_event();
			continue;
		}
		if(re & (POLLIN | POLLHUP)) {
			char buf[256];
			ssize_t k;
			while((k = recv(s->fd, buf, sizeof buf, 0)) > 0) {
				ssize_t b;
				for(b = 0; b < k; b++)
					console_stream_byte((Uint8)buf[b]);
			}
			if(k == 0 || (k < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
				/* §1.4: clean EOF leaves 0x00; a reset mid-stream is a
				   connection failure (0x02) */
				s->live = 0;
				s->code = (k == 0) ? 0x00 : 0x02;
				transport_reset(s);
				console_stream_event(); /* link-down: ROM reads 0x15 */
			}
		}
		if(s->live && s->pend_n > 0 && (re & (POLLOUT | POLLIN | POLLHUP))) {
			ssize_t k = send(s->fd, s->pend, (size_t)s->pend_n, 0);
			if(k > 0) {
				memmove(s->pend, s->pend + k, (size_t)(s->pend_n - k));
				s->pend_n -= (int)k;
			} else if(k < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
				s->live = 0;
				s->code = 0x02;
				transport_reset(s);
				console_stream_byte(0);
			}
		}
	}
}

/* --- context engine (docs/context.md) --------------------------------- */

/* First-party bundled utilities: §5 defaults until ROM provenance/signing
   lands (the same recorded deviation as the web host). */
static const char *const g_context_first_party[] = { "launcher", "status", "notes" };
static struct ContextEngine g_context;
static struct CxGrants g_context_grants;
static char g_context_workdir[1100];

static int64_t
now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int64_t
clock_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int64_t
context_now(void)
{
	return clock_ms();
}

static int
aead_seal(void *ud, const char *store, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn)
{
	(void)ud;
	return factotum_aead_seal(".", store, NULL, 0, in, n, out, outn);
}

static int
aead_open(void *ud, const char *store, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn)
{
	(void)ud;
	return factotum_aead_open(".", store, NULL, 0, in, n, out, outn);
}

static const struct CxAead g_aead = { NULL, aead_seal, aead_open };

/* the File-device choke point (§3.2): the hook fires for every read
   and write; the engine applies exclusion, blacklist, and dwell */
static void
capture_cb(void *ud, const char *path, int is_write, long bytes, int existed)
{
	char actor[CX_ACTOR_CAP];
	(void)ud;
	snprintf(actor, sizeof actor, "rom:%s", ctx_id);
	cx_capture_file(&g_context, path, is_write, bytes, existed, actor);
}

/* mount the foreground ROM's session views per its grants (CE10): the
   views are session-scoped and follow the foreground ROM — system ROMs
   mount into the shared tree, app ROMs into their policy-gated per-ROM
   sys view, so an ungranted ROM never sees another's context */
static char g_context_sysdir[1100];
static void
context_mount_for(const char *ctx, const char *workdir)
{
	const char *env[2] = { NULL, NULL };
	char link_profile[24];
	snprintf(link_profile, sizeof link_profile, "link_profile=%s", rns_alive ? "mesh" : "");
	env[0] = rns_alive ? link_profile : NULL;
	/* the previous ROM's views unmount first (CE10: removed at teardown) */
	if(g_context_sysdir[0]) cx_unmount_views(g_context_sysdir);
	g_context_grants = cx_grants_for(ctx, g_context_first_party,
	    (int)(sizeof g_context_first_party / sizeof *g_context_first_party));
	snprintf(g_context_workdir, sizeof g_context_workdir, "%s", ctx);
	snprintf(g_context_sysdir, sizeof g_context_sysdir, "%s/sys", workdir);
	cx_mount_views(&g_context, g_context_sysdir, g_context_grants, env);
}

/* the slow tick: consume plumb leftovers routed to context (none reach
   here normally — sys_plumb_cb handles them), refresh the views, and
   persist the ciphertext store (§4.1) */
static void
context_tick(void)
{
	const char *env[2] = { NULL, NULL };
	char link_profile[24];
	snprintf(link_profile, sizeof link_profile, "link_profile=%s", rns_alive ? "mesh" : "");
	env[0] = rns_alive ? link_profile : NULL;
	cx_mount_views(&g_context, g_context_sysdir, g_context_grants, env); /* refresh */
	cx_persist(&g_context, &g_aead, ".");
}

/* --- VM lifecycle ------------------------------------------------------ */

static void
deliver_args(int argstart, int argc, char **argv)
{
	int i;
	if(!((dev[0x10] << 8) | dev[0x11])) return;
	/* argv[argstart] is the ROM itself — only the words after it are
	   ROM arguments (same contract as volvelle-run/volvelle-cli) */
	for(i = argstart + 1; i < argc; i++) {
		char *p;
		for(p = argv[i]; *p; p++) console_input(*p, CONSOLE_ARG);
		console_input('\n', i == argc - 1 ? CONSOLE_END : CONSOLE_EOA);
	}
	args_ended = i > argstart + 1;
}

static void
set_ctx(const char *id)
{
	/* M1 contract: the host publishes the foreground context for
	   status.rom's ctx: zone (apps/status/status.tal). */
	snprintf(ctx_id, sizeof ctx_id, "%s", id);
	FILE *f = fopen("status.txt", "w");
	if(!f) return;
	fprintf(f, "ctx:%s\n", ctx_id);
	fclose(f);
}

static void
set_ctx_from_rom(const char *rom)
{
	const char *slash = strrchr(rom, '/');
	const char *base = slash ? slash + 1 : rom;
	const char *dot = strrchr(base, '.');
	size_t n = dot && dot > base ? (size_t)(dot - base) : strlen(base);
	snprintf(ctx_id, sizeof ctx_id, "%.*s", (int)n, base);
	set_ctx(ctx_id);
}

/* --- full-shell mode ---------------------------------------------------- */

/* Writes the M1 launcher index (launcher.md §4.2.1): apps.txt holds one
   app id per line, apps.meta holds id TAB display name TAB v|w. Scans
   both layouts: flat apps/<id>.rom and docs-shaped apps/<id>/<id>.rom. */
static void
write_app_index(void)
{
	DIR *d;
	struct dirent *de;
	FILE *txt, *meta;
	char path[1024];
	struct stat st;
	d = opendir(hc_apps_dir);
	if(!d) return;
	txt = fopen("apps.txt", "w");
	meta = fopen("apps.meta", "w");
	if(!txt || !meta) {
		if(txt) fclose(txt);
		if(meta) fclose(meta);
		closedir(d);
		return;
	}
	while((de = readdir(d))) {
		const char *ext;
		RomMeta m;
		size_t base;
		if(de->d_name[0] == '.') continue;
		snprintf(path, sizeof path, "%s/%s", hc_apps_dir, de->d_name);
		if(stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			/* docs layout: apps/<id>/<id>.rom */
			char inner[1100];
			snprintf(inner, sizeof inner, "%s/%s.rom", path, de->d_name);
			if(stat(inner, &st) != 0) continue;
			ext = ".";
			if(rom_meta_file(inner, &m))
				fprintf(meta, "%s\t%s\t%c\n", de->d_name,
					m.name[0] ? m.name : de->d_name, m.volvelle ? 'v' : 'w');
			else
				fprintf(meta, "%s\t%s\tw\n", de->d_name, de->d_name);
			fprintf(txt, "%s\n", de->d_name);
			continue;
		}
		ext = strrchr(de->d_name, '.');
		if(!ext || strcmp(ext, ".rom")) continue;
		base = (size_t)(ext - de->d_name);
		if(rom_meta_file(path, &m))
			fprintf(meta, "%.*s\t%s\t%c\n", (int)base, de->d_name,
				m.name[0] ? m.name : de->d_name, m.volvelle ? 'v' : 'w');
		else
			fprintf(meta, "%.*s\t%s\tw\n", (int)base, de->d_name, de->d_name);
		fprintf(txt, "%.*s\n", (int)base, de->d_name);
	}
	fclose(txt), fclose(meta), closedir(d);
}

static int vm2_ram;

static void boot_vm2(const char *rom_path, const char *ctx);
static void *g_factotum; /* the Factotum service, re-created per boot */

static void
sys_exec_cb(void *ctx, const char *treePath)
{
	char path[1200], id[64];
	(void)ctx;
	/* a literal tree path (sys/roms/launcher.rom) resolves against the
	   data root directly — the tree is on disk here */
	if(strncmp(treePath, "sys/", 4) == 0 && access(treePath, F_OK) == 0) {
		const char *slash = strrchr(treePath, '/'), *base = slash ? slash + 1 : treePath, *dot = strrchr(base, '.');
		snprintf(id, sizeof id, "%.*s", dot && dot > base ? (int)(dot - base) : (int)strlen(base), base);
		fprintf(stderr, "volvelle-host: sys/ctl exec %s\n", treePath);
		boot_vm2(treePath, id);
		return;
	}
	/* `exec sys/app/<id>/<id>.rom`: the slug is the third path component
	   after sys/app/; a bare id execs from hc_apps_dir (M1 interim) */
	const char *slug = treePath;
	if(!strncmp(treePath, "sys/app/", 8)) {
		slug = treePath + 8;
		const char *slash = strchr(slug, '/');
		if(slash) {
			snprintf(id, sizeof id, "%.*s", (int)(slash - slug), slug);
			slug = id;
		}
	}
	if(resolve_app(slug, path, sizeof path)) {
		fprintf(stderr, "volvelle-host: sys/ctl exec %s\n", path);
		boot_vm2(path, slug);
	} else {
		fprintf(stderr, "volvelle-host: sys/ctl exec target not found: %s\n", treePath);
	}
}

static void
sys_plumb_cb(void *ctx, const char *slug, const char *request)
{
	char path[1200], openPath[1300];
	(void)ctx;
	if(!strcmp(slug, "context")) {
		/* the context engine's plumb channel (§3.3): nudges and
		   admin-gated posture overrides; consumed either way */
		struct CxPlumbResult r;
		cx_consume_plumb(&g_context, request, g_context_grants, &r);
		return;
	}
	if(!resolve_app(slug, path, sizeof path)) {
		/* unresolvable destinations drop with a host log line, never an
		   error to the plumbing ROM (launcher.md §2.8) */
		fprintf(stderr, "volvelle-host: plumb to unresolvable destination %s (dropped)\n", slug);
		return;
	}
	/* the open request lands in the target's working root — the same
	   per-app root boot_vm2 assigns (apps/<slug>) */
	snprintf(openPath, sizeof openPath, "%s/%s/open", hc_apps_dir, slug);
	FILE *f = fopen(openPath, "wb");
	if(!f) return;
	fwrite(request, 1, strlen(request), f);
	fclose(f);
	fprintf(stderr, "volvelle-host: plumb %s -> %s\n", slug, path);
	boot_vm2(path, slug);
}

static void
menu_invoke(void *ctx, unsigned int routine)
{
	(void)ctx;
	/* the foreground ROM's routine address, evaluated on the main
	   thread between frames — the same dispatch the ROM's own
	   manifest/scan performs (lib/manifest.tal) */
	uxn_eval(routine);
}

static void
boot_vm2(const char *rom_path, const char *ctx)
{
	/* app.md §7.4: persist the outgoing app's frame across the swap —
	   the host may suspend or crash, so quit-time save is not enough */
	plat->save_frame();
	/* the Factotum synthetic VFS (factotum-like.md §3): re-created per
	   boot so every ROM's session slots are reclaimed and zeroized */
	core_set_synthetic_fs(factotum_vtable());
	factotum_free(g_factotum);
	g_factotum = factotum_new(".");
	if(!vm2_ram) {
		if(!system_boot((char *)rom_path, 0)) {
			fprintf(stderr, "volvelle-host: could not load %s\n", rom_path);
			return;
		}
		vm2_ram = 1;
	} else {
		core_set_boot_path(rom_path);
		if(!system_reboot(0)) {
			fprintf(stderr, "volvelle-host: could not load %s\n", rom_path);
			return;
		}
	}
	/* per-app working root (app.md §5.1): the launcher stays at the data
	   root (it holds the M1 index contract); installed apps get their own
	   apps/<id>/ root so their state never collides */
	/* the policy layer (§2.7, SD21): provenance for the loaded ROM, and
	   grants per the user policy — untrusted ROMs (outside the install
	   flow) run isolated (SD15): no sys/ services, no transport */
	{
		size_t alen = strlen(hc_apps_dir);
		int installed = strncmp(rom_path, hc_apps_dir, alen) == 0
		    && (rom_path[alen] == '/' || rom_path[alen] == '\0');
		host_core_policy_for(rom_path, ctx, installed);
	}
	if(!strcmp(ctx, "launcher")) {
		core_set_file_root(NULL);
		sys_tree_set_writer_root(".");
		context_mount_for(ctx, ".");
	}
	else {
		char approot[1100];
		snprintf(approot, sizeof approot, "apps/%s", ctx);
		mkdir("apps", 0755);
		mkdir(approot, 0755);
		core_set_file_root(approot);
		sys_tree_set_writer_root(approot);
		host_graph_boot(approot); /* the app's FBP sidecar, when shipped */
		if(hc_grants.sys_view != POLICY_DENY) {
			/* the policy-gated sys/ view (§2.2): the granted control files
			   and service subtrees; factotum only on an explicit grant */
			unsigned mnt = SYS_MOUNT_APP;
			if(hc_grants.factotum == POLICY_GRANT) mnt |= SYS_MOUNT_FACTOTUM;
			sys_tree_mount(".", approot, mnt);
			core_add_grant_root("sys"); /* the mount is a sandbox grant (§2.1) */
		} else {
			fprintf(stderr, "volvelle-host: policy: %s is untrusted, no sys/ services (grant via state/policy.conf)\n", ctx);
		}
		plat->load_menu(rom_path);
		context_mount_for(ctx, approot);
	}
	plat->viewport_reset_resize();
	uxn_eval(0x100);
	if(dev[0x0f]) {
		fprintf(stderr, "volvelle-host: %s halted at boot\n", rom_path);
		return;
	}
	stdin_done = 0;
	stdin_seen = 0;
	args_ended = 0;
	in_launcher = !strcmp(ctx, "launcher");
	set_ctx(ctx);
	/* the lifecycle choke point (§3.4): launch and switch emit focus
	   events feeding the episode learner (reader.rom -> edit.rom) */
	{
		char subj[CX_SUBJECT_CAP];
		snprintf(subj, sizeof subj, "rom:%s", ctx);
		cx_record(&g_context, "sys:context", CX_ACCESS, CX_USER, subj, clock_ms());
	}
	/* the incoming app's last-chosen frame wins over its boot-time
	   size request (§7.4: the host restores placement per app) */
	plat->restore_frame();
	plat->boot_chrome(ctx);
	dbglog("boot_vm2 rom=%s ctx=%s halt=%d", rom_path, ctx, dev[0x0f]);
}

static void
back_to_launcher(void)
{
	boot_vm2(hc_launcher_path, "launcher");
}

/* The launch contract: the launcher writes the app id to the `launch`
   file; the host swaps VM #2 and removes the file so the same app can be
   relaunched later. Returns 1 when a swap happened. */
static int
resolve_app(const char *id, char *out, size_t cap)
{
	struct stat st;
	snprintf(out, cap, "%s/%s.rom", hc_apps_dir, id);
	if(stat(out, &st) == 0) return 1;
	/* docs layout: sys/app/<slug>/<slug>.rom (here: hc_apps_dir/<id>/<id>.rom) */
	snprintf(out, cap, "%s/%s/%s.rom", hc_apps_dir, id, id);
	return stat(out, &st) == 0;
}
static int
poll_launch(void)
{
	FILE *f;
	char id[64], path[1024];
	size_t n;
	struct stat st;
	if(!hc_shell_mode || stat("launch", &st) != 0) return 0;
	f = fopen("launch", "rb");
	if(!f) return 0;
	n = fread(id, 1, sizeof id - 1, f);
	fclose(f);
	remove("launch");
	while(n && (id[n - 1] == '\n' || id[n - 1] == '\r' || id[n - 1] == ' ')) n--;
	id[n] = 0;
	if(!n) return 0;
	if(!resolve_app(id, path, sizeof path)) {
		fprintf(stderr, "volvelle-host: launch '%s' not found in %s\n", id, hc_apps_dir);
		return 0;
	}
	boot_vm2(path, id);
	return 1;
}

static void
restart_rom(unsigned int soft)
{
	system_reboot(soft);
	plat->viewport_reset_resize();
	uxn_eval(0x100);
	stdin_done = 0;
	stdin_seen = 0;
	deliver_args(argstart, g_argc, g_argv);
	if(hc_shell_mode) set_ctx(ctx_id); /* launched app keeps its ctx */
	else if(hc_standalone_rom) set_ctx_from_rom(hc_standalone_rom);
}


/* Piped stdin goes to VM #2; a tty keeps its keys for the ROM via the
   Controller device, so it is never polled here. */
static void
pump_stdin(void)
{
	struct pollfd p;
	char buf[256];
	ssize_t n;
	if(stdin_done) return;
	p.fd = 0, p.events = POLLIN;
	if(poll(&p, 1, 0) <= 0) return;
	n = read(0, buf, sizeof buf);
	if(n <= 0) {
		/* EOF is the END of a piped stream — but with launch args the
		   delivery already ended in CONSOLE_END, and an empty stdin
		   must not fire a second one (ROMs exec on END) */
		if(!args_ended || stdin_seen) console_input('\n', CONSOLE_END);
		stdin_done = 1;
		return;
	}
	stdin_seen = 1;
	for(ssize_t i = 0; i < n; i++) console_input(buf[i], CONSOLE_STD);
}

/* --- the service cadence ---------------------------------------------- */

void
host_core_deliver_args(void)
{
	deliver_args(argstart, g_argc, g_argv);
}

void
host_core_boot_vm2(const char *rom_path, const char *ctx) { boot_vm2(rom_path, ctx); }

void
host_core_back_to_launcher(void) { back_to_launcher(); }

void
host_core_restart(unsigned int soft) { restart_rom(soft); }

int
host_core_tick(void)
{
	static time_t lastRefresh, lastContext, lastNotify;
	const time_t now = time(0);

	pump_stdin();
	poll_launch();
	if(sys_tree_poll()) return 1; /* a ctl/plumb dispatch booted a ROM */
	host_graph_tick();
	transport_pump();
	if(rns_alive) {
		volvelle_rns_host_loop();
		rrcp_node_tick();
	}
	if(now - lastRefresh >= 5) {
		lastRefresh = now;
		sys_tree_refresh();
		notify_stat_update("sys", hc_apps_dir);
	}
	if(now - lastNotify >= 5) {
		lastNotify = now;
		/* the attention actuator (notifications.md §6): a ROM's sys/buzz
		   request fulfills per the global mode; the shell renders the
		   pulse (status-strip inversion frames). Per-ROM instances (§2.2,
		   SD22): the chrome slot and every mounted root's private slot. */
		int cadence = buzz_consume("sys");
		{
			int per = sys_tree_buzz_poll();
			if(per > cadence) cadence = per;
		}
		if(cadence > 0) attention_frames = notify_pulse_frames(cadence);
	}
	if(now - lastContext >= 60) {
		lastContext = now;
		context_tick();
	}
	return 0;
}

int
host_core_halt_step(int *exit_code)
{
	if(!dev[0x0f]) return 0;
	if(hc_restarts_limit >= 0 && hc_restarts_done >= hc_restarts_limit) {
		*exit_code = dev[0x0f] & 0x7f;
		return 2;
	}
	hc_restarts_done++;
	restart_rom(1);
	return 1;
}

int
host_core_resolve_app(const char *id, char *out, size_t cap)
{
	return resolve_app(id, out, cap);
}

void
host_core_write_app_index(void) { write_app_index(); }

void
host_core_init(void)
{
	/* host-owned prefixes (SPEC.md §2.2, SD8): graph state is never
	   ROM-observable, the bundle graph is read-only, and the keyring
	   (state/keyring, §3) is excluded from every mount */
	core_hide_prefix(".kv");
	core_hide_prefix("state/keyring");
	core_ro_prefix("graphs");
	core_set_console_transport(&host_transport);
	/* the context engine: load the privacy blacklist and restore the
	   ciphertext store before any VM boots, so capture covers the first
	   session from the start (context.md §4, §4.1) */
	cx_init(&g_context);
	g_context.now = context_now;
	cx_load_ignore(&g_context, "sys");
	cx_restore(&g_context, &g_aead, ".");
	core_set_capture(capture_cb, NULL);
	/* the policy layer (§2.7): user grants load before any VM boots */
	policy_load(".");
}

void
host_core_context_mount(const char *ctx, const char *workdir)
{
	context_mount_for(ctx, workdir);
}

void
host_core_menu_invoke(void *ctx, unsigned int routine) { menu_invoke(ctx, routine); }

/* The standalone-ROM path: ctx naming, session views, and the §3.4
   lifecycle event — everything the shell's boot branch would repeat. */
/* The policy layer (§2.7, SD21): provenance for a loaded ROM and grants
 * per the user policy. Called before the ROM boots — the boot vector and
 * argv delivery may exec the transport (SD33's gate must already hold). */
void
host_core_policy_for(const char *rom_path, const char *ctx, int installed)
{
	struct PolicyProvenance prov;
	char device[33];
	const char *user = getenv("USER");
	policy_device_id(".", device, sizeof device);
	if(policy_provenance(rom_path, user, device, &prov) == 0)
		snprintf(hc_rom_sha, sizeof hc_rom_sha, "%s", prov.rom_sha256);
	else hc_rom_sha[0] = 0;
	policy_resolve(&prov, ctx, installed, &hc_grants);
	hc_grants_set = 1;
}

void
host_core_standalone_ctx(const char *rom_path, const char *workdir)
{
	hc_standalone_rom = rom_path;
	set_ctx_from_rom(rom_path);
	/* single-ROM runs are outside the install flow: isolated by DEFAULT
	   (SD15) until state/policy.conf grants the hash */
	host_core_policy_for(rom_path, ctx_id, 0);
	if(hc_grants.sys_view == POLICY_DENY)
		fprintf(stderr, "volvelle-host: policy: %s is untrusted, no sys/ services (grant via state/policy.conf)\n", ctx_id);
	context_mount_for(ctx_id, workdir);
	{
		char subj[CX_SUBJECT_CAP];
		snprintf(subj, sizeof subj, "rom:%s", ctx_id);
		cx_record(&g_context, "sys:context", CX_ACCESS, CX_USER, subj, clock_ms());
	}
}

void
host_core_shutdown(void)
{
	cx_persist(&g_context, &g_aead, ".");
	if(g_context_sysdir[0]) cx_unmount_views(g_context_sysdir);
}
