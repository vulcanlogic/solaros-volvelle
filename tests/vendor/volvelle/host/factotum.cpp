/* Factotum: the host cryptographic agent behind the synthetic factotum/
 * VFS (factotum-like.md). C++ implementation of factotum.h.
 * SPDX-License-Identifier: EUPL-1.2 */
#include "factotum.h"

#include "core/uxn2_core.h"

#include "Ed25519.h"
#include "SHA256.h"
#include "RNG.h"
#include "HKDF.h"
#include "GCM.h"
#include "AES.h"

/* The embedded C++ subset (SOLAR_OS_COMPONENT): the Factotum agent's
 * std::string and std::map become bounded buffers with the same method
 * surface; the exception machinery becomes error returns. The desktop
 * build keeps the real types. */
#ifdef SOLAR_OS_COMPONENT

#include <string.h>

namespace volvelle_embedded {

/* The bounded string: fixed capacity, no allocation. The Factotum
 * layer's strings stay under 256 bytes (the factotum/ctl grammar's
 * attribute bound). */
class string {
public:
	static const unsigned CAP = 256;
	string() { n_ = 0; d_[0] = 0; }
	string(const char *s) { assign(s ? s : "", s ? strlen(s) : 0); }
	string(const char *s, size_t n) { assign(s, n); }
	string(const string &o) { assign(o.d_, o.n_); }
	string &operator=(const string &o) { assign(o.d_, o.n_); return *this; }
	string(const string &o, size_t pos, size_t len) { assign(o.d_ + pos, o.n_ - pos < len ? o.n_ - pos : len); }
	const char *c_str() const { return d_; }
	const char *data() const { return d_; }
	size_t size() const { return n_; }
	size_t length() const { return n_; }
	bool empty() const { return n_ == 0; }
	void clear() { n_ = 0; d_[0] = 0; }
	void reserve(size_t) {}
	void push_back(char c) { if(n_ + 1 < CAP) d_[n_++] = c, d_[n_] = 0; }
	void append(const char *s, size_t n) {
		for(size_t i = 0; i < n; ++i) push_back(s[i]);
	}
	string &append(const string &o) { append(o.d_, o.n_); return *this; }
	string &append(const char *s) { append(s, strlen(s)); return *this; }
	string &operator+=(const char *s) { return append(s); }
	string &operator+=(char c) { push_back(c); return *this; }
	string &assign(const char *s, size_t n) {
		n_ = n < CAP - 1 ? n : CAP - 1;
		memcpy(d_, s, n_);
		d_[n_] = 0;
		return *this;
	}
	string &assign(const char *s) { return assign(s, strlen(s)); }
	string &erase(size_t pos, size_t len) {
		if(pos >= n_) { n_ = 0; d_[0] = 0; return *this; }
		if(len > n_ - pos) len = n_ - pos;
		memmove(d_ + pos, d_ + pos + len, n_ - pos - len + 1);
		n_ -= len;
		return *this;
	}
	string &insert(size_t pos, const char *s) {
		size_t ins_n = strlen(s);
		if(pos > n_) pos = n_;
		if(n_ + ins_n >= CAP) ins_n = CAP - 1 - n_;
		memmove(d_ + pos + ins_n, d_ + pos, n_ - pos + 1);
		memcpy(d_ + pos, s, ins_n);
		n_ += ins_n;
		return *this;
	}
	string substr(size_t pos, size_t len) const { return string(d_ + pos, n_ - pos < len ? n_ - pos : len); }
	int compare(const string &o) const { return strcmp(d_, o.d_); }
	int compare(const char *s) const { return strcmp(d_, s); }
	int compare(size_t pos, size_t len, const char *s) const {
		(void)len; return strncmp(d_ + pos, s, n_);
	}
	int compare(size_t pos, size_t, const char *s, size_t slen) const {
		(void)slen; return strncmp(d_ + pos, s, n_);
	}
	bool operator==(const char *s) const { return strcmp(d_, s) == 0; }
	bool operator==(const string &o) const { return strcmp(d_, o.d_) == 0; }
	bool operator!=(const char *s) const { return !(*this == s); }
	char &operator[](size_t i) { return d_[i]; }
	char operator[](size_t i) const { return d_[i]; }
	size_t find(char c, size_t pos = 0) const {
		for(size_t i = pos; i <= n_; ++i) if(d_[i] == c) return i;
		return (size_t)-1;
	}
	size_t find(const char *s, size_t pos = 0) const {
		const char *r = strstr(d_ + pos, s);
		return r ? (size_t)(r - d_) : (size_t)-1;
	}
private:
	char d_[CAP];
	size_t n_;
};

/* The bounded map: char[32] keys, char[128] values, fixed capacity. The
 * Factotum layer's attribute maps stay under the factotum/ctl bounds. */
template <typename K, typename V>
class map {
public:
	static const unsigned CAP = 16;
	typedef K key_type;
	typedef V value_type;
	struct Pair { K first; V second; };
	map() { n_ = 0; }
	class iterator {
	public:
		iterator(map *m, size_t i) : m_(m), i_(i) {}
		bool operator!=(const iterator &o) const { return i_ != o.i_; }
		iterator &operator++() { ++i_; return *this; }
		Pair &operator->() {
			pair_.first = m_->keys_[i_];
			pair_.second = m_->values_[i_];
			return pair_;
		}
		friend class map;
	private:
		Pair pair_;
		map *m_;
		size_t i_;
	};
	iterator begin() { return iterator(this, 0); }
	iterator end() { return iterator(this, n_); }
	V &operator[](const K &k) {
		for(size_t i = 0; i < n_; ++i)
			if(keys_[i] == k) return values_[i];
		if(n_ < CAP) {
			keys_[n_] = k;
			values_[n_] = V();
			return values_[n_++];
		}
		static V scratch; /* full: the last slot answers */
		return scratch;
	}
	const V &at(const K &k) const {
		for(size_t i = 0; i < n_; ++i) if(keys_[i] == k) return values_[i];
		static V empty;
		return empty;
	}
	iterator find(const K &k) {
		for(size_t i = 0; i < n_; ++i) if(keys_[i] == k) return iterator(this, i);
		return end();
	}
	void erase(iterator it) {
		if(it.i_ >= n_) return;
		for(size_t i = it.i_; i + 1 < n_; ++i) {
			keys_[i] = keys_[i + 1];
			values_[i] = values_[i + 1];
		}
		--n_;
	}
	size_t size() const { return n_; }
	bool empty() const { return n_ == 0; }
	void clear() { n_ = 0; }
private:
	K keys_[CAP];
	V values_[CAP];
	size_t n_;
};

} /* namespace volvelle_embedded */

