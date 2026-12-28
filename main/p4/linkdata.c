// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Messages and files over the 70 cm link through the DM-32UV (linkdata.h): what follows what, as in Tropo Pi's pi/tlink.py
#include "linkdata.h"
#include "../inbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OVER		27		// a block's head, its check and its Reed-Solomon parity
#define BLEN		127		// ... and all of a full one
#define FIRST		2		// a station not heard from yet gets a short burst first
#define MESSAGE		(256u * 1024u)	// the link's longest message
#define LEADIN_MS	300u
#define TRIES		6		// bursts in a row with nothing new acknowledged: it has failed
#define ACK_MS		3000u		// the other radio's acknowledgment comes within this of our burst's end, or not at all
#define RETRY_MS	1000u		// then it goes again after this, and up to
#define RETRY_MORE	2000u		// ... this much more
#define RADIO_MS	30000u		// the radio says how a burst ended within this, or it is lost
#define PARTIAL_MS	600000u		// a message with blocks missing this long after its last one is dropped
#define DONE_MS		300000u
enum { B_NONE, B_RADIO, B_AIR, B_ACK };	// a burst: for the radio, on the air, its acknowledgment to come

static uint32_t now(const lk_t *g) { return g->io->ms(); }
static bool past(const lk_t *g, uint32_t since, uint32_t ms) { return now(g) - since >= ms; }
static void to_call(char out[11], const char *t)
{
	int n = 0;
	for (; t[n] && n < 10; n++)
		out[n] = (char)(t[n] >= 'a' && t[n] <= 'z' ? t[n] - 32 : t[n]);
	out[n] = 0;
}

const char *lk_level(int level)
{
	static const char *const name[] = { "1 kbit/s, an FM radio", "LoRa 0.3 kbit/s", "LoRa 0.9 kbit/s", "LoRa 2.6 kbit/s", "4.8 kbit/s", "9.6 kbit/s", "15 kbit/s" };
	return level >= 0 && level < 7 ? name[level] : "";
}

bool lk_norm(char out[11], const char *call)
{
	char t[16];
	int n = 0;
	for (; *call; call++) {
		if (*call == ' ')
			continue;
		if (n >= 10)
			return false;
		t[n++] = (char)(*call >= 'a' && *call <= 'z' ? *call - 32 : *call);
	}
	t[n] = 0;
	int k = 0;
	while ((t[k] >= 'A' && t[k] <= 'Z') || (t[k] >= '0' && t[k] <= '9'))
		k++;
	if (k < 1 || k > 6 || (t[k] && t[k] != '-'))
		return false;
	if (t[k]) {
		const char *s = t + k + 1;
		const int v = atoi(s), l = (int)strlen(s);
		if (l > 2 || (l && (s[0] < '0' || s[0] > '9' || (l == 2 && (s[1] < '0' || s[1] > '9')))) || v > 15)
			return false;
		if (!v)
			t[k] = 0;
		else
			snprintf(t + k, sizeof(t) - (size_t)k, "-%d", v);
	}
	memcpy(out, t, 11);
	out[10] = 0;
	return true;
}

// A burst of ours at the shared level: its lead-in, its header, its blocks; 2000 chips a second, 16 to a byte
static uint32_t burst_ms(int n, int blen) { return LEADIN_MS + 208u + (uint32_t)n * (32u + 8u * (uint32_t)blen); }
static int blocks_of(int n) { return n <= LK_CAP ? 1 : (n + LK_CAP - 1) / LK_CAP; }
uint32_t lk_air_ms(int n, bool all)
{
	const int nb = blocks_of(n), last = n - (nb - 1) * LK_CAP;
	uint32_t t = 0;
	for (int at = 0, k = all ? LK_BURST : FIRST; at < nb; k = LK_BURST) {
		const int m = nb - at < k ? nb - at : k;
		t += burst_ms(m, m == 1 && at == nb - 1 ? last + OVER : BLEN);
		at += m;
	}
	return t;
}
uint32_t lk_takes_ms(int n)
{
	const int nb = blocks_of(n), bursts = (nb + LK_BURST - 1) / LK_BURST;
	return (uint32_t)nb * 1048u + (uint32_t)bursts * (LEADIN_MS + 208u + 200u + 200u + 208u + 500u);
}

