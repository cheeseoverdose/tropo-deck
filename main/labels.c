// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "labels.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIGALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#define BIGALLOC(n) malloc(n)
#endif

#define HEAD 32
#define MOST (64 * 1024)	// of a group, more than any has
#define KEEP 6			// groups kept: what a picture can have in it, and a few it has just left
typedef struct {
	int32_t which;		// 0 the far ones, 1 and on a square's, -1 nothing
	uint32_t len, used;
	uint8_t *b;
} group_t;
static group_t g[KEEP];
static int fd = -1;
static uint8_t zcell;
static uint16_t gx0, gy0, across, down;
static uint32_t clock_;

static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void forget(void)
{
	for (int i = 0; i < KEEP; i++) {
		free(g[i].b);
		g[i] = (group_t){ .which = -1 };
	}
}

bool labels_there(void) { return fd >= 0; }

bool labels_open(const char *root)
{
	static const char *const at[] = { "maps/names.tnm", "maps/world/names.tnm", "names.tnm", "maps/maps/names.tnm" };	// (where it belongs; and where it can end up)
	uint8_t h[HEAD];
	char p[200];
	forget();
	if (fd >= 0)
		close(fd);
	fd = -1;
	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]) && fd < 0; i++) {
		snprintf(p, sizeof(p), "%s/%s", root, at[i]);
		fd = open(p, O_RDONLY);
		if (fd >= 0 && (read(fd, h, sizeof(h)) != (ssize_t)sizeof(h) || memcmp(h, "TNLB\1", 6) != 0 || h[6] < 6 || h[6] > 14)) {
			close(fd);
			fd = -1;
		}
	}
	if (fd < 0)
		return false;
	zcell = h[6];
	gx0 = u16(h + 8);
	gy0 = u16(h + 10);
	across = u16(h + 12);
	down = u16(h + 14);
	return true;
}

static const group_t *group(int32_t which)
{
	group_t *o = &g[0];
	for (int i = 0; i < KEEP; i++) {
		if (g[i].which == which) {
			g[i].used = ++clock_;
			return &g[i];
		}
		if (g[i].used < o->used)
			o = &g[i];
	}
	uint8_t at[8];
	free(o->b);
	*o = (group_t){ .which = which, .used = ++clock_ };	// (one that can't be read is an empty one, until it has been pushed out)
	if (lseek(fd, HEAD + 4L * which, SEEK_SET) < 0 || read(fd, at, 8) != 8)
		return o;
	const uint32_t from = u32(at), to = u32(at + 4);
	if (to <= from || to - from > MOST)
		return o;
	o->b = BIGALLOC(to - from);
	if (o->b && lseek(fd, (off_t)from, SEEK_SET) >= 0 && read(fd, o->b, to - from) == (ssize_t)(to - from))
		o->len = to - from;
	return o;
}

// Each name is looked at once, in the order of the zoom it is shown from: every group has them so
typedef struct {
	const group_t *g;
	uint32_t at;
	float x, y;		// its square's corner, from the box's
} cursor_t;

void labels_each(int zoom, double x0, double y0, double x1, double y1, bool (*fn)(const label_t *l, void *ctx), void *ctx)
{
	cursor_t c[KEEP];
	int n = 0;
	if (fd < 0)
		return;
	const bool far = zoom <= zcell;
	const double side = far ? ldexp(256.0, zoom) : ldexp(256.0, zoom - zcell), unit = far ? ldexp(side, -32) : side / 65536.0;
	if (far) {
		c[n++] = (cursor_t){ .g = group(0), .x = (float)-x0, .y = (float)-y0 };
	} else {
		for (int cy = (int)floor(y0 / side); cy <= (int)floor(y1 / side); cy++)
			for (int cx = (int)floor(x0 / side); cx <= (int)floor(x1 / side); cx++)
				if (cx >= gx0 && cx < gx0 + across && cy >= gy0 && cy < gy0 + down && n < KEEP)
					c[n++] = (cursor_t){ .g = group(1 + (cy - gy0) * across + cx - gx0), .x = (float)(cx * side - x0), .y = (float)(cy * side - y0) };
	}
	const uint32_t head = far ? 11 : 7;
	const float u = (float)unit, w = (float)(x1 - x0), h = (float)(y1 - y0);	// (a square has hundreds of names, for each picture: this chip is quick with these only)
	for (int from = 0; from <= zoom; from++)
		for (int i = 0; i < n; i++)
			while (c[i].at + head <= c[i].g->len) {
				const uint8_t *p = c[i].g->b + c[i].at, *q = p + head - 3;
				if (q[1] > from || c[i].at + head + q[2] > c[i].g->len)
					break;
				c[i].at += head + q[2];
				const float x = c[i].x + u * (float)(far ? u32(p) : u16(p)), y = c[i].y + u * (float)(far ? u32(p + 4) : u16(p + 2));
				if (!(x >= 0 && x < w && y >= 0 && y < h) || q[0] >= LB_KINDS)
					continue;
				const label_t l = { .x = x0 + (double)x, .y = y0 + (double)y, .kind = q[0], .from = q[1], .len = q[2], .text = (const char *)q + 3 };
				if (!fn(&l, ctx))
					return;
			}
}
