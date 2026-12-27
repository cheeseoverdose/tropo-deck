// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "pkmemo.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define HEAD		11		// "VMEM", the version, what it is, the memo's number, the mode, how many pieces
#define QUIET_MS	15000u		// one that is quiet for so long before its end: put together as far as it came
#define LISTEN_MS	20000u		// after its end ours may be asked for again for this long
#define ASK_MS		30000u		// what was asked for is waited for this long
#define ROUNDS		2
#define ASK_MOST	100
#define AIR_S		150.0f
#define OVER_MS		600000u		// one that is over: more of its frames are left alone for this long
#define WHERE		"github.com/cheeseoverdose/tropo-pi, pi/README.md: Voice memos"

// 40 ms of silence, as the codec makes it
static const uint8_t SILENCE[2][7] = { { 0xE0, 0x40, 0x02, 0x57, 0x5D, 0xDF, 0x20 }, { 0xCE, 0xF6, 0x80, 0x00 } };

uint32_t pm_ms(int mode, uint32_t bytes) { return bytes / (uint32_t)pm_frame(mode) * 40u; }
uint32_t pm_bytes(int mode, uint32_t ms) { return (ms + 39u) / 40u * (uint32_t)pm_frame(mode); }
int pm_air_s(int mode, uint32_t ms)
{
	const uint32_t n = (pm_bytes(mode, ms) + PM_PIECE - 1) / PM_PIECE;
	return (int)((n ? n : 1) + 2) * 2;
}
static float frame_air(int n) { return (float)(n + 4) * 8 * 1.03f / 1200 + 0.25f; }

static uint32_t crc32(uint32_t c, const uint8_t *b, uint32_t n)
{
	c = ~c;
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
	}
	return ~c;
}
static uint8_t *b16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return p + 2; }
static uint8_t *b32(uint8_t *p, uint32_t v) { return b16(b16(p, v >> 16), v & 0xFFFF); }
static uint32_t g16(const uint8_t *p) { return (uint32_t)(p[0] << 8 | p[1]); }
static uint32_t g32(const uint8_t *p) { return g16(p) << 16 | g16(p + 2); }

static uint32_t now(const pm_t *p) { return p->io.ms(p->io.ctx); }
static bool same(const ax25_addr_t *a, const ax25_addr_t *b) { return !strcmp(a->call, b->call); }

// ---- A frame ------------------------------------------------------------------------------------------------------
typedef struct {
	char kind;			// H D E R
	uint16_t memo, pieces, piece;
	uint8_t mode;
	uint32_t bytes, ms, crc;
	const uint8_t *data;
	int n;				// of a piece's bytes, or of the pieces asked for
} got_t;

bool pm_is(const uint8_t *info, int n) { return n >= 4 && !memcmp(info, "VMEM", 4); }
static bool parse(const pk_frame_t *f, got_t *g)
{
	const uint8_t *b = f->info;
	const int n = f->len - HEAD;
	memset(g, 0, sizeof(*g));
	if (n < 0 || !pm_is(b, f->len) || b[4] != 1 || b[8] > 1)
		return false;
	g->kind = (char)b[5];
	g->memo = (uint16_t)g16(b + 6);
	g->mode = b[8];
	g->pieces = (uint16_t)g16(b + 9);
	b += HEAD;
	switch (g->kind) {
	case 'H':
		if (n < 8)
			return false;
		g->bytes = g32(b);
		g->ms = g32(b + 4);
		return true;
	case 'D':
		if (n < 3)
			return false;
		g->piece = (uint16_t)g16(b);
		g->data = b + 2;
		g->n = n - 2;
		return g->piece < g->pieces && g->n % pm_frame(g->mode) == 0;
	case 'E':
		if (n < 4)
			return false;
		g->crc = g32(b);
		return true;
	case 'R':
		if (n < 1 || n < 1 + 2 * b[0])
			return false;
		g->n = b[0];
		g->data = b + 1;
		return true;
	default: return false;
	}
}