using volvelle_embedded::string;
using volvelle_embedded::map;

#endif



#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace {

/* ------------------------------------------------------------------ */
/* Session model (factotum-like.md §3)                                */

/* Host-facing key derivation — the same master/store scheme the
   ROM-facing aead proto uses, callable without a service handle so
   host modules (the context engine, §4.1) seal their own stores. */
bool
hostMasterKey(const std::string &dataRoot, uint8_t out[32])
{
	std::string dir = dataRoot + "/state/keyring";
	std::string path = dir + "/master.key";
	FILE *f = fopen(path.c_str(), "rb");
	if(f) {
		size_t n = fread(out, 1, 32, f);
		fclose(f);
		if(n == 32) return true;
	}
	/* the chain: a fresh data root may have neither state/ nor the
	   keyring dir (tests, standalone seal API users) */
	mkdir(dataRoot.c_str(), 0755);
	mkdir((dataRoot + "/state").c_str(), 0700);
	mkdir(dir.c_str(), 0700);
	uint8_t fresh[32];
	RNG.rand(fresh, sizeof fresh);
	f = fopen(path.c_str(), "wb");
	if(!f) return false;
	fwrite(fresh, 1, 32, f);
	fclose(f);
	chmod(path.c_str(), 0600);
	std::memcpy(out, fresh, 32);
	for(int i = 0; i < 32; i++) fresh[i] = 0;
	return true;
}

bool
hostStoreKey(const std::string &dataRoot, const std::string &store, uint8_t out[32])
{
	uint8_t mk[32];
	if(!hostMasterKey(dataRoot, mk)) return false;
	HKDF<SHA256> hkdf;
	hkdf.setKey(mk, 32, store.data(), store.size());
	hkdf.extract(out, 32, "volvelle/aead/v1", 16);
	for(int i = 0; i < 32; i++) mk[i] = 0;
	return true;
}

enum SessionState {
	S_INIT = 0,
	S_STARTED,
};

struct Session {
	int used = 0;
	int state = S_INIT;
	bool finalized = false;
	std::string proto, role;
	std::map<std::string, std::string> attrs;
	std::vector<uint8_t> input;  /* pending data writes */
	std::vector<uint8_t> output; /* finalized op output (data reads) */
	size_t outCursor = 0;
	std::string pendingCmd; /* ctl write not yet consumed */
	std::string status;     /* last ctl status line */
	bool statusFresh = false;
};

