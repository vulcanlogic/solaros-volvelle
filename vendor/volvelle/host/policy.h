/* policy — the access-control layer (SPEC.md §2.7, SD15, SD21, SD33).
 * SPDX-License-Identifier: EUPL-1.2
 *
 * Every host carries a policy layer: a grant function over a provenance
 * record that gates each outbound channel per ROM. The implementation
 * is a host-implementation detail (a per-ROM allow/deny table is a
 * complete conforming layer; Dacar is the reference system, not a
 * conformance requirement). What stays normative:
 *
 *  - Provenance (SD21): user, device, rom_sha256 — author stays null
 *    until the signed-manifest path (E4) establishes it; an unsigned
 *    manifest never does.
 *  - Isolation DEFAULT (SD15): untrusted ROMs get no factotum/, no
 *    sys/ services, no transports, no external spool routes, no .snarf
 *    bridge until granted.
 *  - Destination DEFAULT (SD33): transport grants reach public
 *    destinations only — loopback, private LAN ranges, and link-local
 *    metadata addresses require an explicit grant.
 *  - Sensitive verbs (SD33): exec/home, radio airplane, Factotum lock,
 *    the alarm cadence are foreground ROM and system chrome only —
 *    enforced dynamically by the consumer (the sys-tree poller), not
 *    by a static per-ROM grant.
 *
 * The macOS reference host's trust boundary: the user's own install
 * act. A ROM launched through the launcher contract (installed under
 * apps/) is user-approved — the launch is the confirmation. Any other
 * ROM (opened from outside the install flow) is untrusted by DEFAULT
 * until granted via `state/policy.conf` (host-internal, never inside
 * any ROM-visible tree) — the same file the "Install to Volvelle"
 * flow feeds. User policy is the user's own machine authority: policy
 * protects the user from third-party software, never the owner from
 * their own machine (utility.md §10).
 */
#ifndef VOLVELLE_POLICY_H
#define VOLVELLE_POLICY_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

#define POLICY_SHA_HEX 65 /* 64 hex + NUL */

struct PolicyProvenance {
	char user[128];      /* the installation's local principal */
	char device[33];     /* 32-hex installation identity */
	char rom_sha256[POLICY_SHA_HEX];
	char author[1];      /* always NUL: null until E4 signed manifests */
};

/* Grant levels per channel. */
enum {
	POLICY_DENY = 0,    /* isolated: the channel does not exist */
	POLICY_DEFAULT = 1, /* the provenance DEFAULT (public destinations) */
	POLICY_GRANT = 2    /* explicit user grant (extends the DEFAULT) */
};

struct PolicyGrants {
	int sys_view;    /* the policy-gated sys/ mount (§2.2) */
	int transport;   /* console transport: DENY / public-only / incl. local */
	int factotum;    /* the factotum/ mount */
	int snarf;       /* the clipboard bridge (§8.4) */
};

/* Fills the provenance record for a ROM: sha256 of the ROM bytes, the
 * host-supplied user and device identity. Returns 0 on success. */
int policy_provenance(const char *romPath, const char *user, const char *device,
    struct PolicyProvenance *out);

/* SHA-256 over a byte string, lowercase hex (64 chars + NUL). The
 * conformance fixture pins the FIPS 180-4 vectors. */
void policy_sha256_hex(const unsigned char *data, size_t len,
    char hex[POLICY_SHA_HEX]);

/* The device identity: the RNS installation identity hash when the
 * host carries one, else a stable hash of the data root (SD21: a
 * core-only host builds a complete provenance record without any
 * crypto service). Fills out with 32 hex chars + NUL. */
int policy_device_id(const char *dataRoot, char *out, int cap);

/* Loads (or reloads) `state/policy.conf` from the data root: lines
 * `grant rom=<64hex> cap=<a,b,...>` / `deny rom=<64hex> cap=...`.
 * Caps: sys, transport, transport-local, factotum, snarf. Unknown
 * caps and malformed lines are skipped with a host-side log. Absence
 * of the file is not an error — the DEFAULTs stand. */
int policy_load(const char *dataRoot);

/* Resolves the grants for a provenance record. @slug is the launcher
 * contract id (NULL for a ROM outside the install flow); @installed is
 * 1 when the ROM came through the launcher contract (under apps/) —
 * the user's launch is the grant. System chrome slugs
 * (launcher/status/lock) are granted everything by DEFAULT; an
 * installed slug carries the capability DEFAULTs; any other ROM is
 * isolated until policy.conf grants it. */
void policy_resolve(const struct PolicyProvenance *p, const char *slug,
    int installed, struct PolicyGrants *out);

/* Destination classification for the transport grant (SD33): returns
 * 1 for local destinations (loopback, private LAN ranges, link-local
 * metadata), 0 public, -1 malformed. Names are classified by form:
 * `localhost` is local; other DNS names resolve at dial time, where
 * the resolved addresses are re-checked. */
int policy_dest_local(const char *host);

#ifdef __cplusplus
}
#endif
#endif