int pm_text(const pk_frame_t *f, char *out, size_t n)
{
	got_t g;
	pk_frame_t head = *f;
	head.len = 0;
	pk_monitor(&head, out, n);
	const size_t at = strlen(out);
	if (!parse(f, &g))
		snprintf(out + at, n - at, " (a voice memo's, unreadable)");
	else if (g.kind == 'H')
		snprintf(out + at, n - at, " voice memo %u begins, %u.%u s", g.memo, (unsigned)(g.ms / 1000u), (unsigned)(g.ms / 100u % 10u));
	else if (g.kind == 'D')
		snprintf(out + at, n - at, " voice memo %u, piece %u of %u", g.memo, g.piece + 1u, g.pieces);
	else if (g.kind == 'E')
		snprintf(out + at, n - at, " voice memo %u ends", g.memo);
	else
		snprintf(out + at, n - at, " voice memo %u: asks for %d pieces again", g.memo, g.n);
	return (int)strlen(out);
}

// ---- Ours ---------------------------------------------------------------------------------------------------------
void pm_init(pm_t *p, const pm_io_t *io, uint16_t first)
{
	memset(p, 0, sizeof(*p));
	p->io = *io;
	p->next = first;
}

void pm_call(pm_t *p, const char *call)
{
	ax25_addr_t a;
	p->known = call && call[0] && ax25_addr_parse(call, strlen(call), &a);
	if (p->known) {
		a.h = false;
		p->me = a;
	}
}

static int make(const pm_t *p, char kind, int piece, uint8_t *out)	// one of ours
{
	uint8_t info[HEAD + 2 + PM_PIECE + 160], *b = info;
	memcpy(b, "VMEM\x01", 5);
	b[5] = (uint8_t)kind;
	b = b16(b + 6, p->memo);
	*b++ = p->mode;
	b = b16(b, p->pieces);
	if (kind == 'H') {
		char me[16];
		ax25_addr_format(&p->me, false, me);
		b = b32(b32(b, p->n), p->ms);
		b += snprintf((char *)b, 160, "Voice memo from %s, %u.%u s, Codec2 %s. The format: " WHERE, me, (unsigned)(p->ms / 1000u),
			      (unsigned)(p->ms / 100u % 10u), p->mode == PM_CLEAR ? "1300" : "700C");
	} else if (kind == 'D') {
		const uint32_t at = (uint32_t)piece * PM_PIECE, n = p->n - at < PM_PIECE ? p->n - at : PM_PIECE;
		b = b16(b, (uint32_t)piece);
		memcpy(b, p->bits + at, n);
		b += n;
	} else {
		b = b32(b, p->crc);
	}
	pk_frame_t f = { .dst = p->to, .src = p->me, .ndigi = p->nvia, .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = info, .len = (uint16_t)(b - info) };
	memcpy(f.digi, p->via, sizeof(f.digi));
	return pk_encode(&f, out, PK_FRAME_MAX);
}
static bool put(pm_t *p, char kind, int piece)
{
	uint8_t b[PK_FRAME_MAX];
	const int n = make(p, kind, piece, b);
	if (!n || !p->io.send(p->io.ctx, b, n))
		return false;
	p->total++;
	p->air += frame_air(n);
	return true;
}

static void failed(pm_t *p, const char *why)
{
	p->state = PMS_FAILED;
	snprintf(p->why, sizeof(p->why), "%s", why);
	p->io.moved(p->io.ctx);
}

