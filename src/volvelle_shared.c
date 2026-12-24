/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_shared.c — the pure helpers of volvelle_solaros.h. */
#include "volvelle_solaros.h"

#include <string.h>
#include "volvelle_compat.h"

bool
volvelle_slug_valid(const char *slug)
{
	size_t length = 0;
	if(!slug || !*slug) return false;
	for(; *slug; ++slug, ++length) {
		const char c = *slug;
		if(length >= 10) return false;
		if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '-'))
			return false;
	}
	return length > 0;
}

bool
volvelle_spool_seq_name(uint32_t seq, char *out, size_t capacity)
{
	if(!out || capacity < VOLVELLE_SPOOL_SEQ_DIGITS + 5 || seq > 99999999u)
		return false;
	{
		sp_buf_t buf = { out, capacity, 0 };
		sp_putu(&buf, seq, 8);
		sp_puts(&buf, ".msg");
	}
	return true;
}

bool
volvelle_spool_message_complete(const char *bytes, size_t length)
{
	size_t offset = 0, headers = 0;
	bool body = false, ended = false;
	if(!bytes || length > VOLVELLE_SPOOL_MESSAGE_MAX || !length) return false;
	while(offset < length) {
		const char *line = bytes + offset;
		const char *end = sp_memchr(line, '\n', length - offset);
		size_t size = end ? (size_t)(end - line) : length - offset;
		if(!end) return false; /* every line, including --end--, ends in LF */
		offset += size + 1;
		if(ended) return false; /* --end-- is the final line */
		if(!body) {
			if(size == 0) {
				body = true;
				continue;
			}
			{
				const char *colon = sp_memchr(line, ':', size);
				if(!colon || colon == line) return false;
				++headers;
				if(headers > VOLVELLE_SPOOL_HEADER_MAX) return false;
			}
		} else {
			if(size != 7 || memcmp(line, "--end--", 7) != 0) continue;
			ended = true;
		}
	}
	return ended && headers > 0;
}

bool
volvelle_path_contains(const char *root, const char *candidate)
{
	size_t root_length;
	if(!root || !candidate) return false;
	root_length = strlen(root);
	while(root_length > 1 && root[root_length - 1] == '/') --root_length;
	if(sp_strncmp(candidate, root, root_length) != 0) return false;
	if(candidate[root_length] != '\0' && candidate[root_length] != '/') return false;
	/* Reject any ".." segment: the callers hand the resolver output back
	 * in, so a literal ".." means an unnormalized escape attempt. */
	{
		const char *it = candidate;
		while((it = sp_strstr(it, "..")) != NULL) {
			const bool left_ok = it == candidate || it[-1] == '/';
			const char right = it[2];
			if(left_ok && (right == '\0' || right == '/')) return false;
			it += 2;
		}
	}
	return true;
}