// ---- Our side -----------------------------------------------------------------------------------------------------
void lk_init(lk_t *g, const lk_io_t *io, dd_box_t *box)
{
	memset(g, 0, sizeof(*g));
	g->io = io;
	g->box = box;
	g->blocks = LK_BURST;
	g->next_msg = (uint8_t)io->rnd();
	g->next_no = (uint8_t)io->rnd();
}
void lk_radio(lk_t *g, const char *call, int blocks)
{
	if (!lk_norm(g->call, call))
		g->call[0] = 0;
	g->blocks = blocks < 1 ? 1 : blocks > LK_BURST ? LK_BURST : blocks;
}

static dd_msg_t *row(lk_t *g) { return g->o.on ? dd_get(g->box, g->o.row) : NULL; }
static void progress(lk_t *g)
{
	dd_msg_t *m = row(g);
	uint32_t there = 0;
	if (!m)
		return;
	for (int i = 0; i < g->o.nblocks; i++)
		there += (g->o.is[i] & 1) != 0;
	there *= LK_CAP;
	m->done = there < (uint32_t)g->o.n ? there : (uint32_t)g->o.n;
	m->air_ms = g->o.air_ms;
	g->box->serial++;
}
static void over(lk_t *g, int state, const char *why)	// ours has come to its end
{
	dd_msg_t *m = row(g);
	if (g->o.mail) {
		g->o.on = g->o.mail = false;
		g->b.state = B_NONE;
		if (g->io->posted)
			g->io->posted(state == DDS_RECEIVED, why, g->o.air_ms);
		return;
	}
	progress(g);
	if (m && state == DDS_FAILED) {
		dd_fail(g->box, m, why);
	} else if (m) {
		m->state = (uint8_t)state;
		m->done = m->total;
	}
	g->o.on = false;
	g->b.state = B_NONE;
}

void lk_over(lk_t *g, const char *why)
{
	if (g->o.on)
		over(g, DDS_FAILED, why);
	if (g->post.on) {
		g->post.on = false;
		if (g->io->posted)
			g->io->posted(false, why, 0);
	}
	g->b.state = B_NONE;
	g->headed = false;
}

static void let_go(lk_t *g, lk_in_t *in, const char *why)
{
	dd_msg_t *m = in->row ? dd_get(g->box, in->row) : NULL;
	if (m)
		dd_fail(g->box, m, why);
	free(in->b);
	in->b = NULL;
	in->on = false;
}

void lk_on(lk_t *g, bool on)
{
	static const char off[] = "The link was turned off";
	if (on == g->on)
		return;
	g->on = on;
	g->moved = true;
	if (on)
		return;
	if (g->o.on && !g->o.mail)	// (a mail check-in goes on, and data mode with it)
		over(g, DDS_FAILED, off);
	dd_stop(g->box, DDW_LINK, false, off);
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && !g->in[i].whole)
			let_go(g, &g->in[i], off);
	g->want = 0;
}
void lk_stop(lk_t *g, uint32_t id)
{
	dd_msg_t *m = dd_get(g->box, id);
	if (g->o.on && !g->o.mail && g->o.row == id)
		over(g, DDS_FAILED, "Stopped");
	else if (m && m->state == DDS_QUEUED)
		dd_fail(g->box, m, "Stopped");
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && g->in[i].row == id && id)
			let_go(g, &g->in[i], "Stopped");
}

bool lk_post(lk_t *g, const char *dst, const uint8_t *f, int n, uint32_t most)
{
	if (g->post.on || n < 1 || n > LK_MAIL || !lk_norm(g->post.dst, dst))
		return false;
	memcpy(g->post.b, f, (size_t)n);
	g->post.n = n;
	g->post.most = most;
	g->post.on = true;
	return true;
}
void lk_unpost(lk_t *g)
{
	g->post.on = false;
	if (g->o.on && g->o.mail) {
		g->o.on = g->o.mail = false;
		g->b.state = B_NONE;
	}
}

bool lk_busy(const lk_t *g) { return g->o.on || g->post.on || (!g->hold && dd_waiting(g->box, DDW_LINK)); }
bool lk_coming(const lk_t *g)
{
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && !past(g, g->in[i].ms, 30000))
			return true;
	return false;
}

uint32_t lk_wants(const lk_t *g) { return g->want; }
void lk_file(lk_t *g, uint32_t id, const char *name, const uint8_t *b, int n)
{
	dd_msg_t *m = dd_get(g->box, id);
	if (g->want != id)
		return;
	g->want = 0;
	if (!m || m->state != DDS_QUEUED)
		return;
	if (n < 1 || n > LK_FILE) {
		dd_fail(g->box, m, n < 1 ? "Its file has gone" : "The file is too big to go");
		return;
	}
	memcpy(g->file, b, (size_t)n);
	snprintf(g->fname, sizeof(g->fname), "%s", name);
	g->nfile = n;
	g->have = id;
}

