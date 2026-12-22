/* SPDX-License-Identifier: EUPL-1.2 */
/* The context engine, host slice (docs/context.md): passive activity
 * capture at the host choke points (§3), the bounded event ring, the
 * decayed-counter learning pass (§6, DEFAULT not contract), and the
 * ROM-facing sys/context/ views (§4). ROMs are never instrumented —
 * the host owns every open — and nothing here ever enters a spool
 * (CE6: context never syncs).
 *
 * Mirrors platform/web/js/context.js: capture semantics and view
 * formats are contract; the struct layout and scoring internals are
 * host-implementation (CE3). The same user session produces the same
 * event stream on every host (§9 capture conformance).
 */
#ifndef VOLVELLE_CONTEXT_H
#define VOLVELLE_CONTEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CX_RING_CAP 512
#define CX_DWELL_CAP 256
#define CX_COUNTERS_CAP 256
#define CX_IGNORE_CAP 32
#define CX_ACTOR_CAP 48
#define CX_SUBJECT_CAP 96
#define CX_PATTERN_CAP 64

/* Interpretations (§3.1's compact verb vocabulary). */
enum {
	CX_ACCESS = 0, CX_MODIFY, CX_CREATE, CX_SEND,
	CX_RECEIVE, CX_ARRIVE, CX_DEPART, CX_NUDGE
};

/* Manifestations. */
enum { CX_USER = 0, CX_WORLD, CX_SCHEDULED };

struct CxEvent {
	char actor[CX_ACTOR_CAP];   /* "rom:<slug>" or "sys:<daemon>" */
	uint8_t interp;
	uint8_t mani;
	char subject[CX_SUBJECT_CAP]; /* plumb-token grammar subject */
	int64_t ts;                   /* unix ms */
};

struct CxScore {
	char name[CX_SUBJECT_CAP];
	long score;
};

/* The capability grant set a ROM holds (§5). First-party bundled
 * utilities get env+space+activity by default; admin is the settings
 * system app's alone. Until ROM provenance/signing lands, first-party
 * means "shipped in the platform index" — recorded as a deviation. */
struct CxGrants {
	int env, space, activity, admin;
};

/* At-rest seal/open (§4.1: the authoritative store persists only as
 * ciphertext through Factotum proto aead). Both produce a malloc'd
 * blob the caller frees; return 0 on failure. A NULL aead leaves the
 * engine memory-only — the standalone floor. */
struct CxAead {
	void *ud;
	int (*seal)(void *ud, const char *store, const uint8_t *in, size_t in_n,
	    uint8_t **out, size_t *out_n);
	int (*open)(void *ud, const char *store, const uint8_t *in, size_t in_n,
	    uint8_t **out, size_t *out_n);
};

struct ContextEngine {
	struct CxEvent ring[CX_RING_CAP]; /* oldest first */
	int ring_n;
	/* dwell: subject → last-captured ms (circular, bounded) */
	char dwell_subj[CX_DWELL_CAP][CX_SUBJECT_CAP];
	int64_t dwell_ts[CX_DWELL_CAP];
	int dwell_n, dwell_head;
	/* decayed counters (§6): subject → score */
	char ctr_subj[CX_COUNTERS_CAP][CX_SUBJECT_CAP];
	long ctr_score[CX_COUNTERS_CAP];
	int ctr_n;
	int64_t last_decay;
	int dirty;
	/* the host-owned privacy blacklist (§4 sys/context/ignore) */
	char ignore[CX_IGNORE_CAP][CX_PATTERN_CAP];
	int ignore_n;
	/* admin posture overrides (CE4) */
	char override_motion[CX_PATTERN_CAP];
	int64_t (*now)(void); /* injectable clock, unix ms */
};

void cx_init(struct ContextEngine *e);

/* The §5 grant rules: first-party bundled utilities get
 * env+space+activity; everyone else gets nothing by default. */
struct CxGrants cx_grants_for(const char *appId, const char *const *firstParty, int firstPartyN);

/* The §3.2 exclusion list — part of the capture contract. */
int cx_is_excluded(const char *path);

