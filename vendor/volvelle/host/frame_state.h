/* SPDX-License-Identifier: EUPL-1.2 */
/* Window frame persistence (app.md §7.4): the host restores window
   placement/size per app from the data root. State lives in
   <dir>/state/<ctx>.json as {"x":N,"y":N,"w":N,"h":N} — plain text,
   written atomically so a suspend mid-write never corrupts it. */
#ifndef VOLVELLE_FRAME_STATE_H
#define VOLVELLE_FRAME_STATE_H

/* Writes <dir>/state/<ctx>.json; returns 1 on success. Invalid ctx
   (empty, path separators) and unwritable state fail with 0. */
int frame_state_save(const char *dir, const char *ctx, int x, int y, int w, int h);

/* Reads <dir>/state/<ctx>.json into the out params; returns 1 when a
   sane frame was found, 0 for missing/corrupt/out-of-range state. */
int frame_state_load(const char *dir, const char *ctx, int *x, int *y, int *w, int *h);

#endif
