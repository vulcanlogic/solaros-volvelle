/* SPDX-License-Identifier: EUPL-1.2 */
/* The context engine, host slice — see context.h. Semantics mirror
 * platform/web/js/context.js (§9 capture conformance: the same user
 * session produces the same event stream on every host). */
#include "context.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DWELL_MS 2000
#define DECAY_MS 60000
#define EPISODE_MS (15 * 60 * 1000)
#define PERSIST_DIR ".context"

static const char *interp_names[] = {
	"Access", "Modify", "Create", "Send",
	"Receive", "Arrive", "Depart", "Nudge"
};
static const char *mani_names[] = { "UserActivity", "WorldActivity", "ScheduledActivity" };

static int64_t
now_default(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t
now_ms(const struct ContextEngine *e)
{
	return e->now ? e->now() : now_default();
}

void
cx_init(struct ContextEngine *e)
{
	memset(e, 0, sizeof *e);
	e->now = now_default;
}

/* ---- the exclusion list (§3.2, contract) --------------------------- */

int
cx_is_excluded(const char *path)
{
	static const char *const suffixes[] = { ".state" };
	static const char *const exact[] = {
		"prefs.tsv", "open", ".snarf", ".theme", "forecast.tsv", "peers", ".rrcp-index"
	};
	static const char *const prefixes[] = { "spool/", "blobs/", "sys/" };
	size_t n, i, el;
	if(!path) return 1;
	n = strlen(path);
	for(i = 0; i < sizeof suffixes / sizeof *suffixes; i++) {
		el = strlen(suffixes[i]);
		if(n >= el && strcmp(path + n - el, suffixes[i]) == 0) return 1;
	}
	for(i = 0; i < sizeof exact / sizeof *exact; i++) {
		el = strlen(exact[i]);
		if(n == el && strcmp(path, exact[i]) == 0) return 1;
	}
	for(i = 0; i < sizeof prefixes / sizeof *prefixes; i++)
		if(strncmp(path, prefixes[i], strlen(prefixes[i])) == 0) return 1;
	return 0;
}

/* The minimal glob of the ignore grammar, matching the web reference:
 * literal parts split on '*' — the first must match at position 0,
 * middle parts must appear in order, and when the pattern does not
 * end in '*' (or '/') the match must consume the whole path. */
int
cx_glob_match(const char *pattern, const char *path)
{
	size_t at = 0, n;
	int first = 1;
	const char *p;
	size_t plen;
	if(!pattern || !path) return 0;
	if(strcmp(pattern, "*") == 0) return 1;
	plen = strlen(pattern);
	n = strlen(path);
	p = pattern;
	while(*p) {
		const char *star = strchr(p, '*');
		size_t lit = star ? (size_t)(star - p) : strlen(p);
		if(lit) {
			if(first) {
				if(at + lit > n || strncmp(path + at, p, lit) != 0) return 0;
				at += lit;
				first = 0;
			} else {
				size_t i;
				int found = 0;
				for(i = at; i + lit <= n; i++) {
					if(strncmp(path + i, p, lit) == 0) {
						at = i + lit;
						found = 1;
						break;
					}
				}
				if(!found) return 0;
			}
		}
		if(!star) break;
		p = star + 1;
	}
	if(plen && pattern[plen - 1] != '*' && pattern[plen - 1] != '/' && at != n)
		return 0;
	return 1;
}

/* ---- the ring and the decayed counters (§6) ------------------------ */

static void
counters_bump(struct ContextEngine *e, const char *subject, long amount)
{
	int i, lowest = 0;
	for(i = 0; i < e->ctr_n; i++) {
		if(strcmp(e->ctr_subj[i], subject) == 0) {
			e->ctr_score[i] += amount;
			return;
		}
		if(e->ctr_score[i] < e->ctr_score[lowest]) lowest = i;
	}
	if(e->ctr_n < CX_COUNTERS_CAP) {
		snprintf(e->ctr_subj[e->ctr_n], CX_SUBJECT_CAP, "%s", subject);
		e->ctr_score[e->ctr_n] = amount;
		e->ctr_n++;
		return;
	}
	/* bounded at capacity (CA1): evict the lowest score — decay has
	   already faded it; a zero score keeps a subject known only while
	   there is room */
	if(e->ctr_score[lowest] > 0) return; /* nothing expendable */
	snprintf(e->ctr_subj[lowest], CX_SUBJECT_CAP, "%s", subject);
	e->ctr_score[lowest] = amount;
}

void
cx_record(struct ContextEngine *e, const char *actor, int interp,
    int mani, const char *subject, int64_t ts)
{
	struct CxEvent *ev;
	int64_t t = now_ms(e);
	if(e->ring_n == CX_RING_CAP) {
		memmove(e->ring, e->ring + 1, (CX_RING_CAP - 1) * sizeof e->ring[0]);
		e->ring_n--;
	}
	ev = &e->ring[e->ring_n++];
	snprintf(ev->actor, sizeof ev->actor, "%s", actor ? actor : "sys:context");
	ev->interp = (uint8_t)interp;
	ev->mani = (uint8_t)mani;
	snprintf(ev->subject, sizeof ev->subject, "%s", subject ? subject : "");
	/* the caller's ts is authoritative when given; the clock only
	   fills the decay cadence */
	if(ts) ev->ts = ts;
	else ev->ts = t;
	e->dirty = 1;
	if(ev->ts - e->last_decay >= DECAY_MS) {
		int i;
		e->last_decay = ev->ts;
		/* faded-but-not-deleted: a zero score keeps the subject
		   known (§6: routines fade without deletion) */
		for(i = 0; i < e->ctr_n; i++) e->ctr_score[i] = (e->ctr_score[i] * 245) >> 8;
	}
	counters_bump(e, ev->subject, 1);
}

static int
dwell_ok(struct ContextEngine *e, const char *subject, int64_t now)
{
	int i;
	for(i = 0; i < e->dwell_n; i++) {
		if(strcmp(e->dwell_subj[i], subject) == 0) {
			if(now - e->dwell_ts[i] < DWELL_MS) return 0;
			e->dwell_ts[i] = now;
			return 1;
		}
	}
	if(e->dwell_n < CX_DWELL_CAP) {
		snprintf(e->dwell_subj[e->dwell_n], CX_SUBJECT_CAP, "%s", subject);
		e->dwell_ts[e->dwell_n] = now;
		e->dwell_n++;
	} else {
		/* bounded: reuse the circular slot */
		snprintf(e->dwell_subj[e->dwell_head], CX_SUBJECT_CAP, "%s", subject);
		e->dwell_ts[e->dwell_head] = now;
		e->dwell_head = (e->dwell_head + 1) % CX_DWELL_CAP;
	}
	return 1;
}

struct CxEvent *
cx_capture_file(struct ContextEngine *e, const char *path,
    int is_write, long bytes, int existed, const char *actor)
{
	int i, interp;
	int64_t now;
	if(!path || cx_is_excluded(path)) return NULL;
	/* the host-owned privacy blacklist drops BEFORE the ring (§4,
	   CE4): never indexed, never scored */
	for(i = 0; i < e->ignore_n; i++)
		if(cx_glob_match(e->ignore[i], path)) return NULL;
	if(!is_write && bytes <= 0) return NULL;
	now = now_ms(e);
	if(!dwell_ok(e, path, now)) return NULL;
	interp = is_write ? (existed ? CX_MODIFY : CX_CREATE) : CX_ACCESS;
	cx_record(e, actor, interp, CX_USER, path, now);
	return &e->ring[e->ring_n - 1];
}

/* ---- rankings (§4) -------------------------------------------------- */

static int
score_cmp(const void *a, const void *b)
{
	const struct CxScore *x = a, *y = b;
	if(x->score != y->score) return y->score - x->score > 0 ? 1 : -1;
	return strcmp(x->name, y->name); /* stable by name for ties */
}

int
cx_focus(const struct ContextEngine *e, int count, struct CxScore *out)
{
	struct CxScore all[CX_COUNTERS_CAP];
	int i, n = 0;
	if(count <= 0) return 0;
	for(i = 0; i < e->ctr_n && n < CX_COUNTERS_CAP; i++) {
		snprintf(all[n].name, sizeof all[n].name, "%s", e->ctr_subj[i]);
		all[n].score = e->ctr_score[i];
		n++;
	}
	qsort(all, (size_t)n, sizeof all[0], score_cmp);
	for(i = 0; i < count && i < n; i++) out[i] = all[i];
	return i < n ? i : n;
}

int
cx_focus_actors(const struct ContextEngine *e, int count, struct CxScore *out)
{
	struct CxScore all[64];
	int i, j, n = 0;
	if(count <= 0) return 0;
	for(i = 0; i < e->ring_n && n < 64; i++) {
		for(j = 0; j < n; j++)
			if(strcmp(all[j].name, e->ring[i].actor) == 0) break;
		if(j == n) {
			snprintf(all[n].name, sizeof all[n].name, "%s", e->ring[i].actor);
			all[n].score = 0;
			n++;
		}
		all[j].score++;
	}
	qsort(all, (size_t)n, sizeof all[0], score_cmp);
	for(i = 0; i < count && i < n; i++) out[i] = all[i];
	return i < n ? i : n;
}

const char *
cx_last_user_subject(const struct ContextEngine *e)
{
	int i;
	for(i = e->ring_n - 1; i >= 0; i--)
		if(e->ring[i].mani == CX_USER) return e->ring[i].subject;
	return NULL;
}

int
cx_related(const struct ContextEngine *e, int count, struct CxScore *out)
{
	struct CxScore pairs[CX_RING_CAP];
	int i, j, k, n = 0, wstart = 0;
	const char *current;
	if(count <= 0) return 0;
	current = cx_last_user_subject(e);
	if(!current) return 0;
	/* sliding episode window over the ring: each pair of events
	   within EPISODE_MS links their subjects (Winepi-lite) */
	for(i = 0; i < e->ring_n; i++) {
		while(wstart < i && e->ring[i].ts - e->ring[wstart].ts > EPISODE_MS) wstart++;
		for(j = wstart; j < i; j++) {
			const char *other = NULL;
			if(strcmp(e->ring[j].subject, current) == 0 &&
			    strcmp(e->ring[i].subject, current) != 0)
				other = e->ring[i].subject;
			else if(strcmp(e->ring[i].subject, current) == 0 &&
			    strcmp(e->ring[j].subject, current) != 0)
				other = e->ring[j].subject;
			if(!other) continue;
			for(k = 0; k < n; k++)
				if(strcmp(pairs[k].name, other) == 0) break;
			if(k == n && n < CX_RING_CAP) {
				snprintf(pairs[n].name, sizeof pairs[n].name, "%s", other);
				pairs[n].score = 0;
				n++;
			}
			if(k < CX_RING_CAP) pairs[k].score++;
		}
	}
	qsort(pairs, (size_t)n, sizeof pairs[0], score_cmp);
	for(i = 0; i < count && i < n; i++) out[i] = pairs[i];
	return i < n ? i : n;
}

/* ---- snapshot vocabulary (§3.1, indicative) ------------------------ */

const char *
cx_time_bucket(int64_t ms)
{
	time_t s = (time_t)(ms / 1000);
	struct tm tm;
	localtime_r(&s, &tm); /* the web reference reads local hours */
	if(tm.tm_hour < 6) return "night";
	if(tm.tm_hour < 12) return "morning";
	if(tm.tm_hour < 18) return "afternoon";
	return "evening";
}

const char *
cx_sea_watch(int64_t ms)
{
	static const char *const watches[] = {
		"middle", "morning", "forenoon", "afternoon", "dog", "first"
	};
	time_t s = (time_t)(ms / 1000);
	struct tm tm;
	localtime_r(&s, &tm);
	if(tm.tm_hour < 4) return "middle";
	return watches[tm.tm_hour / 4];
}

/* ---- view rendering (§4) ------------------------------------------- */

static void
putkv(char *out, size_t cap, size_t *at, const char *key, const char *val)
{
	if(!val || !val[0]) return;
	*at += (size_t)snprintf(out + *at, cap - *at, "%s: %s\n", key, val);
}

static void
putrow(char *out, size_t cap, size_t *at, const char *a, const char *b, long score)
{
	*at += (size_t)snprintf(out + *at, cap - *at, "%s\t%s\t%ld\n", a, b, score);
}

char *
cx_render_view(const struct ContextEngine *e, const char *view,
    const char *const *env, char *out, size_t cap)
{
	size_t at = 0;
	int64_t now = now_ms(e);
	struct CxScore scores[16];
	int n, i;
	out[0] = 0;
	if(strcmp(view, "posture") == 0) {
		char b[32];
		snprintf(b, sizeof b, "%s", cx_time_bucket(now));
		putkv(out, cap, &at, "time_bucket", b);
		snprintf(b, sizeof b, "%s", cx_sea_watch(now));
		putkv(out, cap, &at, "watch", b);
		if(env)
			for(i = 0; env[i]; i++) {
				const char *eq = strchr(env[i], '=');
				if(!eq) continue;
				at += (size_t)snprintf(out + at, cap - at, "%.*s: %s\n",
				    (int)(eq - env[i]), env[i], eq + 1);
			}
		if(e->override_motion[0])
			putkv(out, cap, &at, "motion", e->override_motion);
		return out;
	}
	if(strcmp(view, "space") == 0) {
		/* observed space (grid, trend, route horizon) arrives from
		   adapters this host does not have yet: absent lines mean
		   unknown (§4), so the view renders empty */
		return out;
	}
	if(strcmp(view, "focus") == 0) {
		at += (size_t)snprintf(out + at, cap - at, "kind\tsubject\tscore\n");
		n = cx_focus_actors(e, 4, scores);
		for(i = 0; i < n; i++) putrow(out, cap, &at, "rom", scores[i].name, scores[i].score);
		n = cx_focus(e, 8, scores);
		for(i = 0; i < n; i++) putrow(out, cap, &at, "subject", scores[i].name, scores[i].score);
		return out;
	}
	if(strcmp(view, "related") == 0) {
		const char *current = cx_last_user_subject(e);
		at += (size_t)snprintf(out + at, cap - at, "current\t%s\n", current ? current : "");
		n = cx_related(e, 8, scores);
		for(i = 0; i < n; i++) putrow(out, cap, &at, "related", scores[i].name, scores[i].score);
		return out;
	}
	/* why: the inspectable scoring breakdown (loosely specified, §4) */
	putkv(out, cap, &at, "current", cx_last_user_subject(e) ? cx_last_user_subject(e) : "--");
	n = cx_focus(e, 8, scores);
	for(i = 0; i < n; i++) {
		long events = 0;
		int j;
		for(j = 0; j < e->ring_n; j++)
			if(strcmp(e->ring[j].subject, scores[i].name) == 0) events++;
		at += (size_t)snprintf(out + at, cap - at, "%s: score=%ld ring_events=%ld\n",
		    scores[i].name, scores[i].score, events);
	}
	return out;
}

/* ---- session-scoped views (§4, CE10) -------------------------------- */

static int
write_file(const char *path, const char *body)
{
	FILE *f = fopen(path, "w");
	if(!f) return 0;
	if(body[0]) fputs(body, f);
	fclose(f);
	return 1;
}

static void
mkdirs(const char *path)
{
	char tmp[1200];
	char *p;
	snprintf(tmp, sizeof tmp, "%s", path);
	for(p = tmp + 1; *p; p++) {
		if(*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

static void
view_path(char *out, size_t cap, const char *sysDir, const char *name)
{
	snprintf(out, cap, "%s/context/%s", sysDir, name);
}

void
cx_mount_views(struct ContextEngine *e, const char *sysDir,
    struct CxGrants grants, const char *const *env)
{
	char path[1200], body[4096];
	cx_unmount_views(sysDir);
	if(!grants.env && !grants.space && !grants.activity) return;
	mkdirs(sysDir);
	snprintf(path, sizeof path, "%s/context", sysDir);
	mkdirs(path);
	/* the plumb control file must exist for ROM writes (File device
	   create-through-open) */
	snprintf(path, sizeof path, "%s/plumb", sysDir);
	if(access(path, F_OK) != 0) write_file(path, "");
	if(grants.env) {
		view_path(path, sizeof path, sysDir, "posture");
		write_file(path, cx_render_view(e, "posture", env, body, sizeof body));
	}
	if(grants.space) {
		view_path(path, sizeof path, sysDir, "space");
		write_file(path, cx_render_view(e, "space", env, body, sizeof body));
	}
	if(grants.activity) {
		view_path(path, sizeof path, sysDir, "focus");
		write_file(path, cx_render_view(e, "focus", env, body, sizeof body));
		view_path(path, sizeof path, sysDir, "related");
		write_file(path, cx_render_view(e, "related", env, body, sizeof body));
		view_path(path, sizeof path, sysDir, "why");
		write_file(path, cx_render_view(e, "why", env, body, sizeof body));
	}
}

void
cx_unmount_views(const char *sysDir)
{
	static const char *const names[] = {
		"posture", "space", "focus", "related", "why"
	};
	char path[1200];
	size_t i;
	for(i = 0; i < sizeof names / sizeof *names; i++) {
		view_path(path, sizeof path, sysDir, names[i]);
		remove(path);
	}
}

/* ---- the privacy blacklist (§4) ------------------------------------- */

void
cx_load_ignore(struct ContextEngine *e, const char *sysDir)
{
	char path[1200], line[CX_PATTERN_CAP];
	FILE *f;
	e->ignore_n = 0;
	snprintf(path, sizeof path, "%s/context/ignore", sysDir);
	f = fopen(path, "r");
	if(!f) return;
	while(e->ignore_n < CX_IGNORE_CAP && fgets(line, sizeof line, f)) {
		size_t n = strlen(line);
		while(n && (line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\r')) line[--n] = 0;
		if(n && line[0] != '#') {
			snprintf(e->ignore[e->ignore_n], CX_PATTERN_CAP, "%s", line);
			e->ignore_n++;
		}
	}
	fclose(f);
}

/* ---- the plumb nudge channel (§3.3, CE4) ---------------------------- */

void
cx_consume_plumb(struct ContextEngine *e, const char *msg,
    struct CxGrants grants, struct CxPlumbResult *out)
{
	const char *p = msg;
	if(out) {
		out->nudged = 0;
		out->denied = 0;
		out->override = "";
	}
	while(p && *p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if(strncmp(p, "nudge:", 6) == 0) {
			char subject[CX_SUBJECT_CAP];
			size_t vn = len - 6;
			const char *val = p + 6;
			while(vn && (*val == ' ' || *val == '\t')) { val++; vn--; }
			if(vn >= sizeof subject) vn = sizeof subject - 1;
			memcpy(subject, val, vn);
			subject[vn] = 0;
			cx_record(e, "sys:context", CX_NUDGE, CX_USER, subject, 0);
			/* a nudge is high weight: boost the subject directly */
			counters_bump(e, subject, 5);
			out->nudged = 1;
		} else if(strncmp(p, "posture_override:", 17) == 0) {
			char val[CX_PATTERN_CAP];
			size_t vn = len - 17;
			const char *v = p + 17;
			while(vn && (*v == ' ' || *v == '\t')) { v++; vn--; }
			if(vn >= sizeof val) vn = sizeof val - 1;
			memcpy(val, v, vn);
			val[vn] = 0;
			if(grants.admin) {
				snprintf(e->override_motion, sizeof e->override_motion, "%s", val);
				out->override = e->override_motion;
			} else {
				out->denied = 1;
			}
		}
		if(!nl) break;
		p = nl + 1;
	}
}

/* ---- at-rest persistence (§4.1, CE9) --------------------------------- */

static char *
read_file(const char *path, size_t *outn)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;
	if(!f) return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if(n < 0) { fclose(f); return NULL; }
	buf = malloc((size_t)n + 1);
	if(!buf) { fclose(f); return NULL; }
	if(fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[n] = 0;
	if(outn) *outn = (size_t)n;
	return buf;
}

static void
store_path(char *out, size_t cap, const char *dir, const char *name)
{
	snprintf(out, cap, "%s/" PERSIST_DIR "/%s", dir, name);
}

/* the host-internal serialization (CE3: not a cross-host contract) */
static uint8_t *
serialize_ring(const struct ContextEngine *e, size_t *outn)
{
	char *buf = malloc((size_t)e->ring_n * (CX_ACTOR_CAP + CX_SUBJECT_CAP + 40) + 1);
	size_t at = 0;
	int i;
	if(!buf) return NULL;
	for(i = 0; i < e->ring_n; i++) {
		const struct CxEvent *ev = &e->ring[i];
		at += (size_t)snprintf(buf + at, CX_ACTOR_CAP + CX_SUBJECT_CAP + 40,
		    "%lld\t%u\t%u\t%s\t%s\n", (long long)ev->ts, ev->interp, ev->mani,
		    ev->actor, ev->subject);
	}
	*outn = at;
	return (uint8_t *)buf;
}

static uint8_t *
serialize_counters(const struct ContextEngine *e, size_t *outn)
{
	char *buf = malloc((size_t)e->ctr_n * (CX_SUBJECT_CAP + 24) + 1);
	size_t at = 0;
	int i;
	if(!buf) return NULL;
	for(i = 0; i < e->ctr_n; i++)
		at += (size_t)snprintf(buf + at, CX_SUBJECT_CAP + 24, "%ld\t%s\n",
		    e->ctr_score[i], e->ctr_subj[i]);
	*outn = at;
	return (uint8_t *)buf;
}

void
cx_persist(struct ContextEngine *e, const struct CxAead *aead, const char *dir)
{
	char path[1200];
	uint8_t *plain, *blob = NULL;
	size_t pn, bn = 0;
	FILE *f;
	if(!aead || !e->dirty) return;
	plain = serialize_ring(e, &pn);
	if(!plain) return;
	if(aead->seal(aead->ud, "context/ring", plain, pn, &blob, &bn) > 0) {
		snprintf(path, sizeof path, "%s/" PERSIST_DIR, dir);
		mkdir(path, 0755);
		store_path(path, sizeof path, dir, "ring");
		f = fopen(path, "wb");
		if(f) {
			fwrite(blob, 1, bn, f);
			fclose(f);
		}
		free(blob);
		blob = NULL;
	}
	free(plain);
	plain = serialize_counters(e, &pn);
	if(!plain) return;
	if(aead->seal(aead->ud, "context/counters", plain, pn, &blob, &bn) > 0) {
		store_path(path, sizeof path, dir, "counters");
		f = fopen(path, "wb");
		if(f) {
			fwrite(blob, 1, bn, f);
			fclose(f);
		}
		free(blob);
		blob = NULL;
	}
	free(plain);
	e->dirty = 0;
}

static void
restore_empty(struct ContextEngine *e)
{
	e->ring_n = 0;
	e->ctr_n = 0;
	e->dwell_n = 0;
	e->dwell_head = 0;
}

void
cx_restore(struct ContextEngine *e, const struct CxAead *aead, const char *dir)
{
	char path[1200];
	char *raw;
	size_t rn;
	if(!aead) return;
	restore_empty(e);
	store_path(path, sizeof path, dir, "ring");
	raw = read_file(path, &rn);
	if(raw) {
		uint8_t *plain;
		size_t pn;
		if(aead->open(aead->ud, "context/ring", (const uint8_t *)raw, rn, &plain, &pn) > 0) {
			char *line = (char *)plain, *end = (char *)plain + pn;
			while(line < end) {
				char *nl = memchr(line, '\n', (size_t)(end - line));
				unsigned interp, mani;
				long long ts;
				char actor[CX_ACTOR_CAP], subject[CX_SUBJECT_CAP];
				if(sscanf(line, "%lld\t%u\t%u\t%47[^\t]\t%95[^\n]",
				    &ts, &interp, &mani, actor, subject) == 5 && interp < 8 && mani < 3) {
					struct CxEvent *ev;
					if(e->ring_n == CX_RING_CAP) {
						memmove(e->ring, e->ring + 1, (CX_RING_CAP - 1) * sizeof e->ring[0]);
						e->ring_n--;
					}
					ev = &e->ring[e->ring_n++];
					snprintf(ev->actor, sizeof ev->actor, "%s", actor);
					ev->interp = (uint8_t)interp;
					ev->mani = (uint8_t)mani;
					snprintf(ev->subject, sizeof ev->subject, "%s", subject);
					ev->ts = ts;
				}
				if(!nl) break;
				line = nl + 1;
			}
			free(plain);
		}
		free(raw);
	}
	store_path(path, sizeof path, dir, "counters");
	raw = read_file(path, &rn);
	if(raw) {
		uint8_t *plain;
		size_t pn;
		if(aead->open(aead->ud, "context/counters", (const uint8_t *)raw, rn, &plain, &pn) > 0) {
			char *line = (char *)plain, *end = (char *)plain + pn;
			while(line < end && e->ctr_n < CX_COUNTERS_CAP) {
				char *nl = memchr(line, '\n', (size_t)(end - line));
				long score;
				char subject[CX_SUBJECT_CAP];
				if(sscanf(line, "%ld\t%95[^\n]", &score, subject) == 2) {
					snprintf(e->ctr_subj[e->ctr_n], CX_SUBJECT_CAP, "%s", subject);
					e->ctr_score[e->ctr_n] = score;
					e->ctr_n++;
				}
				if(!nl) break;
				line = nl + 1;
			}
			free(plain);
		}
		free(raw);
	}
	e->dirty = 0;
}

void
cx_reset(struct ContextEngine *e, const struct CxAead *aead, const char *dir)
{
	char path[1200];
	restore_empty(e);
	e->last_decay = 0;
	e->dirty = 0;
	/* a sealed keystore must not wedge the reset: best effort */
	if(!aead) return;
	store_path(path, sizeof path, dir, "ring");
	remove(path);
	store_path(path, sizeof path, dir, "counters");
	remove(path);
}

struct CxGrants
cx_grants_for(const char *appId, const char *const *firstParty, int firstPartyN)
{
	struct CxGrants g = { 0, 0, 0, 0 };
	int i;
	if(!appId || !firstParty) return g;
	for(i = 0; i < firstPartyN; i++) {
		if(strcmp(firstParty[i], appId) == 0) {
			g.env = g.space = g.activity = 1;
			g.admin = 0; /* the settings system app's alone (§5) */
			break;
		}
	}
	return g;
}
