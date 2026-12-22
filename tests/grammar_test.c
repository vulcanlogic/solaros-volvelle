/* SPDX-License-Identifier: EUPL-1.2 */
/* grammar_test — the slug grammar, the spool sequence filenames, and the
 * spool message completeness rule (utility.md §7.6). */
#include <assert.h>
#include <string.h>

#include "volvelle_solaros.h"

int
main(void)
{
	char name[16];

	/* Slug grammar: ^[a-z0-9-]{1,10}$. */
	assert(volvelle_slug_valid("edit"));
	assert(volvelle_slug_valid("notes"));
	assert(volvelle_slug_valid("a-b-c"));
	assert(!volvelle_slug_valid(""));
	assert(!volvelle_slug_valid("Edit"));
	assert(!volvelle_slug_valid("ed_itor"));
	assert(!volvelle_slug_valid("averylongslug")); /* 11 chars */
	assert(volvelle_slug_valid("0123456789"));   /* exactly 10 */

	/* Sequence filenames are the eight-digit counter plus .msg. */
	assert(volvelle_spool_seq_name(0, name, sizeof(name)));
	assert(strcmp(name, "00000000.msg") == 0);
	assert(volvelle_spool_seq_name(42, name, sizeof(name)));
	assert(strcmp(name, "00000042.msg") == 0);
	assert(!volvelle_spool_seq_name(100000000, name, sizeof(name)));

	/* A complete message: headers, blank line, body, --end--. */
	assert(volvelle_spool_message_complete(
		"id: 1\nschema: mail/imap\n\naccount: internet\nfolder: INBOX\n--end--\n",
		strlen("id: 1\nschema: mail/imap\n\naccount: internet\nfolder: INBOX\n--end--\n")));
	/* An empty body still needs headers, the blank line, and the end. */
	assert(volvelle_spool_message_complete("id: 2\n\n--end--\n", strlen("id: 2\n\n--end--\n")));
	/* Missing the terminator rejects. */
	assert(!volvelle_spool_message_complete("id: 3\n\nbody without end\n",
		strlen("id: 3\n\nbody without end\n")));
	/* A truncated terminator line rejects. */
	assert(!volvelle_spool_message_complete("id: 4\n\n--end--",
		strlen("id: 4\n\n--end--")));
	/* Nothing after --end-- accepts nothing. */
	assert(!volvelle_spool_message_complete("id: 5\n\n--end--\ntrailing\n",
		strlen("id: 5\n\n--end--\ntrailing\n")));
	/* Headers must be key:value; a headerless message rejects. */
	assert(!volvelle_spool_message_complete("no headers\n\n--end--\n",
		strlen("no headers\n\n--end--\n")));
	/* Empty messages reject. */
	assert(!volvelle_spool_message_complete("", 0));
	/* The 2048-byte bound rejects an oversized message. */
	{
		char big[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
		memset(big, 'x', sizeof(big));
		assert(!volvelle_spool_message_complete(big, sizeof(big)));
	}

	/* Path containment: the sandbox's lexical rule. */
	assert(volvelle_path_contains("/volvelle/apps/edit", "/volvelle/apps/edit/drafts/x.md"));
	assert(volvelle_path_contains("/volvelle/apps/edit", "/volvelle/apps/edit"));
	assert(!volvelle_path_contains("/volvelle/apps/edit", "/volvelle/apps/editor/x.md"));
	assert(!volvelle_path_contains("/volvelle/apps/edit", "/volvelle/sys/plumb"));
	assert(!volvelle_path_contains("/volvelle/apps/edit", "/volvelle/apps/edit/../sys/plumb"));

	return 0;
}
