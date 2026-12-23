// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The names on the sea floor (main/names.c): the list off the card, a wrong or damaged one, and where each name goes
#define _DEFAULT_SOURCE
#include "names.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static char root[] = "/tmp/kd_namesXXXXXX";
static int list(const char *text, size_t n)
{
	char p[256];
	snprintf(p, sizeof(p), "%s/maps/sea/names.txt", root);
	FILE *f = fopen(p, "wb");
	fwrite(text, 1, n ? n : strlen(text), f);
	fclose(f);
	return names_open(root);
}

// A screen of 300 x 200 with a pixel to a ten-thousandth of a degree, its middle here; letters 8 x 16, small 6 x 12
static int32_t mid_lat, mid_lon;
static void at(int32_t lat, int32_t lon, int *x, int *y)
{
	*x = 150 + (lon - mid_lon) / 1000;
	*y = 100 - (lat - mid_lat) / 1000;
}
static int size(const name_t *n, bool small, int *h)
{
	int w = 0, lines = 0;
	for (const char *s = n->text; s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : NULL, lines++)
		w = (int)strcspn(s, "\n") > w ? (int)strcspn(s, "\n") : w;
	*h = lines * (small ? 12 : 16);
	return w * (small ? 6 : 8);
}
static const nbox_t corner = { 200, 170, 300, 200 };
static nview_t view = { .zoom = 15, .view = { 0, 0, 300, 200 }, .taken = &corner, .ntaken = 1, .at = at, .size = size,
			.gap = 6 };
static nput_t put[NAMES_SHOWN];

static const nput_t *find(int n, const char *text)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(put[i].n->text, text))
			return &put[i];
	return NULL;
}

static bool meet(int ax0, int ay0, int ax1, int ay1, int bx0, int by0, int bx1, int by1)
{
	return ax0 < bx1 && ax1 > bx0 && ay0 < by1 && ay1 > by0;
}

// What holds wherever the names are: every one on the map, none over another or over what is taken, and from zoom 13 in
// none over a rock's cross (but a closed area's, which has to be read)
static int wrongs(int n)
{
	int bad = 0;
	for (int i = 0; i < n; i++) {
		const nput_t *a = &put[i];
		if (!a->w)
			continue;
		int x1 = a->tx + a->w, y1 = a->ty + a->h;
		bad += a->tx < 0 || a->ty < 0 || x1 > 300 || y1 > 200;
		bad += meet(a->tx, a->ty, x1, y1, corner.x0, corner.y0, corner.x1, corner.y1);
		for (int j = 0; j < n; j++) {
			const nput_t *b = &put[j];
			if (j > i && b->w)
				bad += meet(a->tx, a->ty, x1, y1, b->tx, b->ty, b->tx + b->w, b->ty + b->h);
			if (j != i && b->cross && a->n->kind != 'x')
				bad += meet(a->tx, a->ty, x1, y1, b->x - 4, b->y - 4, b->x + 4, b->y + 4);
		}
	}
	return bad;
}