const char *pm_send(pm_t *p, const char *to, const char *via, int mode, const uint8_t *bits, uint32_t n)
{
	ax25_addr_t a = { .call = "VMEMO" }, d[AX25_MAX_DIGIS];
	uint8_t nd = 0, b[PK_FRAME_MAX];
	if (pm_busy(p))
		return "The last one is still going";
	if (!p->known)
		return "The radio has no callsign: set it in its Tools > APRS";
	if (to[0] && !ax25_addr_parse(to, strlen(to), &a))
		return "That isn't a callsign";
	if (!pk_path(via, d, &nd))
		return "The digipeaters aren't callsigns, or are more than eight";
	if (!n || n > PM_BYTES || n % (uint32_t)pm_frame(mode))
		return "There is nothing in it";
	a.h = false;
	p->to = a;
	p->anyone = !to[0];
	p->nvia = nd;
	memcpy(p->via, d, sizeof(d[0]) * nd);
	p->mode = (uint8_t)mode;
	p->n = n;
	p->ms = pm_ms(mode, n);
	memcpy(p->bits, bits, n);
	p->pieces = (uint8_t)((n + PM_PIECE - 1) / PM_PIECE);
	p->crc = crc32(0, bits, n);
	p->memo = p->next++;
	p->total = p->sent = 0;
	p->air = 0;
	p->rounds = 0;
	p->why[0] = 0;
	float air = 0;
	for (int i = -1; i <= p->pieces; i++)
		air += frame_air(make(p, i < 0 ? 'H' : i < p->pieces ? 'D' : 'E', i, b));
	if (air > AIR_S)
		return "Too long: it would be on the air for more than two and a half minutes";
	p->state = PMS_GOING;
	bool ok = put(p, 'H', 0);
	for (int i = 0; i < p->pieces && ok; i++)
		ok = put(p, 'D', i);
	if (!ok || !put(p, 'E', 0)) {
		failed(p, "Too much is waiting to go: try again in a moment");
		return NULL;
	}
	p->io.moved(p->io.ctx);
	return NULL;
}

void pm_gone(pm_t *p, const uint8_t *f, int n, const char *why)
{
	pk_frame_t fr;
	got_t g;
	if (p->state != PMS_GOING && p->state != PMS_AGAIN)
		return;
	if (f && (!pk_decode(f, n, &fr) || !parse(&fr, &g) || g.kind == 'R' || g.memo != p->memo))
		return;				// (one that asks for pieces of somebody else's)
	if (why) {
		failed(p, why);
		return;
	}
	if (++p->sent >= p->total) {
		p->ended_at = now(p);
		p->state = p->anyone ? PMS_DONE : PMS_ANSWER;
	}
	p->io.moved(p->io.ctx);
}
void pm_stop(pm_t *p)
{
	if (p->state == PMS_ANSWER)
		p->state = p->rounds ? PMS_DONE_AGAIN : PMS_DONE;
	else if (pm_busy(p))
		failed(p, "Stopped");
}
void pm_seen(pm_t *p)
{
	if (p->state >= PMS_DONE)
		p->state = PMS_NONE;
}
bool pm_busy(const pm_t *p) { return p->state > PMS_NONE && p->state < PMS_DONE; }

static void asked(pm_t *p, const pk_frame_t *f, const got_t *g)
{
	// only whoever it was for, by any of its numbers, once all of it has gone; and twice at the most
	if (p->state != PMS_ANSWER || g->memo != p->memo || !same(&f->dst, &p->me) || f->dst.ssid != p->me.ssid || !same(&f->src, &p->to) || p->rounds >= ROUNDS)
		return;
	uint8_t want[PM_PIECES] = { 0 }, b[PK_FRAME_MAX];
	int missing = 0, going = 0;
	for (int i = 0; i < g->n; i++) {
		const uint32_t k = g16(g->data + 2 * i);
		if (k < p->pieces && !want[k])
			want[k] = 1, missing++;
	}
	p->rounds++;
	float used = p->air + frame_air(make(p, 'E', 0, b));
	for (int i = 0; i < p->pieces; i++) {		// as many as there is still time on the air for
		if (!want[i])
			continue;
		const float t = frame_air(make(p, 'D', i, b));
		if (used + t > AIR_S)
			break;
		used += t;
		if (!put(p, 'D', i))
			break;
		going++;
	}
	if (missing && !going) {
		p->state = PMS_DONE;
		snprintf(p->why, sizeof(p->why), "Not all of it came, and its two and a half minutes on the air are used up");
	} else if (put(p, 'E', 0)) {
		p->state = PMS_AGAIN;
	}
	p->io.moved(p->io.ctx);
}

