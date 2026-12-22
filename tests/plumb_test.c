/* SPDX-License-Identifier: EUPL-1.2 */
/* plumb_test — the sys/plumb seam: parsing, the open-request
 * re-serialization order, and the workspace-rooted path translation. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "volvelle_plumb.h"
#include "volvelle_plumb.h"
#include "volvelle_solaros.h"

int
main(void)
{
	volvelle_plumb_message_t message;
	char out[1024];
	size_t length = 0;

	/* Parse: keys, the tolerated space after the colon, the body. */
	assert(volvelle_plumb_parse("to: edit\nsrc: shell\nid: k3f9\npath: todo.md\n\noptional body\n",
		strlen("to: edit\nsrc: shell\nid: k3f9\npath: todo.md\n\noptional body\n"), &message));
	assert(message.header_count == 4);
	assert(strcmp(volvelle_plumb_find(&message, "to"), "edit") == 0);
	assert(strcmp(volvelle_plumb_find(&message, "id"), "k3f9") == 0);
	assert(message.body_length == strlen("optional body\n"));
	/* No `to:` header: the resolver falls back to url/path. */
	assert(volvelle_plumb_find(&message, "url") == NULL);

	/* CRLF tolerance and trailing-carriage stripping. */
	assert(volvelle_plumb_parse("to: edit\r\npath: a.md\r\n", strlen("to: edit\r\npath: a.md\r\n"), &message));
	assert(strcmp(volvelle_plumb_find(&message, "path"), "a.md") == 0);

	/* Duplicate keys reject. */
	assert(!volvelle_plumb_parse("to: edit\nto: reader\n", strlen("to: edit\nto: reader\n"), &message));
	/* Control characters in values reject. */
	assert(!volvelle_plumb_parse("to: ed\x01it\n", strlen("to: ed\x01it\n"), &message));
	/* Overlong keys and values reject. */
	{
		char long_key[300];
		memset(long_key, 'a', sizeof(long_key) - 1);
		long_key[sizeof(long_key) - 1] = '\0';
		char message_text[600];
		snprintf(message_text, sizeof(message_text), "%s: x\n", long_key);
		assert(!volvelle_plumb_parse(message_text, strlen(message_text), &message));
	}

	/* The open request: transport keys stripped, reserved keys first in
	 * the pinned order, other keys in first-appearance order, blank
	 * line, then the body verbatim. */
	assert(volvelle_plumb_parse("src: shell\nmode: text\npath: todo.md\nline: 4\nto: edit\nfocus: yes\n\nbody line\n",
		strlen("src: shell\nmode: text\npath: todo.md\nline: 4\nto: edit\nfocus: yes\n\nbody line\n"), &message));
	assert(volvelle_plumb_open_request(&message, out, sizeof(out), &length) ==
		VOLVELLE_PLUMB_SERIALIZED);
	out[length] = '\0';
	assert(strcmp(out,
		"path:todo.md\nline:4\nmode:text\n\nbody line\n") == 0);
	/* col without line is the resolver's rejection; here only the
	 * order matters: col sorts after line among reserved keys. */
	assert(volvelle_plumb_parse("col: 2\nline: 4\n", strlen("col: 2\nline: 4\n"), &message));
	assert(volvelle_plumb_open_request(&message, out, sizeof(out), &length) ==
		VOLVELLE_PLUMB_SERIALIZED);
	out[length] = '\0';
	assert(strcmp(out, "line:4\ncol:2\n\n") == 0);

	/* ROM-space path translation: workspace-rooted, then containment. */
	{
		char host_path[512];
		assert(volvelle_plumb_rom_path("/volvelle/apps/edit", "/notes/todo.md",
			host_path, sizeof(host_path)));
		assert(strcmp(host_path, "/volvelle/apps/edit/notes/todo.md") == 0);
		/* A relative path passes through for the resolver's wdir join. */
		assert(volvelle_plumb_rom_path("/volvelle/apps/edit", "todo.md",
			host_path, sizeof(host_path)));
		assert(strcmp(host_path, "todo.md") == 0);
		/* An escape through .. fails containment. */
		assert(!volvelle_plumb_rom_path("/volvelle/apps/edit", "/../sys/plumb",
			host_path, sizeof(host_path)));
		/* Dot segments collapse before the check. */
		assert(volvelle_plumb_rom_path("/volvelle/apps/edit", "/./notes/todo.md",
			host_path, sizeof(host_path)));
		assert(strcmp(host_path, "/volvelle/apps/edit/notes/todo.md") == 0);
	}

	return 0;
}