int main(void)
{
	if (!mkdtemp(root))
		return 1;
	char p[300];
	CHECK(names_open(root) == 0 && names_n() == 0 && !names_at(0));		// a card without them
	snprintf(p, sizeof(p), "mkdir -p %s/maps/sea", root);
	CHECK(system(p) == 0);

	// ---- the list
	CHECK(list("# names 1\n"
		   "-36.640000\t175.870000\tx\t0\t11\t22\tA Reserve:|no fishing\n"
		   "-36.650000\t175.880000\tp\t0\t12\t22\tNever Fail Rock\n"
		   "-36.660000\t175.890000\tW\t2\t13\t13\tT\xC5\xAB" "hua \xC4\x80\xC4\x93 \xE2\x80\x99n\xC3\xA9 \xE6\xB5\xB7\n"
		   "-36.660000\t175.890000\ta\t2\t14\t22\tCRLF\r\n", 0) == 4);
	const name_t *a = names_at(0), *b = names_at(1), *c = names_at(2);
	CHECK(a->kind == 'x' && !a->printed && a->rank == 0 && a->zmin == 11 && a->zmax == 22);
	CHECK(!strcmp(a->text, "A Reserve:\nno fishing"));			// a | is a new line
	CHECK(a->lat == -366400000 && a->lon == 1758700000);
	CHECK(b->kind == 'p' && b->lat == -366500000 && !strcmp(b->text, "Never Fail Rock"));
	CHECK(c->kind == 'w' && c->printed && c->rank == 2 && c->zmin == 13 && c->zmax == 13);
	CHECK(!strcmp(c->text, "T\x84hua \x85\x81 'n\xE9 ?"));			// long vowels, Latin-1, and what there's no letter for
	CHECK(!strcmp(names_at(3)->text, "CRLF") && !names_at(4) && !names_at(-1));

	CHECK(list("# names 1\n"
		   "-36.64\t175.87\ta<-36.641500,175.868000\t2\t13\t22\tShoe Island|(Motuhoa)\n"
		   "-36.64\t175.87\two-36.65,175.88\t2\t13\t22\tA Bay\n"
		   "-36.64\t175.87\tW\t2\t13\t13\tNowhere Else\n"
		   "-36.64\t175.87\tp<-36.64,175.87\t2\t13\t22\ta rock has none\n"
		   "-36.64\t175.87\ta=-36.64,175.87\t2\t13\t22\tno such side\n"
		   "-36.64\t175.87\ta<\t2\t13\t22\tnot where\n"
		   "-36.64\t175.87\ta<-36.64\t2\t13\t22\thalf of where\n"
		   "-36.64\t175.87\ta<,175.87\t2\t13\t22\tthe other half\n"
		   "-36.64\t175.87\ta<-36.64,175.87,1\t2\t13\t22\ttoo much\n"
		   "-36.64\t175.87\ta<-96.64,175.87\t2\t13\t22\toff the world\n", 0) == 3);
	CHECK(names_at(0)->side == '<' && names_at(0)->kind == 'a' && names_at(0)->hlat == -366415000 &&
	      names_at(0)->hlon == 1758680000 && names_at(0)->lat == -366400000);	// where the topo map had it
	CHECK(names_at(1)->side == 'o' && names_at(1)->kind == 'w' && !names_at(2)->side && names_at(2)->printed);

	// ---- wrong ones: each bad line is left out, and the good ones round it stay
	CHECK(list("# names 1\n"
		   "-36.6\t175.8\tp\t0\t12\t22\tFirst\n"
		   "-36.6\t175.8\tp\t0\t12\tsix fields\n"
		   "-96.6\t175.8\tp\t0\t12\t22\tno such place\n"
		   "-36.6x\t175.8\tp\t0\t12\t22\tnot a number\n"
		   "-36.6\t175.8\tq\t0\t12\t22\tno such kind\n"
		   "-36.6\t175.8\t\t0\t12\t22\tno kind\n"
		   "-36.6\t175.8\tp\t0\t12\t22\t\n"
		   "\n\t\t\t\t\t\t\n"
		   "-36.6\t175.8\tp\t0\t12\t22\tLast\twith a tab\n"
		   "-36.6\t175.8\tp\t0\t12\t22\tcut off where the fi", 0) == 2);
	CHECK(!strcmp(names_at(0)->text, "First") && !strcmp(names_at(1)->text, "Last with a tab"));
	CHECK(list("# names 2\n-36.6\t175.8\tp\t0\t12\t22\tOf a kind to come\n", 0) == 0);
	CHECK(list("-36.6\t175.8\tp\t0\t12\t22\tNo first line\n", 0) == 0);
	CHECK(list("# names 1\n", 0) == 0 && list("\n", 1) == 0);
	CHECK(list("# names 1\n-36.6\t175.8\tp\t0\t12\t22\tA\xC4\n-36.6\t175.8\ta\t0\t12\t22\t\xFF\x80Z\n", 0) == 2);
	CHECK(!strcmp(names_at(0)->text, "A?") && names_at(1)->text[strlen(names_at(1)->text) - 1] == 'Z');

	// ---- where they go
	CHECK(list("# names 1\n"
		   "-36.6400\t175.8700\tp\t0\t12\t22\tFirst Rock\n"
		   "-36.6400\t175.8706\tp\t1\t12\t22\tNext Rock\n"
		   "-36.6350\t175.8700\tw\t1\t12\t22\tThe Bay\n"
		   "-36.6350\t175.8701\tW\t1\t13\t13\tPrinted Bay\n"
		   "-36.6460\t175.8700\tp\t2\t12\t22\tEdge Rock\n", 0) == 5);
	mid_lat = -366400000;
	mid_lon = 1758700000;
	int n = names_place(&view, put);
	const nput_t *r = find(n, "First Rock"), *s = find(n, "Next Rock"), *w = find(n, "The Bay");
	CHECK(n == 4 && r && s && w && !find(n, "Printed Bay"));		// that one is at zoom 13 only
	CHECK(r->cross && r->x == 150 && r->y == 100 && r->w == 80 && !r->small);
	CHECK(r->tx + r->w <= 150 && r->side > 0);				// the next rock's cross is on its right: to the left
	CHECK(s->tx == 162 && s->ty == 92 && s->side < 0);			// and that one's name is on its right
	CHECK(!w->cross && w->tx == 150 - 28 && w->ty == 50 - 8 && w->side == 0);	// a bay's over its middle
	CHECK(wrongs(n) == 0);
	CHECK(find(n, "Edge Rock")->tx == 156);
	mid_lon -= 90000;		// near the right edge it has no room there: to the left
	n = names_place(&view, put);
	s = find(n, "Edge Rock");
	CHECK(s && s->x == 240 && s->tx == 240 - 6 - 72 && s->side > 0 && !s->small && wrongs(n) == 0);
	mid_lon += 90000;
	n = names_place(&view, put);
	CHECK(find(n, "Edge Rock")->tx == 150 - 6 - 72);			// moved back: it stays on the side it went to
	view.zoom = 16;
	n = names_place(&view, put);
	CHECK(find(n, "Edge Rock")->tx == 156);					// until the zoom changes
	view.zoom = 13;
	n = names_place(&view, put);
	CHECK(n == 5 && find(n, "Printed Bay"));
	view.zoom = 14;
	CHECK(!find(names_place(&view, put), "Printed Bay"));
	view.fine = true;		// on a screen with smaller pixels a zoom more
	CHECK(find(names_place(&view, put), "Printed Bay") != NULL);
	view.zoom = 15;
	CHECK(!find(names_place(&view, put), "Printed Bay"));
	view.fine = false;
	view.zoom = 11;
	CHECK(names_place(&view, put) == 0);

	// a name where the topo map had it: it ends there, starts there, stands on it, hangs from it or is round it
	view.zoom = 15;
	CHECK(list("# names 1\n"
		   "-36.6350\t175.8720\ta<-36.6350,175.8700\t1\t12\t22\tEnds Here|Or So\n"
		   "-36.6320\t175.8690\ta>-36.6320,175.8710\t1\t12\t22\tFrom Here\n"
		   "-36.6410\t175.8700\ta^-36.6400,175.8700\t1\t12\t22\tOn It\n"
		   "-36.6470\t175.8690\tav-36.6480,175.8690\t1\t12\t22\tUnder\n"
		   "-36.6440\t175.8720\two-36.6440,175.8730\t1\t12\t22\tRound\n", 0) == 5);
	n = names_place(&view, put);
	const nput_t *ends = find(n, "Ends Here\nOr So"), *from = find(n, "From Here"), *on = find(n, "On It"),
		     *under = find(n, "Under"), *round = find(n, "Round");
	CHECK(n == 5 && ends && from && on && under && round && wrongs(n) == 0);
	CHECK(ends->tx == 150 - 72 && ends->ty == 50 - 16 && ends->side > 0);
	CHECK(from->tx == 160 && from->ty == 20 - 8 && from->side < 0);
	CHECK(on->tx == 150 - 20 && on->ty == 100 - 16 && under->tx == 140 - 20 && under->ty == 180);
	CHECK(round->tx == 180 - 20 && round->ty == 140 - 8);
	mid_lon -= 137000;		// near the right edge a name is moved in, over where it starts
	n = names_place(&view, put);
	CHECK((from = find(n, "From Here")) && from->from == '>' && from->x == 297 && from->tx == 300 - 72 - 2);
	mid_lon -= 6000;		// past the edge it goes to the other side of its place, as far off
	n = names_place(&view, put);
	CHECK((from = find(n, "From Here")) && from->from == '<' && from->x == 263 && from->tx == 263 - 72 && from->side > 0);
	CHECK((ends = find(n, "Ends Here\nOr So")) && ends->from == '<' && ends->x == 293 && wrongs(n) == 0);
	mid_lon += 143000 + 155000;	// at the left edge it's the other way round: that one's place is on the map, its spot isn't
	n = names_place(&view, put);
	CHECK((ends = find(n, "Ends Here\nOr So")) && ends->from == '>' && ends->x == 35 && ends->tx == 35 && ends->side < 0);
	CHECK((from = find(n, "From Here")) && from->from == '>' && from->x == 5 && from->tx == 5 && wrongs(n) == 0);
	mid_lon += 17000;		// a little way off the edge it is moved in; further, and it has gone, its place too
	CHECK((from = find(names_place(&view, put), "From Here")) && from->x == -12 && from->tx == 2);
	mid_lon += 5000;
	CHECK(!find(names_place(&view, put), "From Here"));
	mid_lon -= 177000;
	mid_lat += 95000;		// off the bottom: what hangs there goes over its place, what stands there under it
	n = names_place(&view, put);
	CHECK((round = find(n, "Round")) == NULL && !find(n, "Under"));
	CHECK((on = find(n, "On It")) && on->from == '^' && on->y == 195);
	mid_lat += 4000;
	n = names_place(&view, put);
	CHECK((on = find(n, "On It")) && on->from == '^' && on->y == 199 && on->ty == 200 - 16 - 1);
	mid_lat -= 99000;

	// no room where the topo map had it, in either size: the other side of its place, as far off, in its own letters;
	// and back again when there is. With none there either, it isn't shown
	CHECK(list("# names 1\n-36.6400\t175.8720\ta<-36.6400,175.8690\t1\t12\t22\tAn Island\n", 0) == 1);
	const nbox_t left = { 0, 0, 145, 200 }, both[] = { { 0, 0, 145, 200 }, { 195, 0, 300, 200 } };
	view.taken = &left;
	CHECK(names_place(&view, put) == 1 && put[0].by == 1 && put[0].from == '>' && put[0].x == 200 && put[0].tx == 200 &&
	      put[0].ty == 92 && put[0].w == 72 && !put[0].small && put[0].side < 0);
	view.taken = both;
	view.ntaken = 2;
	CHECK(names_place(&view, put) == 1 && put[0].w == 0);
	view.taken = &corner;
	view.ntaken = 1;
	CHECK(names_place(&view, put) == 1 && put[0].by == 0 && put[0].from == '<' && put[0].tx == 140 - 72);
	// but not for other names: a big one that is where it was, and all round about
	CHECK(list("# names 1\n-36.6400\t175.8500\ta<-36.6400,175.8690\t0\t12\t22\tA Big One|Of Many|Lines|All Round|About It|As It Is\n"
		   "-36.6400\t175.8720\ta<-36.6400,175.8690\t1\t12\t22\tAn Island\n", 0) == 2);
	n = names_place(&view, put);
	CHECK(n == 2 && put[0].w && put[0].tx == 140 - 72 && !put[1].w && wrongs(n) == 0);

	// an island bigger than the map, its name printed off it: over the island itself
	CHECK(list("# names 1\n-36.6400\t175.8700\ta<-36.6400,175.8300\t1\t12\t22\tBig Island\n", 0) == 1);
	n = names_place(&view, put);
	CHECK(n == 1 && !put[0].from && put[0].x == 150 && put[0].tx == 110 && put[0].ty == 92 && !put[0].side);
	mid_lon += 151000;		// and its place off the map: nothing
	CHECK(names_place(&view, put) == 0);
	mid_lon -= 151000;

	// a name too wide for the map is in the small letters, and one too wide in those isn't there
	view.zoom = 15;
	CHECK(list("# names 1\n"
		   "-36.6400\t175.8700\ta\t0\t12\t22\tAn Island With A Name Of Forty Letters..\n"
		   "-36.6450\t175.8700\ta\t0\t12\t22\tAnd One Whose Name Has More Letters Than Fit On The Screen\n", 0) == 2);
	n = names_place(&view, put);
	CHECK(n == 2 && put[0].small && put[0].w == 240 && put[0].h == 12 && put[0].tx == 30 && !put[1].w);
	view.zoom = 11;

	// a rock under a name: from zoom 13 in the name makes room; further out the rock gives way
	CHECK(list("# names 1\n"
		   "-36.6400\t175.8700\tw\t0\t10\t22\tA Long Bay\n"
		   "-36.6400\t175.8701\tp\t1\t10\t22\tRock\n", 0) == 2);
	n = names_place(&view, put);
	CHECK(n == 2 && put[0].ty == 92 && !put[1].cross && !put[1].w);
	view.zoom = 13;
	n = names_place(&view, put);
	CHECK(n == 2 && put[0].ty != 92 && put[0].w && put[1].cross && put[1].w && wrongs(n) == 0);

	// an area closed to fishing is named whatever is there: rocks all over it, and it goes over them
	static char big[200000];
	int o = sprintf(big, "# names 1\n-36.6400\t175.8700\tx\t0\t11\t22\tClosed:|no fishing\n");
	for (int i = 0; i < 60; i++)
		o += sprintf(big + o, "%.6f\t%.6f\tp\t2\t12\t22\tR\n", -36.6400 - (i / 10 - 3) * 0.0014,
			     175.87 + (i % 10 - 5) * 0.0014);
	CHECK(list(big, 0) == 61);
	n = names_place(&view, put);
	CHECK(n > 50 && put[0].n->kind == 'x' && put[0].w && wrongs(n) == 0);

	// any names, anywhere, at every zoom
	int bad = 0, seen = 0, named = 0;
	srand(7);
	for (int k = 0; k < 400; k++) {
		o = sprintf(big, "# names 1\n");
		int many = 1 + rand() % 150;
		for (int i = 0; i < many; i++) {
			char t[60];
			int l = 1 + rand() % 40;
			for (int j = 0; j < l; j++)
				t[j] = j && j < l - 1 && rand() % 9 == 0 ? '|' : (char)('a' + rand() % 26);
			t[l] = 0;
			double la = -36.64 + (rand() % 600 - 300) * 5e-5, lo = 175.87 + (rand() % 600 - 300) * 8e-5;
			char kind[40] = { "pwaxPWA"[rand() % 7] };
			if (strchr("waWA", kind[0]) && rand() % 2)
				sprintf(kind + 1, "%c%.6f,%.6f", "<>^vo"[rand() % 5], la + (rand() % 100 - 50) * 1e-4,
					lo + (rand() % 100 - 50) * 1e-4);
			o += sprintf(big + o, "%.6f\t%.6f\t%s\t%d\t%d\t%d\t%s\n", la, lo, kind, rand() % 3, 10 + rand() % 4,
				     13 + rand() % 9, t);
		}
		if (list(big, 0) != many)
			bad++;
		for (int z = 10; z < 18; z++) {
			view.zoom = z;
			mid_lat += (rand() % 100 - 50) * 1000;
			n = names_place(&view, put);
			bad += wrongs(n);
			seen += n;
			for (int i = 0; i < n; i++)
				named += put[i].w > 0;
		}
		mid_lat = -366400000;
	}
	CHECK(bad == 0);
	CHECK(seen > 20000 && named > seen / 4);

	// a list longer than is read: what is read is whole
	char *huge = malloc(400000);
	o = sprintf(huge, "# names 1\n");
	while (o < 390000)
		o += sprintf(huge + o, "-36.64\t175.87\ta\t2\t12\t22\tName %d\n", o);
	n = list(huge, (size_t)o);
	CHECK(n == 4000 && !strncmp(names_at(n - 1)->text, "Name ", 5));
	free(huge);

	snprintf(p, sizeof(p), "rm -rf %s", root);
	CHECK(system(p) == 0);
	CHECK(names_open(root) == 0 && names_place(&view, put) == 0);		// the card taken out
	printf("names: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