// ---- Heard --------------------------------------------------------------------------------------------------------
static int missing_of(const pm_rx_t *r, uint8_t *list)
{
	int n = 0;
	for (int i = 0; i < r->pieces; i++)
		if (!r->have[i]) {
			if (list)
				list[n] = (uint8_t)i;
			n++;
		}
	return n;
}

static void finish(pm_t *p, pm_rx_t *r)
{
	const int fb = pm_frame(r->mode), missing = missing_of(r, NULL);
	uint32_t n = (uint32_t)(r->pieces - 1) * PM_PIECE;
	// the last piece may be shorter: by its own length, or if it is one that is missing by what the first frame said
	n += r->have[r->pieces - 1] ? r->have[r->pieces - 1] : r->header && r->bytes > n && r->bytes - n <= PM_PIECE ? r->bytes - n : PM_PIECE;
	for (int i = 0; i < r->pieces; i++)
		if (!r->have[i])
			for (int k = 0; k + fb <= PM_PIECE; k += fb)
				memcpy(r->data + i * PM_PIECE + k, SILENCE[r->mode], (size_t)fb);
	pm_heard_t h = { .to_us = r->to_us, .mode = r->mode, .n = n / (uint32_t)fb * (uint32_t)fb, .bits = r->data };
	char from[16];
	ax25_addr_format(&r->src, false, from);
	snprintf(h.from, sizeof(h.from), "%.9s", from);
	h.ms = pm_ms(r->mode, h.n);
	h.missing_ms = (uint32_t)missing * pm_ms(r->mode, PM_PIECE);
	h.missing_ms = h.missing_ms > h.ms ? h.ms : h.missing_ms;
	h.damaged = !missing && r->ended && crc32(0, r->data, n) != r->crc;
	int at = 0;
	for (int i = 0; i < 8; i++) {
		if (!p->over[i].used) {
			at = i;
			break;
		}
		if (now(p) - p->over[i].at > now(p) - p->over[at].at)
			at = i;
	}
	p->over[at].used = true;
	memcpy(p->over[at].from, h.from, sizeof(h.from));
	p->over[at].memo = r->memo;
	p->over[at].at = now(p);
	r->used = false;
	p->io.heard(p->io.ctx, &h);
	p->io.moved(p->io.ctx);
}

static void ask(pm_t *p, pm_rx_t *r)
{
	uint8_t list[PM_PIECES], info[HEAD + 1 + 2 * PM_PIECES], *b = info, out[PK_FRAME_MAX];
	int n = missing_of(r, list);
	n = n < ASK_MOST ? n : ASK_MOST;
	memcpy(b, "VMEM\x01R", 6);
	b = b16(b + 6, r->memo);
	*b++ = r->mode;
	b = b16(b, r->pieces);
	*b++ = (uint8_t)n;
	for (int i = 0; i < n; i++)
		b = b16(b, list[i]);
	r->asked++;
	r->ask_at = now(p);
	pk_frame_t f = { .dst = r->src, .src = p->me, .ndigi = r->nback, .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = info, .len = (uint16_t)(b - info) };
	f.dst.h = false;
	memcpy(f.digi, r->back, sizeof(f.digi));
	const int k = pk_encode(&f, out, sizeof(out));
	if (k)
		(void)p->io.send(p->io.ctx, out, k);
	p->io.moved(p->io.ctx);
}

