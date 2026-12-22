/* SPDX-License-Identifier: EUPL-1.2 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <limits.h>

#include "frame_state.h"

/* sane frame bounds: big enough to be usable, small enough that a
   corrupt or hostile file cannot wedge the window off-screen */
#define FRAME_MIN 64
#define FRAME_MAX 10000
#define FRAME_POS_MAX 16384

static int
ctx_ok(const char *ctx)
{
	const char *p;
	if(!ctx || !ctx[0]) return 0;
	for(p = ctx; *p; p++)
		if(*p == '/' || *p == '.' && p[1] == '.') return 0;
	return 1;
}

static void
frame_path(char *out, size_t cap, const char *dir, const char *ctx)
{
	snprintf(out, cap, "%s/state/%s.json", dir, ctx);
}

int
frame_state_save(const char *dir, const char *ctx, int x, int y, int w, int h)
{
	char path[1200], tmp[1250];
	FILE *f;
	if(!ctx_ok(ctx) || w < FRAME_MIN || w > FRAME_MAX || h < FRAME_MIN || h > FRAME_MAX)
		return 0;
	{
		char statedir[1100];
		snprintf(statedir, sizeof statedir, "%s/state", dir);
		mkdir(statedir, 0755); /* EEXIST fine */
	}
	frame_path(path, sizeof path, dir, ctx);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	f = fopen(tmp, "w");
	if(!f) return 0;
	fprintf(f, "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}\n", x, y, w, h);
	if(fclose(f) != 0) {
		remove(tmp);
		return 0;
	}
	if(rename(tmp, path) != 0) {
		remove(tmp);
		return 0;
	}
	return 1;
}

int
frame_state_load(const char *dir, const char *ctx, int *x, int *y, int *w, int *h)
{
	char path[1200], buf[128];
	char *xp, *yp, *wp, *hp;
	FILE *f;
	if(!ctx_ok(ctx)) return 0;
	frame_path(path, sizeof path, dir, ctx);
	f = fopen(path, "r");
	if(!f) return 0;
	if(!fgets(buf, sizeof buf, f)) {
		fclose(f);
		return 0;
	}
	fclose(f);
	xp = strstr(buf, "\"x\":");
	yp = xp ? strstr(xp + 4, "\"y\":") : NULL;
	wp = yp ? strstr(yp + 4, "\"w\":") : NULL;
	hp = wp ? strstr(wp + 4, "\"h\":") : NULL;
	if(!xp || !yp || !wp || !hp) return 0;
	if(sscanf(xp + 4, "%d", x) != 1 || sscanf(yp + 4, "%d", y) != 1 ||
		sscanf(wp + 4, "%d", w) != 1 || sscanf(hp + 4, "%d", h) != 1)
		return 0;
	if(*w < FRAME_MIN || *w > FRAME_MAX || *h < FRAME_MIN || *h > FRAME_MAX)
		return 0;
	if(*x < -FRAME_POS_MAX || *x > FRAME_POS_MAX ||
		*y < -FRAME_POS_MAX || *y > FRAME_POS_MAX)
		return 0;
	return 1;
}
