/* policy — the access-control layer (SPEC.md §2.7, SD15, SD21, SD33).
 * SPDX-License-Identifier: EUPL-1.2
 *
 * See policy.h for the contract. Pure C, no host dependencies: the
 * conformance fixture exercises the grant function and the destination
 * classifier directly.
 */
#include "policy.h"
#include "rns_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* --- SHA-256 (FIPS 180-4), self-contained for rom_sha256 ------------------- */

typedef struct {
	unsigned int state[8];
	unsigned long long bitlen;
	unsigned char block[64];
	int blocklen;
} Sha256;

static const unsigned int K256[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static unsigned int
rotr(unsigned int x, int n) { return (x >> n) | (x << (32 - n)); }

static void
sha256_init(Sha256 *s)
{
	s->state[0] = 0x6a09e667; s->state[1] = 0xbb67ae85;
	s->state[2] = 0x3c6ef372; s->state[3] = 0xa54ff53a;
	s->state[4] = 0x510e527f; s->state[5] = 0x9b05688c;
	s->state[6] = 0x1f83d9ab; s->state[7] = 0x5be0cd19;
	s->bitlen = 0;
	s->blocklen = 0;
}

static void
sha256_block(Sha256 *s, const unsigned char *p)
{
	unsigned int w[64], t[8], i;
	unsigned int a, b, c, d, e, f, g, h;
	for(i = 0; i < 16; i++)
		w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16)
		    | ((unsigned int)p[i * 4 + 2] << 8) | (unsigned int)p[i * 4 + 3];
	for(i = 16; i < 64; i++)
		w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3))
		    + w[i - 7] + (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
	memcpy(t, s->state, sizeof t);
	a = t[0]; b = t[1]; c = t[2]; d = t[3];
	e = t[4]; f = t[5]; g = t[6]; h = t[7];
	for(i = 0; i < 64; i++) {
		unsigned int t1, t2;
		t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
		t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	s->state[0] += a; s->state[1] += b; s->state[2] += c; s->state[3] += d;
	s->state[4] += e; s->state[5] += f; s->state[6] += g; s->state[7] += h;
	(void)t;
}

static void
sha256_update(Sha256 *s, const unsigned char *data, size_t len)
{
	size_t i;
	s->bitlen += (unsigned long long)len * 8;
	for(i = 0; i < len; i++) {
		s->block[s->blocklen++] = data[i];
		if(s->blocklen == 64) {
			sha256_block(s, s->block);
			s->blocklen = 0;
		}
	}
}

static void
sha256_hex(unsigned char out32[32], char hex[POLICY_SHA_HEX])
{
	static const char digits[] = "0123456789abcdef";
	int i;
	for(i = 0; i < 32; i++) {
		hex[i * 2] = digits[out32[i] >> 4];
		hex[i * 2 + 1] = digits[out32[i] & 0xf];
	}
	hex[64] = '\0';
}

static void
sha256_final(Sha256 *s, unsigned char out32[32])
{
	unsigned char pad[72];
	size_t i, padded;
	/* padding: 0x80, zeros, 8-byte big-endian bit length */
	padded = (s->blocklen < 56) ? 64 - s->blocklen : 128 - s->blocklen;
	memset(pad, 0, sizeof pad);
	pad[0] = 0x80;
	pad[padded - 8 + 0] = (unsigned char)(s->bitlen >> 56);
	pad[padded - 8 + 1] = (unsigned char)(s->bitlen >> 48);
	pad[padded - 8 + 2] = (unsigned char)(s->bitlen >> 40);
	pad[padded - 8 + 3] = (unsigned char)(s->bitlen >> 32);
	pad[padded - 8 + 4] = (unsigned char)(s->bitlen >> 24);
	pad[padded - 8 + 5] = (unsigned char)(s->bitlen >> 16);
	pad[padded - 8 + 6] = (unsigned char)(s->bitlen >> 8);
	pad[padded - 8 + 7] = (unsigned char)(s->bitlen);
	sha256_update(s, pad, padded);
	for(i = 0; i < 8; i++) {
		out32[i * 4] = (unsigned char)(s->state[i] >> 24);
		out32[i * 4 + 1] = (unsigned char)(s->state[i] >> 16);
		out32[i * 4 + 2] = (unsigned char)(s->state[i] >> 8);
		out32[i * 4 + 3] = (unsigned char)(s->state[i]);
	}
}

/* Public API: hash a stream of bytes (used by the device-id fallback
   and available for tests). */
void
policy_sha256_hex(const unsigned char *data, size_t len, char hex[POLICY_SHA_HEX])
{
	Sha256 s;
	unsigned char out[32];
	sha256_init(&s);
	sha256_update(&s, data, len);
	sha256_final(&s, out);
	sha256_hex(out, hex);
}

/* --- provenance ------------------------------------------------------------ */

int
policy_provenance(const char *romPath, const char *user, const char *device,
    struct PolicyProvenance *out)
{
	FILE *f;
	unsigned char buf[8192];
	size_t n;
	Sha256 s;
	unsigned char digest[32];
	if(!romPath || !out) return -1;
	f = fopen(romPath, "rb");
	if(!f) return -1;
	sha256_init(&s);
	while((n = fread(buf, 1, sizeof buf, f)) > 0)
		sha256_update(&s, buf, n);
	fclose(f);
	sha256_final(&s, digest);
	sha256_hex(digest, out->rom_sha256);
	out->author[0] = '\0'; /* null until E4 signed manifests (SD21) */
	snprintf(out->user, sizeof out->user, "%s", user ? user : "");
	snprintf(out->device, sizeof out->device, "%s", device ? device : "");
	return 0;
}

int
policy_device_id(const char *dataRoot, char *out, int cap)
{
	char hex[POLICY_SHA_HEX];
	/* no identity service: a stable hash of the install root (SD21 —
	   a core-only host builds a complete provenance record without any
	   crypto service; determinism is what matters for the corpus) */
	if(volvelle_rns_host_identity_hash(hex, sizeof hex) == 0) {
		if((int)strlen(hex) + 1 > cap) return -1;
		memcpy(out, hex, strlen(hex) + 1);
		return 0;
	}
	{
		unsigned char digest[32];
		Sha256 s;
		int i;
		size_t n = strlen(dataRoot ? dataRoot : "");
		sha256_init(&s);
		sha256_update(&s, (const unsigned char *)"volvelle-device:", 16);
		sha256_update(&s, (const unsigned char *)(dataRoot ? dataRoot : ""), n);
		sha256_final(&s, digest);
		sha256_hex(digest, hex);
		if(33 > cap) return -1;
		memcpy(out, hex, 32);
		out[32] = '\0';
		return 0;
	}
}

/* --- policy.conf ----------------------------------------------------------- */

#define POLICY_ENTRIES_MAX 64
#define POLICY_CAPS_MAX 6

struct PolicyEntry {
	char rom[POLICY_SHA_HEX];
	int grant; /* 1 grant, 0 deny */
	char caps[POLICY_CAPS_MAX][24];
	int capsN;
};
static struct PolicyEntry policyEntries[POLICY_ENTRIES_MAX];
static int policyEntriesN;

static int
policy_cap_index(const char *cap)
{
	if(!strcmp(cap, "sys")) return 0;
	if(!strcmp(cap, "transport")) return 1;
	if(!strcmp(cap, "transport-local")) return 2;
	if(!strcmp(cap, "factotum")) return 3;
	if(!strcmp(cap, "snarf")) return 4;
	return -1;
}

int
policy_load(const char *dataRoot)
{
	char path[1200];
	FILE *f;
	char line[1024];
	int count = 0;
	if(!dataRoot) return -1;
	snprintf(path, sizeof path, "%s/state/policy.conf", dataRoot);
	f = fopen(path, "r");
	if(!f) return -1; /* absence is fine: the DEFAULTs stand */
	while(fgets(line, sizeof line, f)) {
		char *p = line, *end;
		int grant;
		if(*p == '#' || *p == '\n') continue;
		end = p + strlen(p);
		while(end > p && (end[-1] == '\n' || end[-1] == ' ' || end[-1] == '\r')) *--end = 0;
		while(*p == ' ' || *p == '\t') p++;
		if(strncmp(p, "grant ", 6) == 0) { grant = 1; p += 6; }
		else if(strncmp(p, "deny ", 5) == 0) { grant = 0; p += 5; }
		else {
			fprintf(stderr, "volvelle-host: policy.conf: ignoring malformed line\n");
			continue;
		}
		{
			const char *capsKey = "cap=";
			char rom[POLICY_SHA_HEX];
			char caps[128];
			if(sscanf(p, "rom=%64s cap=%127s", rom, caps) != 2 || !strstr(p, capsKey)) {
				fprintf(stderr, "volvelle-host: policy.conf: ignoring malformed line\n");
				continue;
			}
			if(strlen(rom) != 64) {
				fprintf(stderr, "volvelle-host: policy.conf: rom hash must be 64 hex\n");
				continue;
			}
			{
				struct PolicyEntry *e;
				char *tok;
				if(policyEntriesN >= POLICY_ENTRIES_MAX) break;
				e = &policyEntries[policyEntriesN];
				for(tok = strtok(caps, ","); tok; tok = strtok(NULL, ",")) {
					int idx = policy_cap_index(tok);
					if(idx < 0) {
						fprintf(stderr, "volvelle-host: policy.conf: unknown cap '%s'\n", tok);
						continue;
					}
					if(e->capsN < POLICY_CAPS_MAX) {
						snprintf(e->caps[e->capsN], sizeof e->caps[0], "%s", tok);
						e->capsN++;
					}
				}
				if(!e->capsN) continue;
				snprintf(e->rom, sizeof e->rom, "%s", rom);
				e->grant = grant;
				policyEntriesN++;
				count++;
			}
		}
	}
	fclose(f);
	return count;
}

void
policy_resolve(const struct PolicyProvenance *p, const char *slug,
    int installed, struct PolicyGrants *out)
{
	int isChrome, trustInstall;
	struct PolicyEntry *grant = NULL, *deny = NULL;
	int i;
	if(!out) return;
	out->sys_view = POLICY_DENY;
	out->transport = POLICY_DENY;
	out->factotum = POLICY_DENY;
	out->snarf = POLICY_DENY;
	if(!p) return;
	isChrome = slug && (!strcmp(slug, "launcher") || !strcmp(slug, "status")
	    || !strcmp(slug, "lock"));
	trustInstall = installed && !isChrome;
	if(isChrome) {
		out->sys_view = POLICY_GRANT;
		out->transport = POLICY_GRANT;
		out->factotum = POLICY_GRANT;
		out->snarf = POLICY_GRANT;
	}
	else if(trustInstall) {
		/* the user-approved DEFAULT set (the launch is the grant) */
		out->sys_view = POLICY_DEFAULT;
		out->transport = POLICY_DEFAULT; /* public destinations only (SD33) */
		out->factotum = POLICY_DENY;     /* grant via policy.conf (E4) */
		out->snarf = POLICY_DEFAULT;
	}
	/* policy.conf overrides: explicit deny wins over grant (last match
	   of each kind applies; deny takes precedence on conflict) */
	for(i = 0; i < policyEntriesN; i++) {
		if(strcmp(policyEntries[i].rom, p->rom_sha256) != 0) continue;
		if(policyEntries[i].grant) grant = &policyEntries[i];
		else deny = &policyEntries[i];
	}
	for(i = 0; i < (grant ? grant->capsN : 0); i++) {
		switch(policy_cap_index(grant->caps[i])) {
		case 0: out->sys_view = POLICY_GRANT; break;
		case 1: out->transport = POLICY_GRANT; break;
		case 2: out->transport = POLICY_GRANT; break;
		case 3: out->factotum = POLICY_GRANT; break;
		case 4: out->snarf = POLICY_GRANT; break;
		}
	}
	if(deny) {
		for(i = 0; i < deny->capsN; i++) {
			switch(policy_cap_index(deny->caps[i])) {
			case 0: out->sys_view = POLICY_DENY; break;
			case 1: case 2: out->transport = POLICY_DENY; break;
			case 3: out->factotum = POLICY_DENY; break;
			case 4: out->snarf = POLICY_DENY; break;
			}
		}
	}
}

/* --- destination classification (SD33) -------------------------------------- */

static int
ipv4_quad(const char *s, unsigned int o[4], int *leading)
{
	int i;
	for(i = 0; i < 4; i++) {
		int n = 0;
		unsigned int v = 0;
		while(*s && *s != '.') {
			if(*s < '0' || *s > '9') return -1;
			if(n == 0 && *s == '0' && s[1] && s[1] != '.') *leading = 1; /* leading zero */
			v = v * 10 + (unsigned int)(*s - '0');
			if(v > 255) return -1;
			n++;
			s++;
		}
		if(n == 0 || n > 3) return -1;
		o[i] = v;
		if(i < 3) {
			if(*s != '.') return -1;
			s++;
		}
	}
	return *s == '\0' ? 0 : -1;
}

/* An address is local when it is loopback, a private LAN range (RFC1918,
   IPv6 ULA), link-local (IPv4 169.254/16 incl. the metadata address,
   IPv6 fe80::/10) or multicast. */
static int
ipv4_local(unsigned int o[4])
{
	if(o[0] == 127) return 1;                             /* loopback */
	if(o[0] == 10) return 1;                              /* RFC1918 */
	if(o[0] == 172 && o[1] >= 16 && o[1] <= 31) return 1; /* RFC1918 */
	if(o[0] == 192 && o[1] == 168) return 1;              /* RFC1918 */
	if(o[0] == 169 && o[1] == 254) return 1;              /* link-local + metadata */
	if(o[0] == 0) return 1;                               /* this-network */
	if(o[0] >= 224) return 1;                             /* multicast / reserved */
	return 0;
}

int
policy_dest_local(const char *host)
{
	unsigned int o[4];
	int leading = 0;
	if(!host || !host[0]) return -1;
	if(!strcmp(host, "localhost")) return 1;
	/* IPv4 literal: strict dotted quad, no leading zeros (SD33 pins
	   the grammar; violations are malformed, not a grant question) */
	if(ipv4_quad(host, o, &leading) == 0)
		return leading ? -1 : ipv4_local(o);
	/* IPv6 literal, bracketed (the request grammar) or bare (the
	   dial-time re-check over resolved numeric addresses) */
	if(host[0] == '[' || strchr(host, ':')) {
		char buf[64];
		if(host[0] == '[') {
			size_t n = strlen(host);
			const char *c;
			size_t i;
			if(n < 4 || host[n - 1] != ']') return -1;
			c = host + 1;
			for(i = 0; i + 1 < n - 1 && i < sizeof buf - 1; i++) buf[i] = c[i];
			buf[i] = '\0';
		}
		else snprintf(buf, sizeof buf, "%s", host);
		if(!strcmp(buf, "::1")) return 1;
		if(!strncmp(buf, "::ffff:", 7)) {
			/* IPv4-mapped: classify the embedded v4 (0::/96 mapped) */
			if(ipv4_quad(buf + 7, o, &leading) == 0)
				return leading ? -1 : ipv4_local(o);
			return 0;
		}
		/* link-local fe80::/10, ULA fc00::/7, multicast ff00::/8 */
		if(!strncmp(buf, "fe8", 3) || !strncmp(buf, "fe9", 3)
		   || !strncmp(buf, "fea", 3) || !strncmp(buf, "feb", 3)) return 1;
		if(!strncmp(buf, "fc", 2) || !strncmp(buf, "fd", 2)) return 1;
		if(!strncmp(buf, "ff", 2)) return 1;
		return 0;
	}
	/* a dotted-quad-shaped name that failed the grammar is malformed,
	   never a public DNS name (SD33: violations are malformed); anything
	   else is a DNS name — public by form, with the resolved addresses
	   re-checked at dial time (a name resolving to a private range is
	   still local) */
	for(const char *c = host; *c; c++)
		if(isalpha((unsigned char)*c)) return 0;
	return -1;
}