void pm_receive(pm_t *p, const pk_frame_t *f)
{
	got_t g;
	char from[16];
	if (!parse(f, &g))
		return;
	if (g.kind == 'R') {
		asked(p, f, &g);
		return;
	}
	const bool us = p->known && same(&f->dst, &p->me);
	if ((!us && strcmp(f->dst.call, "VMEMO")) || !g.pieces || g.pieces > PM_PIECES)
		return;
	ax25_addr_format(&f->src, false, from);
	for (int i = 0; i < 8; i++)
		if (p->over[i].used && p->over[i].memo == g.memo && !strcmp(p->over[i].from, from)) {
			if (now(p) - p->over[i].at < OVER_MS)
				return;
			p->over[i].used = false;
		}
	pm_rx_t *r = NULL, *room = &p->rx[0];
	for (int i = 0; i < PM_RX; i++) {
		pm_rx_t *x = &p->rx[i];
		if (x->used && x->memo == g.memo && same(&x->src, &f->src) && x->src.ssid == f->src.ssid)
			r = x;
		if (!x->used ? room->used : room->used && now(p) - x->last > now(p) - room->last)
			room = x;
	}
	if (!r) {
		if (room->used)
			finish(p, room);		// (four at once: the one that has been quiet the longest is all there will be of it)
		r = room;
		memset(r, 0, offsetof(pm_rx_t, data));
		r->used = true;
		r->src = f->src;
		r->dst = f->dst;
		r->src.h = r->dst.h = false;
		r->to_us = us;
		r->memo = g.memo;
		r->mode = g.mode;
		r->pieces = (uint8_t)g.pieces;
		r->nback = f->ndigi;
		for (int i = 0; i < f->ndigi; i++) {
			r->back[i] = f->digi[f->ndigi - 1 - i];
			r->back[i].h = false;
		}
	}
	if (r->mode != g.mode || r->pieces != g.pieces)
		return;
	r->last = now(p);
	if (g.kind == 'H') {
		r->header = true;
		r->ms = g.ms;
		r->bytes = g.bytes;
	} else if (g.kind == 'E') {
		r->ended = true;
		r->crc = g.crc;
	} else if (g.n <= PM_PIECE && (g.n == PM_PIECE || g.piece == g.pieces - 1)) {
		memcpy(r->data + g.piece * PM_PIECE, g.data, (size_t)g.n);
		r->have[g.piece] = (uint8_t)g.n;
	}
	if (r->ended && !missing_of(r, NULL))
		finish(p, r);
	else
		p->io.moved(p->io.ctx);
}

void pm_tick(pm_t *p)
{
	const uint32_t t = now(p);
	for (int i = 0; i < PM_RX; i++) {
		pm_rx_t *r = &p->rx[i];
		if (!r->used)
			continue;
		const bool all = !missing_of(r, NULL);
		if (r->asked) {
			if (t - r->ask_at >= ASK_MS && t - r->last >= ASK_MS / 3) {
				if (!all && r->asked < ROUNDS && p->known)
					ask(p, r);
				else
					finish(p, r);
			}
			continue;
		}
		if (!r->ended && t - r->last < QUIET_MS)
			continue;
		if (!all && r->to_us && p->known)
			ask(p, r);			// it was for us: for what didn't come
		else
			finish(p, r);
	}
	if (p->state == PMS_ANSWER && t - p->ended_at >= LISTEN_MS) {
		p->state = p->rounds ? PMS_DONE_AGAIN : PMS_DONE;
		p->io.moved(p->io.ctx);
	}
}

int pm_coming(const pm_t *p, char *from, size_t n, int *of)
{
	const pm_rx_t *r = NULL;
	for (int i = 0; i < PM_RX; i++)
		if (p->rx[i].used && (!r || now(p) - p->rx[i].last < now(p) - r->last))
			r = &p->rx[i];
	if (!r)
		return -1;
	char c[16];
	ax25_addr_format(&r->src, false, c);
	snprintf(from, n, "%s", c);
	*of = r->pieces;
	return r->pieces - missing_of(r, NULL);
}