static void begin(lk_t *g)
{
	dd_msg_t *m = dd_next(g->box, DDW_LINK);
	if (!m)
		return;
	const bool file = m->kind != DDK_TEXT;
	if (file && g->have != m->id) {
		g->want = m->id;
		return;
	}
	memset(&g->o, 0, sizeof(g->o));
	if (file) {
		g->o.n = (int)inbox_file_begin(g->fname, g->data);
		memcpy(g->data + g->o.n, g->file, (size_t)g->nfile);
		inbox_file_end(g->data, (uint32_t)g->nfile);
		g->o.n += g->nfile;
		g->have = 0;
		m->bytes = (uint32_t)g->nfile;
	} else {
		g->o.n = (int)strlen(m->text);
		memcpy(g->data, m->text, (size_t)g->o.n);
		m->bytes = (uint32_t)g->o.n;
	}
	g->o.ptype = file ? LKP_FILE : LKP_TEXT;
	g->o.reliable = strcmp(m->call, LK_ALL) != 0;	// (to everyone: nobody acknowledges it)
	if (!lk_norm(g->o.dst, m->call) || !g->o.n || (file && !g->o.reliable)) {
		dd_fail(g->box, m, !g->o.n ? "There is nothing in it" : file && !g->o.reliable ? "A file goes to one station" : "That isn't a callsign");
		return;
	}
	if (lk_air_ms(g->o.n, !g->o.reliable) > LK_AIR_MS) {
		dd_fail(g->box, m, "It is too big: 2.5 minutes on the air is the most for one");
		return;
	}
	g->o.on = true;
	g->o.row = m->id;
	g->o.most = LK_AIR_MS;
	g->o.nblocks = blocks_of(g->o.n);
	g->o.msg = g->next_msg++;
	m->total = (uint32_t)g->o.n;
	m->done = 0;
	m->air_ms = 0;
	m->why[0] = 0;
	g->wait_ms = 0;
	g->box->serial++;
}

static void begin_mail(lk_t *g)
{
	memset(&g->o, 0, sizeof(g->o));
	memcpy(g->o.dst, g->post.dst, sizeof(g->o.dst));
	memcpy(g->data, g->post.b, (size_t)g->post.n);
	g->o.n = g->post.n;
	g->o.most = g->post.most;
	g->o.ptype = LKP_MAIL;
	g->o.on = g->o.mail = g->o.reliable = true;
	g->o.nblocks = blocks_of(g->o.n);
	g->o.msg = g->next_msg++;
	g->wait_ms = 0;
	g->post.on = false;
}

static int pick(const lk_t *g, uint8_t blk[LK_BURST])	// the blocks of the next burst
{
	bool known = !g->o.reliable;
	for (int i = 0; i < g->npeers && !known; i++)
		known = g->peer[i].acked && !strcmp(g->peer[i].call, g->o.dst);
	const int most = known || g->blocks < FIRST ? g->blocks : FIRST;
	int n = 0;
	for (int i = 0; i < g->o.nblocks && n < most; i++)
		if (!(g->o.is[i] & 1))
			blk[n++] = (uint8_t)i;
	return n;
}

