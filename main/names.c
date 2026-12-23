// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "names.h"
#include "hw.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIGALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#define BIGALLOC(n) malloc(n)
#endif

#define FILE_MAX (256 * 1024)
#define NAMES_MAX 4000

static char *text;		// the file, its lines cut into their fields where they are
static name_t *names;
static int count;

int names_n(void) { return count; }
const name_t *names_at(int i) { return i >= 0 && i < count ? &names[i] : NULL; }

// UTF-8 into the screens' letters, in place (it only gets shorter)
static void letters(char *s)
{
	static const struct { uint16_t u; uint8_t c; } more[] = {
		{ 0x101, 0x80 }, { 0x113, 0x81 }, { 0x12B, 0x82 }, { 0x14D, 0x83 }, { 0x16B, 0x84 },
		{ 0x100, 0x85 }, { 0x112, 0x86 }, { 0x12A, 0x87 }, { 0x14C, 0x88 }, { 0x16A, 0x89 },
		{ 0x2018, '\'' }, { 0x2019, '\'' }, { 0x2BB, '\'' }, { 0x2013, '-' }, { 0x2014, '-' },
	};
	const uint8_t *p = (const uint8_t *)s;
	uint8_t *d = (uint8_t *)s;
	while (*p) {
		uint32_t u = *p++;
		int n = u < 0x80 ? 0 : u >= 0xF0 ? 3 : u >= 0xE0 ? 2 : u >= 0xC0 ? 1 : -1;
		if (n > 0)
			u &= 0x3Fu >> n;
		for (int i = 0; i < n; i++) {
			if ((*p & 0xC0) != 0x80) {
				n = -1;
				break;
			}
			u = u << 6 | (*p++ & 0x3Fu);
		}
		uint8_t c = '?';
		if (u == '|')
			c = '\n';
		else if (n >= 0 && u < 0x20)
			c = ' ';
		else if (n >= 0 && (u < 0x7F || (u >= 0xA0 && u <= 0xFF)))
			c = (uint8_t)u;
		for (unsigned i = 0; n > 0 && i < sizeof(more) / sizeof(more[0]); i++)
			if (more[i].u == u)
				c = more[i].c;
		*d++ = c;
	}
	*d = 0;
}

static bool number(const char *s, double lo, double hi, double *v)
{
	char *end;
	*v = strtod(s, &end);
	return end != s && *end == 0 && *v >= lo && *v <= hi;
}

// One line of the file: latitude, longitude, kind, rank, first zoom, last zoom, name
static bool read_line(char *line, name_t *n)
{
	char *at[7];
	int k = 0;
	for (char *p = line; p && k < 7; k++) {
		at[k] = p;
		p = k < 6 ? strchr(p, '\t') : NULL;
		if (p)
			*p++ = 0;
	}
	if (k != 7)
		return false;
	double lat, lon, rank, z0, z1;
	double hlat = 0, hlon = 0;
	char *kind = at[2];	// a letter; and after a w or an a may come where the topo map had it: a side, latitude,longitude
	if (!kind[0] || !strchr("pwaxPWA", kind[0]))
		return false;
	if (kind[1]) {
		char *comma = strchr(kind, ',');
		if (!comma || !strchr("waWA", kind[0]) || !strchr("<>^vo", kind[1]))
			return false;
		*comma = 0;
		if (!number(kind + 2, -85, 85, &hlat) || !number(comma + 1, -180, 180, &hlon))
			return false;
	}
	if (!number(at[0], -85, 85, &lat) || !number(at[1], -180, 180, &lon) || !number(at[3], 0, 9, &rank) ||
	    !number(at[4], 0, 30, &z0) || !number(at[5], 0, 30, &z1))
		return false;
	at[6][strcspn(at[6], "\r")] = 0;
	letters(at[6]);
	bool printed = kind[0] < 'a';
	*n = (name_t){ .lat = (int32_t)lround(lat * 1e7), .lon = (int32_t)lround(lon * 1e7), .text = at[6],
		       .kind = (char)(kind[0] | 0x20), .side = kind[1], .hlat = (int32_t)lround(hlat * 1e7),
		       .hlon = (int32_t)lround(hlon * 1e7), .printed = printed, .rank = (uint8_t)rank, .zmin = (uint8_t)z0,
		       .zmax = (uint8_t)z1 };
	return at[6][0] != 0;
}