void
zeroize(std::vector<uint8_t> &v)
{
	for(size_t i = 0; i < v.size(); i++) v[i] = 0;
	v.clear();
}

/* ------------------------------------------------------------------ */
/* Byte helpers                                                        */

/* The SolarOS build carries no RNS stack: the shared engine owns the
 * transport identity (docs/platform_solaros.md, Identity), so the
 * keyring mints a standalone Ed25519 signing seed for the stamp
 * authority and keeps the aead master chain. */

using Bytes = std::vector<uint8_t>;

Bytes
toRns(const std::vector<uint8_t> &v)
{
	return v;
}

std::vector<uint8_t>
fromRns(const Bytes &b)
{
	return b;
}

std::string
hex(const uint8_t *p, size_t n)
{
	static const char *d = "0123456789abcdef";
	std::string s;
	s.reserve(n * 2);
	for(size_t i = 0; i < n; i++) {
		s.push_back(d[p[i] >> 4]);
		s.push_back(d[p[i] & 0xf]);
	}
	return s;
}

bool
unhex(const std::string &s, std::vector<uint8_t> &out)
{
	if(s.size() % 2) return false;
	out.clear();
	out.reserve(s.size() / 2);
	for(size_t i = 0; i < s.size(); i += 2) {
		unsigned char hi = tolower((unsigned char)s[i]);
		unsigned char lo = tolower((unsigned char)s[i + 1]);
		if(!isxdigit(hi) || !isxdigit(lo)) return false;
		hi = (unsigned char)(hi <= '9' ? hi - '0' : hi - 'a' + 10);
		lo = (unsigned char)(lo <= '9' ? lo - '0' : lo - 'a' + 10);
		out.push_back((uint8_t)((hi << 4) | lo));
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* The keyring (factotum.h): handle-free load-or-mint under the data    */
/* root. The service's own keys delegate to these so the file layouts   */
/* have exactly one writer.                                             */

static bool
keyringSeed(const std::string &dataRoot, uint8_t out[32])
{
	std::string path = dataRoot + "/state/keyring/owner.seed";
	FILE *f = fopen(path.c_str(), "rb");
	if(f) {
		size_t n = fread(out, 1, 32, f);
		fclose(f);
		if(n == 32) return true;
	}
	/* no signing seed on disk yet: mint one and persist it. The RNS
	   transport identity is NOT here — it lives in the SolarOS
	   Credentials record of the shared engine. This seed is the stamp
	   authority's signing half. */
	mkdir((dataRoot + "/state").c_str(), 0755);
	mkdir((dataRoot + "/state/keyring").c_str(), 0700);
	uint8_t seed[32];
	RNG.rand(seed, sizeof seed);
	f = fopen(path.c_str(), "wb");
	if(!f) return false;
	fwrite(seed, 1, 32, f);
	fclose(f);
	chmod(path.c_str(), 0600);
	std::memcpy(out, seed, 32);
	for(size_t i = 0; i < sizeof seed; i++) seed[i] = 0;
	return true;
}

static bool
keyringSalt(const std::string &dataRoot, uint8_t out[32])
{
	std::string dir = dataRoot + "/state/keyring";
	std::string path = dir + "/ns.salt";
	FILE *f = fopen(path.c_str(), "rb");
	if(f) {
		size_t n = fread(out, 1, 32, f);
		fclose(f);
		if(n == 32) return true;
	}
	mkdir((dataRoot + "/state").c_str(), 0700);
	mkdir(dir.c_str(), 0700);
	uint8_t fresh[32];
	RNG.rand(fresh, sizeof fresh);
	f = fopen(path.c_str(), "wb");
	if(!f) return false;
	fwrite(fresh, 1, 32, f);
	fclose(f);
	chmod(path.c_str(), 0600);
	for(int i = 0; i < 32; i++) out[i] = fresh[i], fresh[i] = 0;
	return true;
}

} // namespace

extern "C" extern "C" int
factotum_keyring_salt(const char *dataRoot, uint8_t out[32])
{
	if(!dataRoot || !out) return -1;
	return keyringSalt(dataRoot, out) ? 0 : -1;
}

extern "C" int
factotum_keyring_owner_seed(const char *dataRoot, uint8_t out[32])
{
	if(!dataRoot || !out) return -1;
	return keyringSeed(dataRoot, out) ? 0 : -1;
}

namespace {

/* ------------------------------------------------------------------ */
/* The service                                                         */

const char *STATUS_OK = "ok\n";
const char *PREFIX = "factotum/";
const size_t PREFIX_LEN = 9;

class FactotumService {
public:
	explicit FactotumService(const std::string &dataRoot) : _dataRoot(dataRoot) {}

	~FactotumService() { closeAll(); }

	/* ---- File-device seam ---------------------------------------- */

	int stat(const char *rel, unsigned int *size, int *dir)
	{
		std::string tail;
		Session *s = resolvePath(rel, tail);
		if(!s) return -1;
		if(tail == "clone") {
			*size = 3;
			*dir = 0;
			return 0;
		}
		if(tail == "ctl") {
			*size = (unsigned int)ctlListing().size();
			*dir = 0;
			return 0;
		}
		if(!s->used) return -1;
		/* session file: "NN/ctl" or "NN/data" */
		if(tail.compare(2, 4, "/ctl") == 0) {
			*size = (unsigned int)s->status.size();
		} else {
			*size = (unsigned int)(s->output.size() - s->outCursor);
		}
		*dir = 0;
		return 0;
	}

	unsigned int read(const char *rel, uint8_t *dest, unsigned int len)
	{
		std::string tail;
		Session *s = resolvePath(rel, tail);
		if(!s) return 0;
		if(tail == "clone") {
			/* each read allocates a fresh session (Plan 9 clone semantics) */
			std::string sid = clone();
			if(sid.empty()) return 0; /* err busy surfaces as EOF */
			std::string out = sid + "\n";
			return copyOut(dest, len, (const uint8_t *)out.data(), out.size());
		}
		if(tail == "ctl") {
			std::string line = ctlListing();
			return copyOut(dest, len, (const uint8_t *)line.data(), line.size());
		}
		if(!s->used) return 0;
		if(tail.compare(2, 4, "/ctl") == 0) {
			std::string line = s->status;
			s->statusFresh = false;
			return copyOut(dest, len, (const uint8_t *)line.data(), line.size());
		}
		if(tail.compare(2, 5, "/data") == 0) {
			/* finalize on first read, then stream the output */
			if(!s->finalized && s->state == S_STARTED) finalize(s);
			if(!s->finalized) return 0;
			size_t avail = s->output.size() - s->outCursor;
			size_t n = len < avail ? len : avail;
			std::memcpy(dest, s->output.data() + s->outCursor, n);
			s->outCursor += n;
			if(s->outCursor >= s->output.size()) {
				zeroize(s->output);
				s->outCursor = 0;
			}
			return (unsigned int)n;
		}
		return 0;
	}

	unsigned int write(const char *rel, const uint8_t *src, unsigned int len, uint8_t flags)
	{
		std::string tail;
		Session *s = resolvePath(rel, tail);
		if(!s) return 0;
		if(tail == "clone" || tail == "ctl") return 0; /* read-only */
		if(!s->used) return 0;
		if(tail.compare(2, 4, "/ctl") == 0) {
			if(flags & 0x01) s->pendingCmd.append((const char *)src, len);
			else s->pendingCmd.assign((const char *)src, len);
			consumeCtl(s);
			return len;
		}
		if(tail.compare(2, 5, "/data") == 0) {
			if(s->state != S_STARTED) {
				s->status = "err state\n";
				s->statusFresh = true;
				return 0;
			}
			if(!(flags & 0x01)) {
				/* replace-on-write re-arms the finalize */
				zeroize(s->input);
				zeroize(s->output);
				s->outCursor = 0;
				s->finalized = false;
			}
			if(s->input.size() + len > FT_MAX_INPUT) {
				s->status = "err bad-length\n";
				s->statusFresh = true;
				return 0;
			}
			s->input.insert(s->input.end(), src, src + len);
			return len;
		}
		return 0;
	}

	int unlink(const char *rel)
	{
		(void)rel;
		return 0; /* nothing under factotum/ is deletable */
	}

private:
	enum { FT_MAX_INPUT = 16384, FT_MAX_SID = 256 };

	Session _sessions[FT_MAX_SID];
	int _nextSid = 0;
	std::string _dataRoot;
	bool _keysLoaded = false;
	uint8_t _edSeed[32], _edPub[32];
	Bytes _identityHash; /* 32 bytes: SHA-256 of the signing key */
	Bytes _identityPub;      /* 32 bytes: the Ed25519 public key */

	/* ---- keys ------------------------------------------------------ */

	void loadKeys()
	{
		if(_keysLoaded) return;
		_keysLoaded = true;
		uint8_t seed[32];
		if(!keyringSeed(_dataRoot, seed)) return;
		std::memcpy(_edSeed, seed, 32);
		Ed25519::derivePublicKey(_edPub, _edSeed);
		/* the issuer hash: SHA-256 of the signing key; the dacar proto
		   lands with the shared engine's Dacar stack */
		SHA256 sha256;
		uint8_t hash[SHA256::HASH_SIZE];
		sha256.update(_edPub, 32);
		sha256.finalize(hash, SHA256::HASH_SIZE);
		_identityHash.assign(hash, hash + 32);
		_identityPub.assign(_edPub, _edPub + 32);
		for(size_t i = 0; i < sizeof seed; i++) seed[i] = 0;
	}

	/* the aead master key: 32 bytes at state/keyring/master.key (host-internal,
   outside every ROM-visible tree — SPEC.md §3), created
	   on first use (CryptoLib RNG) */
	bool masterKey(uint8_t out[32]) { return hostMasterKey(_dataRoot, out); }

	/* per-store key: HKDF-SHA256(master, salt=store name, info) */
	bool storeKey(const std::string &store, uint8_t out[32])
	{
		return hostStoreKey(_dataRoot, store, out);
	}

	/* the dacar proto lands with the shared engine's Dacar stack
	   (messaging-reticulum); the SolarOS build registers ed25519 and
	   aead and answers dacar with err bad-proto meanwhile. */

	/* ---- sessions --------------------------------------------------- */

	std::string clone()
	{
		for(int i = 0; i < FT_MAX_SID; i++) {
			int candidate = (_nextSid + i) % FT_MAX_SID;
			Session &s = _sessions[candidate];
			if(!s.used) {
				s = Session();
				s.used = 1;
				_nextSid = (candidate + 1) % FT_MAX_SID;
				char buf[3];
				snprintf(buf, sizeof buf, "%02x", candidate);
				return std::string(buf);
			}
		}
		return std::string(); /* busy */
	}

	void closeAll()
	{
		for(int i = 0; i < FT_MAX_SID; i++) {
			zeroize(_sessions[i].input);
			zeroize(_sessions[i].output);
			_sessions[i] = Session();
		}
	}

	/* resolvePath: rel is a live factotum/ path; *s is the session slot
	   for session files, slot 0 (possibly unused) for the top files */
	Session *resolvePath(const char *rel, std::string &tail)
	{
		tail.clear();
		if(std::strncmp(rel, PREFIX, PREFIX_LEN) != 0) return NULL;
		tail = rel + PREFIX_LEN;
		if(tail == "clone" || tail == "ctl") return &_sessions[0];
		/* session files: "<id>/ctl" or "<id>/data" (id = 2 hex digits,
		   path traversal impossible by construction: no '.', '/', or
		   non-hex characters survive this parse) */
		if((tail.size() == 6 || tail.size() == 7) && tail[2] == '/') {
			std::string leaf = tail.substr(3);
			if(leaf != "ctl" && leaf != "data") return NULL;
			if(!isxdigit((unsigned char)tail[0]) || !isxdigit((unsigned char)tail[1]))
				return NULL;
			int sid = (int)std::strtol(tail.substr(0, 2).c_str(), NULL, 16);
			return &_sessions[sid];
		}
		return NULL;
	}

	unsigned int copyOut(uint8_t *dest, unsigned int len, const uint8_t *src, size_t n)
	{
		size_t take = len < n ? len : n;
		std::memcpy(dest, src, take);
		return (unsigned int)take;
	}

	/* ---- ctl --------------------------------------------------------- */

	/* factotum/ctl: the ndb capability listing visible to this ROM */
	std::string ctlListing()
	{
		loadKeys();
		std::string user = hex(_identityHash.data(), _identityHash.size());
		std::string out;
		out += "proto=ed25519 role=sign user=" + user + "\n";
		out += "proto=ed25519 role=verify\n";
		out += "proto=dacar role=attenuate user=" + user + "\n";
		out += "proto=dacar role=verify\n";
		return out;
	}

	/* a ctl write: execute each pending command line */
	void consumeCtl(Session *s)
	{
		size_t nl;
		while((nl = s->pendingCmd.find('\n')) != std::string::npos) {
			std::string line = s->pendingCmd.substr(0, nl);
			s->pendingCmd.erase(0, nl + 1);
			runCommand(s, line);
		}
	}

	void runCommand(Session *s, const std::string &line)
	{
		std::map<std::string, std::string> attrs;
		bool isStart = false, isReset = false, isClose = false;
		size_t p = 0;
		while(p < line.size()) {
			size_t e = line.find(' ', p);
			if(e == std::string::npos) e = line.size();
			std::string tok = line.substr(p, e - p);
			p = e + 1;
			if(tok.empty()) continue;
			size_t eq = tok.find('=');
			if(eq == std::string::npos) {
				if(tok == "start") isStart = true;
				else if(tok == "reset") isReset = true;
				else if(tok == "close") isClose = true;
				continue;
			}
			attrs[tok.substr(0, eq)] = tok.substr(eq + 1);
		}
		if(isClose) {
			zeroize(s->input);
			zeroize(s->output);
			s->used = 0;
			s->state = S_INIT;
			s->status = STATUS_OK;
			s->statusFresh = true;
			return;
		}
		if(isReset) {
			zeroize(s->input);
			zeroize(s->output);
			s->outCursor = 0;
			s->finalized = false;
			s->status = STATUS_OK;
			s->statusFresh = true;
			return;
		}
		if(isStart) {
			s->attrs = attrs;
			s->proto = attrs.count("proto") ? attrs["proto"] : "";
			s->role = attrs.count("role") ? attrs["role"] : "";
			zeroize(s->input);
			zeroize(s->output);
			s->outCursor = 0;
			s->finalized = false;
			if(!validStart(s->proto, s->role)) {
				s->state = S_INIT;
				s->status = "err bad-proto\n";
				s->statusFresh = true;
				return;
			}
			s->state = S_STARTED;
			s->status = STATUS_OK;
			s->statusFresh = true;
			return;
		}
		s->status = "err bad-param\n";
		s->statusFresh = true;
	}

	static bool validStart(const std::string &proto, const std::string &role)
	{
		if(proto == "ed25519") return role == "sign" || role == "verify";
		if(proto == "aead") return role == "encrypt" || role == "decrypt";
		/* lxmf-paper: registered in the spec but not yet implemented by
		   this native host (the LXMF paper packet format is not vendored
		   for C++ yet); ROMs see err bad-proto and degrade — never a
		   silent reinterpretation of a registered name */
		return false;
	}

	/* ---- finalize: the crypto ops ------------------------------------ */

	void fail(Session *s, const char *reason)
	{
		zeroize(s->input);
		zeroize(s->output);
		s->outCursor = 0;
		s->status = std::string("err ") + reason + "\n";
		s->statusFresh = true;
	}

	void okStatus(Session *s, const std::string &suffix = "")
	{
		s->status = suffix.empty() ? STATUS_OK : ("ok " + suffix + "\n");
		s->statusFresh = true;
	}

	void finalize(Session *s)
	{
		if(s->finalized) return;
		s->finalized = true;
		std::vector<uint8_t> input;
		input.swap(s->input);
		if(s->proto == "ed25519") opEd25519(s, s->attrs, input);
		else if(s->proto == "aead") opAead(s, s->attrs, input);
		else fail(s, "bad-proto");
		zeroize(input);
	}

	std::string modeOf(const std::map<std::string, std::string> &attrs)
	{
		std::map<std::string, std::string>::const_iterator it = attrs.find("mode");
		return it == attrs.end() ? std::string("digest") : it->second;
	}

	void opEd25519(Session *s, const std::map<std::string, std::string> &attrs,
	    std::vector<uint8_t> &input)
	{
		loadKeys();
		const std::string mode = modeOf(attrs);
		if(s->role == "sign") {
			/* user=<id_or_alias>: only the host's own identity exists */
			std::map<std::string, std::string>::const_iterator u = attrs.find("user");
			if(u != attrs.end() && u->second != "user" &&
			    u->second != hex(_identityHash.data(), _identityHash.size())) {
				fail(s, "cap-denied");
				return;
			}
			std::vector<uint8_t> message;
			if(mode == "digest") {
				if(input.size() != 32) { fail(s, "bad-length"); return; }
				message = input;
			} else if(mode == "stream") {
				SHA256 sha;
				sha.update(input.data(), input.size());
				message.resize(SHA256::HASH_SIZE);
				sha.finalize(message.data(), SHA256::HASH_SIZE);
			} else if(mode == "raw") {
				if(input.size() > 4096) { fail(s, "bad-length"); return; }
				message = input;
			} else { fail(s, "bad-param"); return; }
			uint8_t sig[64];
			Ed25519::sign(sig, _edSeed, _edPub, message.data(), message.size());
			zeroize(message);
			s->output.assign(sig, sig + sizeof sig);
			okStatus(s);
			return;
		}
		/* verify */
		std::map<std::string, std::string>::const_iterator p = attrs.find("pub");
		if(p == attrs.end()) { fail(s, "bad-param"); return; }
		std::vector<uint8_t> pub;
		if(!unhex(p->second, pub) || pub.size() != 32) { fail(s, "bad-param"); return; }
		if(input.size() < 64) { fail(s, "bad-length"); return; }
		const uint8_t *sig = input.data();
		std::vector<uint8_t> message;
		if(mode == "digest") {
			if(input.size() != 96) { fail(s, "bad-length"); return; }
			message.assign(input.begin() + 64, input.end());
		} else if(mode == "stream") {
			SHA256 sha;
			sha.update(input.data() + 64, input.size() - 64);
			message.resize(SHA256::HASH_SIZE);
			sha.finalize(message.data(), SHA256::HASH_SIZE);
		} else if(mode == "raw") {
			if(input.size() - 64 > 4096) { fail(s, "bad-length"); return; }
			message.assign(input.begin() + 64, input.end());
		} else { fail(s, "bad-param"); return; }
		bool valid = Ed25519::verify(sig, pub.data(), message.data(), message.size());
		zeroize(message);
		if(!valid) { fail(s, "bad-sig"); return; }
		okStatus(s);
	}

	void opAead(Session *s, const std::map<std::string, std::string> &attrs,
	    std::vector<uint8_t> &input)
	{
		std::map<std::string, std::string>::const_iterator st = attrs.find("store");
		if(st == attrs.end() || st->second.empty()) { fail(s, "bad-param"); return; }
		std::map<std::string, std::string>::const_iterator cx = attrs.find("context");
		std::vector<uint8_t> ad;
		if(cx != attrs.end() && !unhex(cx->second, ad)) { fail(s, "bad-param"); return; }
		/* blob: magic "VLT1" | suite 0x01 (AES-256-GCM) | store-len u8 |
		   store | ad-len u16 BE | ad | nonce(12) | ciphertext+tag(16) */
		if(s->role == "encrypt") {
			uint8_t *blob = NULL;
			size_t bn = 0;
			if(!factotum_aead_seal(_dataRoot.c_str(), st->second.c_str(),
			    ad.empty() ? NULL : ad.data(), ad.size(), input.data(), input.size(),
			    &blob, &bn)) {
				fail(s, "state");
				return;
			}
			s->output.assign(blob, blob + bn);
			free(blob);
			okStatus(s);
			return;
		}
		/* decrypt: the declared store must match the requested key, and
		   the caller's context must match the AD bound at encrypt time */
		{
			uint8_t *pt = NULL;
			size_t pn = 0;
			if(!factotum_aead_open(_dataRoot.c_str(), st->second.c_str(),
			    ad.empty() ? NULL : ad.data(), ad.size(), input.data(), input.size(),
			    &pt, &pn)) {
				fail(s, "decrypt-failed");
				return;
			}
			s->output.assign(pt, pt + pn);
			free(pt);
			okStatus(s);
		}
	}
};

FactotumService *
serviceOf(void *handle)
{
	return static_cast<FactotumService *>(handle);
}

/* ---- C thunks for the UxnSynthetic vtable -------------------------- */

int
ft_stat(void *ctx, const char *rel, unsigned int *size, int *dir)
{
	return serviceOf(ctx)->stat(rel, size, dir);
}

unsigned int
ft_read(void *ctx, const char *rel, Uint8 *dest, unsigned int len)
{
	return serviceOf(ctx)->read(rel, dest, len);
}

unsigned int
ft_write(void *ctx, const char *rel, const Uint8 *src, unsigned int len, Uint8 flags)
{
	return serviceOf(ctx)->write(rel, src, len, flags);
}

int
ft_remove(void *ctx, const char *rel)
{
	return serviceOf(ctx)->unlink(rel);
}

UxnSynthetic theVtable = { NULL, ft_stat, ft_read, ft_write, ft_remove };

} // namespace

extern "C" void *
factotum_new(const char *dataRoot)
{
	FactotumService *svc = new FactotumService(dataRoot ? dataRoot : ".");
	theVtable.ctx = svc;
	return svc;
}

extern "C" void
factotum_free(void *handle)
{
	delete serviceOf(handle);
	theVtable.ctx = NULL;
}

extern "C" const struct UxnSynthetic *
factotum_vtable(void)
{
	return &theVtable;
}

/* ---- host-facing at-rest seal/open (factotum-like.md §4.4 aead) --- */
/* The same VLT1 blob format and per-store key derivation the ROM-facing
 * proto uses, callable without a service handle: the context engine
 * (context.md §4.1) persists its store as ciphertext through these.
 * ad (additional data) is optional; a non-NULL ad must match at open. */
extern "C" int
factotum_aead_seal(const char *dataRoot, const char *store,
    const uint8_t *ad, size_t adn, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn)
{
	if(!dataRoot || !store || !in || !out || !outn) return 0;
	try {
		uint8_t key[32];
		if(!hostStoreKey(dataRoot, store, key)) return 0;
		uint8_t nonce[12];
		RNG.rand(nonce, sizeof nonce);
		std::vector<uint8_t> header;
		header.push_back('V'); header.push_back('L'); header.push_back('T'); header.push_back('1');
		header.push_back(0x01);
		header.push_back((uint8_t)strlen(store));
		header.insert(header.end(), store, store + strlen(store));
		header.push_back((uint8_t)(adn >> 8));
		header.push_back((uint8_t)(adn & 0xff));
		if(adn) header.insert(header.end(), ad, ad + adn);
		GCM<AES256> gcm;
		gcm.setKey(key, 32);
		gcm.setIV(nonce, sizeof nonce);
		gcm.addAuthData(header.data(), header.size());
		std::vector<uint8_t> ct(n);
		gcm.encrypt(ct.data(), in, n);
		uint8_t tag[16];
		gcm.computeTag(tag, sizeof tag);
		std::vector<uint8_t> blob;
		blob.reserve(header.size() + sizeof nonce + ct.size() + sizeof tag);
		blob.insert(blob.end(), header.begin(), header.end());
		blob.insert(blob.end(), nonce, nonce + sizeof nonce);
		blob.insert(blob.end(), ct.begin(), ct.end());
		blob.insert(blob.end(), tag, tag + sizeof tag);
		for(int i = 0; i < 32; i++) key[i] = 0;
		*out = (uint8_t *)malloc(blob.size());
		if(!*out) return 0;
		std::memcpy(*out, blob.data(), blob.size());
		*outn = blob.size();
		return 1;
	} catch(...) {
		return 0;
	}
}

extern "C" int
factotum_aead_open(const char *dataRoot, const char *store,
    const uint8_t *ad, size_t adn, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn)
{
	if(!dataRoot || !store || !in || !out || !outn) return 0;
	try {
		if(n < 4 + 1 + 1 + 2 + 12 + 16 ||
		    std::memcmp(in, "VLT1", 4) != 0 || in[4] != 0x01)
			return 0;
		size_t o = 5;
		uint8_t storeLen = in[o++];
		if(o + storeLen + 2 > n) return 0;
		std::string blobStore((const char *)&in[o], storeLen);
		o += storeLen;
		/* the declared store must match the requested key */
		if(blobStore != store) return 0;
		uint16_t adLen = (uint16_t)((in[o] << 8) | in[o + 1]);
		o += 2;
		if(o + adLen + 12 + 16 > n) return 0;
		/* the caller's context must match the AD bound at encrypt time */
		if(adLen != adn || (adLen && std::memcmp(ad, &in[o], adLen) != 0))
			return 0;
		std::vector<uint8_t> header(in, in + o + adLen);
		const uint8_t *nonce = &in[o + adLen];
		size_t ctLen = n - (o + adLen) - 12 - 16;
		const uint8_t *ct = nonce + 12;
		const uint8_t *tag = ct + ctLen;
		uint8_t key[32];
		if(!hostStoreKey(dataRoot, blobStore, key)) return 0;
		GCM<AES256> gcm;
		gcm.setKey(key, 32);
		gcm.setIV(nonce, 12);
		gcm.addAuthData(header.data(), header.size());
		std::vector<uint8_t> pt(ctLen);
		gcm.decrypt(pt.data(), ct, ctLen);
		bool okTag = gcm.checkTag(tag, 16);
		for(int i = 0; i < 32; i++) key[i] = 0;
		if(!okTag) return 0;
		*out = (uint8_t *)malloc(ctLen ? ctLen : 1);
		if(!*out) return 0;
		if(ctLen) std::memcpy(*out, pt.data(), ctLen);
		*outn = ctLen;
		return 1;
	} catch(...) {
		return 0;
	}
}