bool lk_next(lk_t *g, lk_burst_t *b)
{
	if (g->o.on && !g->o.mail && !row(g)) {		// (it has been deleted)
		g->o.on = false;
		g->b.state = B_NONE;
	}
	if (!g->o.on && g->post.on && g->call[0])
		begin_mail(g);
	if (!g->o.on && g->on && g->call[0] && !g->hold)
		begin(g);
	if (!g->o.on || !g->call[0] || g->b.state > B_RADIO)
		return false;
	if (g->b.state == B_NONE) {
		if (g->wait_ms && !past(g, g->wait_from, g->wait_ms))
			return false;
		memset(&g->b, 0, sizeof(g->b));
		g->b.n = (uint8_t)pick(g, g->b.blk);
		int longest = 0;
		for (int i = 0; i < g->b.n; i++) {
			const int k = g->o.n - g->b.blk[i] * LK_CAP;
			longest = k > longest ? k : longest;
		}
		g->b.blen = (uint8_t)(longest >= LK_CAP ? BLEN : longest + OVER);
		g->b.air = burst_ms(g->b.n, g->b.blen);
		if (g->o.air_ms + g->b.air > g->o.most) {
			over(g, DDS_FAILED, g->o.mail ? "The check-in's time on the air ran out: bursts had to be sent again" :
							"Stopped: the rest wouldn't fit in 2.5 minutes on the air");
			return false;
		}
		g->b.no = g->next_no++;
		g->b.state = B_RADIO;
		g->b.ms = now(g);
		dd_msg_t *m = row(g);
		if (m && m->state == DDS_QUEUED) {
			m->state = DDS_SENDING;
			g->box->serial++;
		}
	}
	memset(b, 0, sizeof(*b));
	b->kind = g->o.reliable ? LKK_DATA : LKK_UI;
	b->no = g->b.no;
	b->n = g->b.n;
	b->blen = g->b.blen;
	memcpy(b->dst, g->o.dst, sizeof(b->dst));
	for (int i = 0; i < g->b.n; i++) {
		const uint32_t at = g->b.blk[i] * (uint32_t)LK_CAP, total = (uint32_t)g->o.n;
		const int k = g->o.n - (int)at < LK_CAP ? g->o.n - (int)at : LK_CAP;
		uint8_t *s = b->slot[i];
		if (g->o.is[g->b.blk[i]] & 2)
			b->flags = 1;			// (some of it has been on the air before)
		s[0] = (uint8_t)i;
		s[1] = g->o.msg;
		s[2] = g->o.ptype;
		s[3] = (uint8_t)at;
		s[4] = (uint8_t)(at >> 8);
		s[5] = (uint8_t)(at >> 16);
		s[6] = (uint8_t)total;
		s[7] = (uint8_t)(total >> 8);
		s[8] = (uint8_t)(total >> 16);
		s[9] = (uint8_t)k;
		memcpy(s + 10, g->data + at, (size_t)k);
		b->len[i] = (uint8_t)(10 + k);
	}
	return true;
}

void lk_taken(lk_t *g)
{
	if (g->b.state == B_RADIO) {
		g->b.state = B_AIR;
		g->b.ms = now(g);
	}
}
void lk_refused(lk_t *g, const char *why)
{
	if (g->b.state != B_NONE && g->o.on)
		over(g, DDS_FAILED, why);
}

static void went(lk_t *g)			// its blocks have been on the air, and it counts, once
{
	if (g->b.counted)
		return;
	g->b.counted = true;
	g->o.air_ms += g->b.air;
	for (int i = 0; i < g->b.n; i++)
		g->o.is[g->b.blk[i]] |= 2;
}
static void nothing_new(lk_t *g, const char *why)
{
	g->b.state = B_NONE;
	if (++g->o.tries >= TRIES) {
		over(g, DDS_FAILED, why);
		return;
	}
	g->wait_from = now(g);
	g->wait_ms = RETRY_MS + g->io->rnd() % RETRY_MORE;
	progress(g);
}
static bool all_there(const lk_t *g)
{
	for (int i = 0; i < g->o.nblocks; i++)
		if (!(g->o.is[i] & 1))
			return false;
	return true;
}

void lk_ended(lk_t *g, bool sent)
{
	if (!g->o.on || g->b.state != B_AIR)
		return;
	if (!sent) {
		nothing_new(g, "The radio couldn't send: the channel stayed busy");
		return;
	}
	went(g);
	if (g->o.reliable) {
		g->b.state = B_ACK;
		g->b.ms = now(g);
		progress(g);
		return;
	}
	for (int i = 0; i < g->b.n; i++)	// to everyone: each block goes once
		g->o.is[g->b.blk[i]] |= 1;
	g->b.state = B_NONE;
	if (all_there(g))
		over(g, DDS_SENT, "");
	else
		progress(g);
}

void lk_tick(lk_t *g)
{
	char why[DD_WHY];
	if (g->o.on && g->b.state == B_ACK && past(g, g->b.ms, ACK_MS)) {
		snprintf(why, sizeof(why), "%s didn't acknowledge it", g->o.dst);
		nothing_new(g, why);
	} else if (g->o.on && (g->b.state == B_AIR || g->b.state == B_RADIO) && past(g, g->b.ms, RADIO_MS)) {
		nothing_new(g, "The radio never said how the burst went");
	}
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && past(g, g->in[i].ms, PARTIAL_MS))
			let_go(g, &g->in[i], "It stopped coming");
	int left = 0;
	for (int i = 0; i < g->ndone; i++)
		if (!past(g, g->done[i].ms, DONE_MS))
			g->done[left++] = g->done[i];
	g->ndone = left;
}