int names_open(const char *sd_root)
{
	count = 0;
	free(text);
	free(names);
	text = NULL;
	names = NULL;
	char path[80];
	snprintf(path, sizeof(path), "%s/maps/sea/names.txt", sd_root);
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
	if (size > FILE_MAX)
		size = FILE_MAX;	// the least important are last
	if (size > 0 && fseek(f, 0, SEEK_SET) == 0)
		text = BIGALLOC((size_t)size + 1);
	size_t n = text ? fread(text, 1, (size_t)size, f) : 0;
	fclose(f);
	if (!n)
		return 0;
	text[n] = 0;
	if (strncmp(text, "# names 1\n", 10) != 0)
		return 0;		// of a kind to come: what its lines mean isn't known here
	int lines = 0;
	for (const char *p = text; (p = strchr(p, '\n')); p++)
		lines++;
	if (lines > NAMES_MAX)
		lines = NAMES_MAX;
	names = BIGALLOC((size_t)lines * sizeof(*names));
	if (!names)
		return 0;
	// each line to its end; one cut off where the reading stopped has none, and is left
	for (char *line = text + 10, *end; count < lines && (end = strchr(line, '\n')); line = end + 1) {
		*end = 0;
		if (read_line(line, &names[count]))
			count++;
	}
	return count;
}

static bool meets(const nbox_t *a, const nbox_t *b)
{
	return a->x0 < b->x1 && a->x1 > b->x0 && a->y0 < b->y1 && a->y1 > b->y0;
}