/* The minimal glob of the ignore grammar: literal parts must match,
 * `*` spans anything. */
int cx_glob_match(const char *pattern, const char *path);

/* The File-device capture hook (§3.2): a content-file read of >0
 * bytes is an Access; a write is a Modify, or a Create when the file
 * did not exist. Excluded and blacklisted paths never become events;
 * the dwell filter (2 s) keeps batch scans from masquerading as
 * reading. Returns the captured event (pointing into the ring) or
 * NULL. is_write: 0 read, 1 write. */
struct CxEvent *cx_capture_file(struct ContextEngine *e, const char *path,
    int is_write, long bytes, int existed, const char *actor);

/* Record any event (daemon choke points, plumb). Runs the decay pass
 * on the slow cadence. */
void cx_record(struct ContextEngine *e, const char *actor, int interp,
    int mani, const char *subject, int64_t ts);

/* Ranked subjects (§4 focus): highest decayed score first, stable by
 * name for ties. Returns the number written. */
int cx_focus(const struct ContextEngine *e, int count, struct CxScore *out);

/* Ranked actors by ring activity. */
int cx_focus_actors(const struct ContextEngine *e, int count, struct CxScore *out);

/* Co-occurrence within the 15-minute episode window (§6's third
 * pass), against the most recent UserActivity subject. */
int cx_related(const struct ContextEngine *e, int count, struct CxScore *out);

/* The most recent UserActivity subject — "the current one". */
const char *cx_last_user_subject(const struct ContextEngine *e);

/* Snapshot vocabulary (§3.1, indicative). */
const char *cx_time_bucket(int64_t ms); /* utc hour buckets */
const char *cx_sea_watch(int64_t ms);

/* Render one view file's body (§4: key: value lines, TSV tables).
 * env: NULL-terminated array of "key=value" strings (NULL = none);
 * absent keys mean unknown. Returns out (NUL-terminated). */
char *cx_render_view(const struct ContextEngine *e, const char *view,
    const char *const *env, char *out, size_t cap);

/* Materialize the session-scoped views into a ROM-visible sys tree
 * (§4: mounted strictly per capability; removed at teardown — CE10).
 * sysDir is the shared tree root the ROM's sys/ resolves through;
 * on macOS that is the shared <dataRoot>/sys, so the views are the
 * foreground ROM's and are removed on every switch. */
void cx_mount_views(struct ContextEngine *e, const char *sysDir,
    struct CxGrants grants, const char *const *env);
void cx_unmount_views(const char *sysDir);

/* Consume a plumb message routed to `context` (§3.3, via the host's
 * plumb dispatcher): a `nudge:` payload emits a high-weight Nudge
 * event; a `posture_override:` line is honored only for admin
 * holders (CE4). The message is consumed either way — the host
 * removes the plumb file before dispatch. */
struct CxPlumbResult {
	int nudged, denied;
	const char *override; /* "" when none, else the value */
};
void cx_consume_plumb(struct ContextEngine *e, const char *msg,
    struct CxGrants grants, struct CxPlumbResult *out);

/* Load the host-owned privacy blacklist (§4): matched paths are
 * dropped BEFORE the ring — never indexed, never scored. */
void cx_load_ignore(struct ContextEngine *e, const char *sysDir);

/* Persist/restore the ring and counters as ciphertext (§4.1). dir is
 * the data root; the store lives at <dir>/.context/{ring,counters}.
 * A missing, tampered, or foreign-key blob restores empty, never an
 * error. Persist is a no-op when nothing is dirty. */
void cx_persist(struct ContextEngine *e, const struct CxAead *aead, const char *dir);
void cx_restore(struct ContextEngine *e, const struct CxAead *aead, const char *dir);

/* Wipe ring, counters, dwell, and the durable store — the
 * settings-app reset action (§4). Never wedges. */
void cx_reset(struct ContextEngine *e, const struct CxAead *aead, const char *dir);

#ifdef __cplusplus
}
#endif
#endif /* VOLVELLE_CONTEXT_H */
