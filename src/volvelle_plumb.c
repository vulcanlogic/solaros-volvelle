/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_plumb.c — the sys/plumb seam. */
#include "volvelle_plumb.h"

#include <stdio.h>
#include <string.h>
#include "volvelle_solaros.h"

const char *const volvelle_plumb_transport_keys[] = {
	"to", "src", "id", "wdir", "focus",
};
const size_t volvelle_plumb_transport_key_count =
	sizeof(volvelle_plumb_transport_keys) / sizeof(volvelle_plumb_transport_keys[0]);

/* Reserved open-request keys, in the pinned serialization order. */
static const char *const reserved_keys[] = {
	"path", "cursor", "line", "col", "page", "mode",
};
static const size_t reserved_key_count =
	sizeof(reserved_keys) / sizeof(reserved_keys[0]);

static bool
key_char_ok(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

static bool
value_char_ok(char c)
{
	return (unsigned char)c >= 0x20 && (unsigned char)c != 0x7f;
}

static bool
is_transport_key(const char *key)
{
	for(size_t i = 0; i < volvelle_plumb_transport_key_count; ++i)
		if(strcmp(key, volvelle_plumb_transport_keys[i]) == 0) return true;
	return false;
}

static bool
is_reserved_key(const char *key)
{
	for(size_t i = 0; i < reserved_key_count; ++i)
		if(strcmp(key, reserved_keys[i]) == 0) return true;
	return false;
}

static void
copy_span(char *out, size_t capacity, size_t *length, const char *from, size_t size)
{
	if(!out) {
		*length += size;
		return;
	}
	const size_t room = *length < capacity ? capacity - *length : 0;
	const size_t copy = size < room ? size : room;
	memcpy(out + *length, from, copy);
	*length += size;
}

bool
volvelle_plumb_parse(const char *bytes, size_t length,
	volvelle_plumb_message_t *message)
{
	size_t offset = 0;
	if(!bytes || !message || length > VOLVELLE_PLUMB_MESSAGE_MAX) return false;
	message->length = 0;
	message->header_count = 0;
	message->body = NULL;
	message->body_length = 0;
	while(offset < length) {
		const char *line = bytes + offset;
		const char *newline = memchr(line, '\n', length - offset);
		const size_t size = newline ? (size_t)(newline - line) : length - offset;
		size_t trimmed = size;
		offset += size + (newline ? 1 : 0);
		/* Strip a trailing carriage return from CRLF producers. */
		if(trimmed && line[trimmed - 1] == '\r') --trimmed;
		if(!trimmed) break; /* the blank line ends the header block */
		if(message->header_count >= VOLVELLE_PLUMB_HEADER_MAX) return false;
		{
			const char *colon = memchr(line, ':', trimmed);
			if(!colon) return false;
			const size_t key_length = (size_t)(colon - line);
			size_t value_offset = (size_t)(colon - line) + 1;
			size_t value_length = trimmed - value_offset;
			/* Tolerate one space or tab after the colon, then trim. */
			while(value_length && (line[value_offset] == ' ' ||
				line[value_offset] == '\t')) {
				++value_offset;
				--value_length;
			}
			while(value_length && (line[value_offset + value_length - 1] == ' ' ||
				line[value_offset + value_length - 1] == '\t'))
				--value_length;
			if(!key_length || key_length > VOLVELLE_PLUMB_KEY_MAX ||
				value_length > VOLVELLE_PLUMB_VALUE_MAX)
				return false;
			for(size_t i = 0; i < key_length; ++i)
				if(!key_char_ok(line[i])) return false;
			for(size_t i = 0; i < value_length; ++i)
				if(!value_char_ok(line[value_offset + i])) return false;
			/* Duplicate keys reject. */
			for(size_t i = 0; i < message->header_count; ++i) {
				if(strlen(message->headers[i].key) == key_length &&
					memcmp(message->headers[i].key, line, key_length) == 0)
					return false;
			}
			{
				volvelle_plumb_header_t *header =
					&message->headers[message->header_count++];
				char *cursor = message->storage + message->length;
				memcpy(cursor, line, key_length);
				cursor[key_length] = '\0';
				header->key = cursor;
				message->length += key_length + 1;
				{
					char *value_cursor = message->storage + message->length;
					memcpy(value_cursor, line + value_offset, value_length);
					value_cursor[value_length] = '\0';
					header->value = value_cursor;
					message->length += value_length + 1;
				}
			}
		}
	}
	message->body = bytes + offset;
	message->body_length = length - offset;
	/* The body copy keeps its verbatim bytes, NUL-safe through length. */
	if(message->body_length) {
		memcpy(message->storage + message->length, message->body,
			message->body_length);
		message->body = message->storage + message->length;
		message->length += message->body_length;
	}
	return true;
}

const char *
volvelle_plumb_find(const volvelle_plumb_message_t *message, const char *key)
{
	if(!message || !key) return NULL;
	for(size_t i = 0; i < message->header_count; ++i)
		if(strcmp(message->headers[i].key, key) == 0)
			return message->headers[i].value;
	return NULL;
}

volvelle_plumb_status_t
volvelle_plumb_open_request(const volvelle_plumb_message_t *message,
	char *out, size_t capacity, size_t *length)
{
	if(!message || !length) return VOLVELLE_PLUMB_TOO_LONG;
	*length = 0;
	/* Reserved keys first, in the pinned order. */
	for(size_t rank = 0; rank < reserved_key_count; ++rank) {
		for(size_t i = 0; i < message->header_count; ++i) {
			if(strcmp(message->headers[i].key, reserved_keys[rank]) != 0)
				continue;
			copy_span(out, capacity, length, reserved_keys[rank],
				strlen(reserved_keys[rank]));
			copy_span(out, capacity, length, ":", 1);
			copy_span(out, capacity, length, message->headers[i].value,
				strlen(message->headers[i].value));
			copy_span(out, capacity, length, "\n", 1);
		}
	}
	/* Other app-facing keys in first-appearance order. */
	for(size_t i = 0; i < message->header_count; ++i) {
		if(is_reserved_key(message->headers[i].key)) continue;
		if(is_transport_key(message->headers[i].key)) continue;
		copy_span(out, capacity, length, message->headers[i].key,
			strlen(message->headers[i].key));
		copy_span(out, capacity, length, ":", 1);
		copy_span(out, capacity, length, message->headers[i].value,
			strlen(message->headers[i].value));
		copy_span(out, capacity, length, "\n", 1);
	}
	copy_span(out, capacity, length, "\n", 1);
	if(message->body_length)
		copy_span(out, capacity, length, message->body, message->body_length);
	if(*length > capacity) return VOLVELLE_PLUMB_TOO_LONG;
	return VOLVELLE_PLUMB_SERIALIZED;
}

bool
volvelle_plumb_rom_path(const char *workspace_root, const char *rom_path,
	char *out, size_t capacity)
{
	char joined[512];
	size_t in = 0, out_index = 0;
	if(!workspace_root || !rom_path || !out || !capacity) return false;
	/* Join first: a ROM-space path is workspace-rooted, a relative path
	 * stays relative for the resolver's wdir join. */
	if(rom_path[0] == '/') {
		if(snprintf(joined, sizeof(joined), "%s%s", workspace_root, rom_path) < 0)
			return false;
	} else if(snprintf(joined, sizeof(joined), "%s", rom_path) < 0)
		return false;
	/* Lexical normalization on the join result: collapse '/' runs and
	 * drop '.' segments; '..' then fails containment. */
	while(joined[in] && in < sizeof(joined) - 1) {
		if(joined[in] == '/') {
			if(!out_index || joined[out_index - 1] != '/')
				joined[out_index++] = '/';
			++in;
			continue;
		}
		if(joined[in] == '.' && (in == 0 || joined[in - 1] == '/') &&
			(joined[in + 1] == '/' || !joined[in + 1])) {
			in += joined[in + 1] ? 2 : 1;
			continue;
		}
		joined[out_index++] = joined[in++];
	}
	joined[out_index] = '\0';
	if(rom_path[0] == '/' && !volvelle_path_contains(workspace_root, joined))
		return false;
	if(snprintf(out, capacity, "%s", joined) < 0) return false;
	return true;
}