// The spots a name may go to, the best first. Beside a rock: right, left, above, below and the four corners. A place's:
// where the topo map had it, or over its middle, or some way off that, and in from the edge of the map
#define SPOTS 8
static int8_t spot(const nview_t *v, const nput_t *p, int k, int *x, int *y)
{
	static const int8_t rock[SPOTS][2] = {	// which side of it
		{ 1, 0 }, { -1, 0 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { -1, 1 } };
	static const int8_t area[SPOTS][2] = {	// how far off, in quarters of the name's width and height
		{ 0, 0 }, { 0, -3 }, { 0, 3 }, { 0, -6 }, { 0, 6 }, { 2, 0 }, { -3, 0 }, { -3, -3 } };
	static const int8_t beside[SPOTS][2] = {	// the same for one with a side: further from its place, and up or down
		{ 0, 0 }, { 0, -3 }, { 0, 3 }, { 2, 0 }, { 0, -5 }, { 0, 5 }, { 2, -3 }, { 2, 3 } };
	static const int8_t along[SPOTS][2] = {	// and over or under it: to the side, and further from it
		{ 0, 0 }, { -2, 0 }, { 2, 0 }, { 0, 3 }, { -2, 3 }, { 2, 3 }, { -3, 0 }, { 3, 0 } };
	int w = p->w, h = p->h, g = v->gap, side = 0;
	if (p->n->kind == 'p') {
		int dx = rock[k][0], dy = rock[k][1], near = dx && dy ? g / 2 : g;
		*x = dx > 0 ? p->x + near : dx < 0 ? p->x - near - w : p->x - w / 2;
		*y = dy > 0 ? p->y + near : dy < 0 ? p->y - near - h : p->y - h / 2;
		return (int8_t)-dx;
	}
	switch (p->from) {
	case '<':
	case '>':
		side = p->from == '<' ? 1 : -1;
		*x = p->x - (side > 0 ? w : 0) - side * beside[k][0] * w / 4;
		*y = p->y - h / 2 + beside[k][1] * h / 4;
		break;
	case '^':
	case 'v':
		*x = p->x - w / 2 + along[k][0] * w / 4;
		*y = p->from == 'v' ? p->y + along[k][1] * h / 4 : p->y - h - along[k][1] * h / 4;
		break;
	default:
		*x = p->x - w / 2 + area[k][0] * w / 4;
		*y = p->y - h / 2 + area[k][1] * h / 4;
	}
	*x = *x > v->view.x1 - w - 2 ? v->view.x1 - w - 2 : *x;
	*x = *x < v->view.x0 + 2 ? v->view.x0 + 2 : *x;
	*y = *y > v->view.y1 - h - 1 ? v->view.y1 - h - 1 : *y;
	*y = *y < v->view.y0 + 1 ? v->view.y0 + 1 : *y;
	return (int8_t)side;
}

#define ALL_ROCKS 13		// from this zoom in every rock's cross is on the map, whatever is named round it

static bool room(const nbox_t *b, const nbox_t *used, int n, const nbox_t *own)
{
	for (int i = 0; i < n; i++)
		if (&used[i] != own && meets(b, &used[i]))
			return false;
	return true;
}

// Where on the screen a name is held, and how: by where the topo map had it (0), by as far off on the other side of its own
// place (1), or by that place (2). false: that isn't on the map, nor as good as, with most of the name
static bool held(const nview_t *v, int by, nput_t *p)
{
	const name_t *a = p->n;
	int x, y, w = p->w, h = p->h;
	if (by < 2 && !a->side)
		return false;
	v->at(a->lat, a->lon, &x, &y);
	p->by = (uint8_t)by;
	p->x = x;
	p->y = y;
	p->from = by < 2 ? a->side : 0;
	if (by < 2)
		v->at(a->hlat, a->hlon, &p->x, &p->y);
	if (by == 1) {
		const char *to = strchr("<><^v^", a->side);
		if (!to)
			return false;	// it had it over its place
		p->from = to[1];
		if (a->side == '<' || a->side == '>')
			p->x = 2 * x - p->x;
		else
			p->y = 2 * y - p->y;
	}
	int l = w / 3, r = l, up = h / 2, down = up;	// how far off the map that may be, each way
	if (a->kind == 'p' || (by == 2 && a->side))
		l = r = up = down = 0;
	else if (p->from == '<' || p->from == '>')
		l = p->from == '>' ? w / 5 : 0, r = p->from == '<' ? w / 5 : 0;
	else if (p->from == '^' || p->from == 'v')
		up = p->from == 'v' ? h / 3 : 0, down = p->from == '^' ? h / 3 : 0;
	return p->x >= v->view.x0 - l && p->x < v->view.x1 + r && p->y >= v->view.y0 - up && p->y < v->view.y1 + down;
}

int names_place(const nview_t *v, nput_t out[NAMES_SHOWN])
{
	static EXT_BSS nbox_t used[2 * NAMES_SHOWN + 16];	// what is taken: the places given, then crosses and names
	static EXT_BSS name_t *whose[NAMES_SHOWN];
	static int zoom;
	if (v->zoom != zoom)
		for (int i = 0; i < count; i++)
			memset(names[i].spot, 0, sizeof(names[i].spot));
	zoom = v->zoom;
	int nused = 0, n = 0, m = v->gap > 3 ? v->gap - 1 : 3;
	for (int i = 0; i < v->ntaken && i < 16; i++)
		used[nused++] = v->taken[i];
	int given = nused;
	bool all = v->zoom >= ALL_ROCKS;
	for (int i = 0; i < count && n < NAMES_SHOWN; i++) {
		name_t *a = &names[i];
		if (v->zoom < a->zmin || v->zoom > a->zmax + (a->printed && v->fine ? 1 : 0))
			continue;
		nput_t p = { .n = a };
		p.w = v->size(a, false, &p.h);
		// where the topo map had it; or, with that off the map, the other side of its place, or over a big island
		if (!held(v, 0, &p) && !held(v, 1, &p) && !held(v, 2, &p))
			continue;
		p.cross = a->kind == 'p';
		if (p.cross && all)
			used[nused++] = (nbox_t){ p.x - m, p.y - m, p.x + m, p.y + m };
		whose[n] = a;
		out[n++] = p;
	}
	int names0 = nused, next = given;	// all: the crosses are used[given] to used[names0 - 1], in their order
	for (int i = 0; i < n; i++) {
		nput_t *p = &out[i];
		const nbox_t *own = NULL;
		if (p->cross && all) {
			own = &used[next++];
		} else if (p->cross) {
			nbox_t b = { p->x - m, p->y - m, p->x + m, p->y + m };
			p->cross = room(&b, used, nused, NULL);
			if (!p->cross) {
				p->w = 0;
				continue;
			}
			own = &used[nused];
			used[nused++] = b;
		}
		bool put = false;
		// in its letters, then in the smaller ones; an area closed to fishing after that over the crosses, if it has to
		for (int t = 0; !put; t++) {
			int k = t % SPOTS, x, y, last = whose[i]->spot[p->by];
			if (t == (p->n->kind == 'x' ? 3 : 2) * SPOTS) {
				// Where the topo map had it is what was there first (a button, the scale): the other side of its
				// place. It isn't sent there by other names, for in a crowd it would be too far off
				spot(v, p, 0, &x, &y);
				if (p->by || room(&(nbox_t){ x - 2, y, x + p->w + 2, y + p->h }, used, given, NULL))
					break;
				p->small = false;
				p->w = v->size(p->n, false, &p->h);
				if (!held(v, 1, p))
					break;
				t = 0;
				last = whose[i]->spot[1];
			} else if (t == SPOTS) {
				p->small = true;
				p->w = v->size(p->n, true, &p->h);
			}
			k = k == 0 ? last : k <= last ? k - 1 : k;	// the last one first, then the others in their order
			p->side = spot(v, p, k, &x, &y);
			nbox_t b = { x - 2, y, x + p->w + 2, y + p->h };
			put = b.x0 >= v->view.x0 && b.x1 <= v->view.x1 && b.y0 >= v->view.y0 && b.y1 <= v->view.y1 &&
			      (t < 2 * SPOTS ? room(&b, used, nused, own) :
			       room(&b, used, given, NULL) && room(&b, used + names0, nused - names0, NULL));
			if (put) {
				p->tx = x;
				p->ty = y;
				used[nused++] = b;
				whose[i]->spot[p->by] = (uint8_t)k;
			}
		}
		if (!put)
			p->w = 0;
	}
	return n;
}