// ---- What the radio hears -----------------------------------------------------------------------------------------
static lk_peer_t *peer(lk_t *g, const char *call)
{
	int i = 0;
	while (i < g->npeers && strcmp(g->peer[i].call, call))
		i++;
	lk_peer_t p = { .top = 0 };
	if (i < g->npeers) {
		p = g->peer[i];
	} else {
		if (g->npeers < LK_PEERS)
			g->npeers++;
		else
			i--;
		memcpy(p.call, call, sizeof(p.call));
	}
	memmove(&g->peer[1], &g->peer[0], sizeof(g->peer[0]) * (size_t)i);
	g->peer[0] = p;
	return &g->peer[0];
}

void lk_header(lk_t *g, const lk_head_t *head)
{
	lk_head_t *h = &g->head;
	*h = *head;
	to_call(h->src, head->src);
	to_call(h->dst, head->dst);
	g->headed = true;
	if (!h->src[0])
		return;
	lk_peer_t *p = peer(g, h->src);
	p->top = h->top;
	p->ms = now(g);
	g->moved = true;
	if (h->kind != LKK_ACK)
		return;
	p->level = h->level;			// what it asks for next
	// The acknowledgment of the burst the radio has from us. It can be read before the radio's POLL says the burst has ended
	// (the other radio answers a quarter second after it): it is the proof that it went
	if (!g->o.on || (g->b.state != B_AIR && g->b.state != B_ACK) || strcmp(h->dst, g->call) || strcmp(h->src, g->o.dst) || h->burst != g->b.no)
		return;
	went(g);
	p->acked = true;
	int got = 0;
	for (int i = 0; i < g->b.n; i++)
		if (h->bitmap >> i & 1) {
			g->o.is[g->b.blk[i]] |= 1;
			got++;
		}
	g->b.state = B_NONE;
	if (all_there(g)) {
		over(g, DDS_RECEIVED, "");
	} else if (got) {
		g->o.tries = 0;
		g->wait_ms = 0;
		progress(g);
	} else {
		char why[DD_WHY];
		snprintf(why, sizeof(why), "%s heard it, but none of its blocks", g->o.dst);
		nothing_new(g, why);
	}
}

static bool put(lk_in_t *in, uint32_t from, uint32_t to)	// that much more of it is here. False: it is in too many parts
{
	int at = 0, n = in->parts, out;
	while (at < n && in->part[at].to < from)
		at++;
	out = at;
	while (out < n && in->part[out].from <= to) {
		from = in->part[out].from < from ? in->part[out].from : from;
		to = in->part[out].to > to ? in->part[out].to : to;
		out++;
	}
	if (out == at && n == LK_PARTS)
		return false;
	memmove(&in->part[at + 1], &in->part[out], sizeof(in->part[0]) * (size_t)(n - out));
	in->part[at].from = from;
	in->part[at].to = to;
	in->parts = n - (out - at) + 1;
	return true;
}

static void whole(lk_t *g, lk_in_t *in)
{
	const int d = g->ndone < 24 ? g->ndone++ : 0;
	if (g->ndone == 24 && d == 0) {
		memmove(&g->done[0], &g->done[1], sizeof(g->done[0]) * 23);
		memcpy(g->done[23].src, in->src, sizeof(in->src));
		g->done[23].msg = in->msg;
		g->done[23].total = in->total;
		g->done[23].ms = now(g);
	} else {
		memcpy(g->done[d].src, in->src, sizeof(in->src));
		g->done[d].msg = in->msg;
		g->done[d].total = in->total;
		g->done[d].ms = now(g);
	}
	if (in->ptype == LKP_FILE) {		// checked, unpacked and kept by whoever writes them
		in->whole = true;
		return;
	}
	if (in->ptype == LKP_TEXT) {
		dd_msg_t *m = dd_add(g->box, DDW_LINK, false, DDK_TEXT, DDS_CAME, g->io->utc(), now(g));
		if (m) {
			int k = 0;
			for (uint32_t i = 0; i < in->total && k < DD_TEXT; i++)
				if (in->b[i])
					m->text[k++] = (char)in->b[i];
			m->text[k] = 0;
			m->bytes = m->total = m->done = in->total;
			m->num = !strcmp(in->dst, LK_ALL);
			memcpy(m->call, in->src, sizeof(in->src));
		}
	} else if (in->ptype == LKP_MAIL && g->io->mail) {
		g->io->mail(in->src, in->b, (int)in->total);
	}
	free(in->b);
	in->b = NULL;
	in->on = false;
}

void lk_block(lk_t *g, const lk_block_t *b)
{
	const lk_head_t *h = &g->head;
	if (!g->headed || (h->kind != LKK_DATA && h->kind != LKK_UI) || !h->src[0] || !b->total || b->total > MESSAGE || b->n < 1 ||
	    b->offset + (uint32_t)b->n > b->total || (!g->on && b->ptype != LKP_MAIL))
		return;
	for (int i = 0; i < g->ndone; i++)	// (delivered already: its acknowledgment was lost, and the blocks came again)
		if (g->done[i].msg == b->msg && g->done[i].total == b->total && !strcmp(g->done[i].src, h->src))
			return;
	lk_in_t *in = NULL;
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && g->in[i].msg == b->msg && !strcmp(g->in[i].src, h->src))
			in = &g->in[i];
	if (in && (in->total != b->total || in->ptype != b->ptype)) {
		let_go(g, in, "Another came in its place");
		in = NULL;
	}
	if (!in) {
		for (int i = 0; i < LK_COMING && !(in && !in->on); i++)	// a free place, or that of the one not heard of for the longest
			if (!g->in[i].on || (!g->in[i].whole && (!in || now(g) - g->in[i].ms > now(g) - in->ms)))
				in = &g->in[i];
		if (!in)
			return;
		if (in->on)
			let_go(g, in, "It stopped coming");
		memset(in, 0, sizeof(*in));
		in->b = calloc(1, b->total);
		if (!in->b)
			return;
		in->on = true;
		in->msg = b->msg;
		in->ptype = b->ptype;
		in->total = b->total;
		memcpy(in->src, h->src, sizeof(in->src));
		memcpy(in->dst, h->dst, sizeof(in->dst));
		if (b->ptype == LKP_FILE) {
			dd_msg_t *m = dd_add(g->box, DDW_LINK, false, DDK_FILE, DDS_COMING, g->io->utc(), now(g));
			if (m) {
				m->total = b->total;
				memcpy(m->call, in->src, sizeof(in->src));
				snprintf(m->text, sizeof(m->text), "file");
				in->row = m->id;
			}
		}
	}
	in->ms = now(g);
	memcpy(in->b + b->offset, b->data, (size_t)b->n);
	if (!put(in, b->offset, b->offset + (uint32_t)b->n)) {
		let_go(g, in, "It came in too many parts");
		return;
	}
	dd_msg_t *m = in->row ? dd_get(g->box, in->row) : NULL;
	if (m) {
		m->done = 0;
		for (int i = 0; i < in->parts; i++)
			m->done += in->part[i].to - in->part[i].from;
		if (!in->part[0].from && in->part[0].to >= 2 && in->b[0] == 1 && in->part[0].to >= 2u + in->b[1] && in->b[1] <= DD_NAME)
			snprintf(m->text, sizeof(m->text), "%.*s", in->b[1], (const char *)in->b + 2);	// (its name is here)
		g->box->serial++;
	}
	if (in->parts == 1 && !in->part[0].from && in->part[0].to == in->total)
		whole(g, in);
}

int lk_came(const lk_t *g)
{
	for (int i = 0; i < LK_COMING; i++)
		if (g->in[i].on && g->in[i].whole)
			return i;
	return -1;
}
void lk_kept(lk_t *g, int i, const char *name, const char *file, uint32_t size, int kind, int w, int h, const char *why)
{
	lk_in_t *in = &g->in[i];
	dd_msg_t *m = in->row ? dd_get(g->box, in->row) : NULL;
	if (m && name[0])
		snprintf(m->text, sizeof(m->text), "%s", name);
	if (m && why) {
		dd_fail(g->box, m, why);
	} else if (m) {
		m->state = DDS_CAME;
		m->kind = (uint8_t)kind;
		m->bytes = m->orig = size;
		m->done = m->total;
		m->w = (uint16_t)w;
		m->h = (uint16_t)h;
		snprintf(m->file, sizeof(m->file), "%s", file);
		g->box->serial++;
	}
	free(in->b);
	in->b = NULL;
	in->on = false;
}
