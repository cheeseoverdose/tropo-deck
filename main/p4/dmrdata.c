// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Messages and files over DMR data (dmrdata.h): the format and what follows what, as in Tropo Pi's pi/dmr_link.py
#include "dmrdata.h"
#include "../inbox.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRIES		4		// the radio's tries of one datagram, unless it says another number
#define BLOCK		10		// bytes of one that a block carries: rate 1/2, as the DM-32UV sends it
#define SLACK_MS	3000u		// kept back of the time on the air for what the radio sends unasked: its acknowledgments
#define RECEIPT_MS	30000u		// the other station's receipt comes within this, or it didn't
#define DUP_MS		600000u		// the same number from the same station within this: the same one again
#define IDLE_MS		180000u		// a file whose pieces stopped coming this long ago is given up
#define LOOK_MS		250u
#define TEST_MOST	64		// pieces of somebody's test
static const char FILLER[] = "TROPO LINK TEST. ";

static uint32_t now(const dg_t *g) { return g->io->ms(); }
static bool past(const dg_t *g, uint32_t since, uint32_t ms) { return now(g) - since >= ms; }
static int bits(uint64_t v)
{
	int n = 0;
	for (; v; v &= v - 1)
		n++;
	return n;
}
static int pieces(int bytes) { return bytes <= DG_PIECE ? 1 : (bytes + DG_PIECE - 1) / DG_PIECE; }

// One try of a confirmed datagram on the air: two preambles, its header, its blocks (the UDP header, squeezed into 9 bytes or
// whole at 28, the payload and the CRC-32), the terminator; 60 ms each
static uint32_t try_ms(int payload, int header, int block) { return (uint32_t)(4 + (header + payload + 4 + block - 1) / block) * 60u; }
static uint32_t worst(const dg_t *g, int payload) { return (uint32_t)g->tries * try_ms(payload, 28, g->block); }

uint32_t dg_air_ms(const dg_t *g, int bytes)
{
	uint32_t t = 0;
	for (int left = bytes, i = pieces(bytes); i > 0; i--, left -= DG_PIECE)
		t += try_ms(40 + (left < DG_PIECE ? left : DG_PIECE), 9, g->block);	// (our line, about 40 bytes, before the piece)
	return t;
}

// ---- Names and callsigns ------------------------------------------------------------------------------------------
bool dg_call_ok(const char *c)		// ZL1ABC, ZL1ABC-7
{
	int n = 0;
	while ((c[n] >= 'A' && c[n] <= 'Z') || (c[n] >= '0' && c[n] <= '9'))
		n++;
	if (n < 3 || n > 7)
		return false;
	if (!c[n])
		return true;
	const char *s = c + n + 1;
	return c[n] == '-' && s[0] >= '0' && s[0] <= '9' && (!s[1] || (s[0] == '1' && s[1] >= '0' && s[1] <= '5' && !s[2]));
}
static void base(char out[8], const char *call)
{
	int n = (int)strcspn(call, "-");
	n = n > 7 ? 7 : n;
	memcpy(out, call, (size_t)n);
	out[n] = 0;
}

static int back(const char *t, int n)	// where the last letter of the first n bytes begins
{
	n--;
	while (n > 0 && ((uint8_t)t[n] & 0xC0) == 0x80)
		n--;
	return n < 0 ? 0 : n;
}
void dg_clean_name(char *out, int max, const char *name)
{
	char t[256];
	int n = 0;
	while (*name == ' ')
		name++;
	for (; *name && n < (int)sizeof(t) - 1; name++) {
		const uint8_t c = (uint8_t)*name;
		if (!n && c == '.')
			continue;	// (nothing hidden)
		t[n++] = c < 0x20 || c == 0x7F || c == '/' || c == '\\' ? '_' : (char)c;
	}
	while (n && t[n - 1] == ' ')
		n--;
	t[n] = 0;
	if (!n)
		n = snprintf(t, sizeof(t), "file");
	while (n > max) {
		char *dot = strrchr(t, '.');
		if (dot && dot > t && n - (dot - t) - 1 < 10) {
			const int at = (int)(dot - t), k = back(t, at);
			memmove(t + k, dot, (size_t)(n - at) + 1);
			n -= at - k;
			if (k == 0)	// (nothing left before its ending: that goes too)
				dot = NULL;
			if (dot)
				continue;
		}
		if (n > max) {
			n = back(t, n);
			t[n] = 0;
		}
	}
	memcpy(out, t, (size_t)n + 1);
}

const char *dg_who(const dg_t *g, uint32_t id)
{
	for (int i = 0; i < g->ncalls; i++)
		if (g->calls[i].id == id)
			return g->calls[i].call;
	return NULL;
}
static void heard_from(dg_t *g, uint32_t id, const char *call)
{
	int i = 0;
	while (i < g->ncalls && g->calls[i].id != id)
		i++;
	if (i == g->ncalls && g->ncalls < DG_CALLS)
		g->ncalls++;
	if (i == DG_CALLS)
		i--;
	memmove(&g->calls[1], &g->calls[0], sizeof(g->calls[0]) * (size_t)i);
	g->calls[0].id = id;
	base(g->calls[0].call, call);
}
static bool answers(const dg_t *g, uint32_t id)	// a station sends receipts to its own callsign's: ours, or one not heard from yet
{
	const char *c = dg_who(g, id);
	return !c || !strcmp(c, g->call);
}

// ---- The beginning, and the radio ---------------------------------------------------------------------------------
void dg_init(dg_t *g, const dg_io_t *io, dd_box_t *box, uint32_t seed)
{
	memset(g, 0, sizeof(*g));
	g->io = io;
	g->box = box;
	g->tries = TRIES;
	g->block = BLOCK;
	g->last_num = seed % 65535u;
	g->test.rcpt = -1;
}

void dg_radio(dg_t *g, const char *call, uint32_t own_id, int tries, int block)
{
	if (dg_call_ok(call))
		base(g->call, call);
	else
		g->call[0] = 0;
	g->own_id = own_id;
	g->tries = tries >= 1 && tries <= 8 ? tries : TRIES;
	g->block = block == 10 || block == 16 || block == 22 ? block : BLOCK;
}

static uint16_t number(dg_t *g)		// 1 to 65535 in turn: with our DMR ID it names one of ours
{
	g->last_num = g->last_num % 65535u + 1u;
	return (uint16_t)g->last_num;
}

static dd_msg_t *going(dg_t *g) { return g->a.on && !g->a.test ? dd_get(g->box, g->a.row) : NULL; }

static void test_over(dg_t *g, int state, const char *why)
{
	g->test.state = (uint8_t)state;
	snprintf(g->test.why, sizeof(g->test.why), "%s", why);
	g->moved = true;
}

static void __attribute__((format(printf, 2, 3))) failed(dg_t *g, const char *fmt, ...)	// what goes now goes no further
{
	char why[DD_WHY];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(why, sizeof(why), fmt, ap);
	va_end(ap);
	dd_msg_t *m = going(g);
	if (g->a.on && g->a.test) {
		g->test.acked = g->a.acked;
		test_over(g, DGT_FAILED, why);
	} else if (m) {
		m->done = g->a.acked;
		m->air_ms = g->a.air_ms;
		dd_fail(g->box, m, why);
	}
	g->a.on = false;
	g->poll_now = true;
}

void dg_over(dg_t *g, const char *why)
{
	g->nrcpt = g->nside = 0;
	if (g->a.on)
		failed(g, "%s", why);
	g->settling.on = false;
	g->air_known = false;
}

static void let_go(dg_t *g, dg_in_t *in, const char *why)	// one that was coming doesn't any more
{
	dd_msg_t *m = in->row ? dd_get(g->box, in->row) : NULL;
	char t[DD_WHY];
	if (m) {
		snprintf(t, sizeof(t), "%.60s: %d of its %d pieces came", why, bits(in->got), in->n);
		dd_fail(g->box, m, t);
	}
	in->on = false;
}

void dg_on(dg_t *g, bool on)
{
	static const char off[] = "DMR data was turned off";
	if (on == g->on)
		return;
	g->on = on;
	g->moved = true;
	if (on)
		return;
	dg_over(g, off);
	if (g->test_wanted || g->test.state == DGT_WAITING)
		dg_try_stop(g);
	dd_stop(g->box, DDW_DMR, false, off);
	for (int i = 0; i < DG_COMING; i++)
		if (g->in[i].on && !g->in[i].whole)
			let_go(g, &g->in[i], off);
	g->want = 0;
}

bool dg_busy(const dg_t *g) { return g->nrcpt || g->a.on || g->test_wanted || dd_waiting(g->box, DDW_DMR); }

// ---- The test -----------------------------------------------------------------------------------------------------
static bool testing(const dg_t *g) { return g->test.state >= DGT_QUEUED && g->test.state <= DGT_WAITING; }
const char *dg_try(dg_t *g, bool speed, uint32_t peer)
{
	if (testing(g))
		return "A test is under way";
	if (!g->on)
		return "Turn DMR data on first";
	if (!peer)
		return "Say which station first";
	memset(&g->test, 0, sizeof(g->test));
	g->test.state = DGT_QUEUED;
	g->test.speed = speed;
	g->test.peer = peer;
	g->test.pieces = speed ? DG_SPEED : 1;
	g->test.rcpt = -1;
	g->test_wanted = g->moved = true;
	return NULL;
}
void dg_try_stop(dg_t *g)
{
	if (g->a.on && g->a.test) {
		failed(g, "Stopped");
	} else if (testing(g)) {
		g->test_wanted = false;
		for (int i = 0; i < 8; i++)
			if (g->waiting[i].on && g->waiting[i].test)
				g->waiting[i].on = false;
		test_over(g, g->test.state == DGT_WAITING ? DGT_DONE : DGT_FAILED, "Stopped");
	}
}

void dg_stop(dg_t *g, uint32_t row)
{
	dd_msg_t *m = dd_get(g->box, row);
	if (g->a.on && !g->a.test && g->a.row == row)
		failed(g, "Stopped");
	else if (m && m->state == DDS_QUEUED)
		dd_fail(g->box, m, "Stopped");
	for (int i = 0; i < DG_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && g->in[i].row == row && row)
			let_go(g, &g->in[i], "Stopped");
}

// ---- What goes to the radio ---------------------------------------------------------------------------------------
static int piece(const dg_t *g, int i, uint8_t *out)	// that piece of what goes now, as a datagram; out NULL: only how long it is
{
	uint8_t none[DG_PAYLOAD + 1];
	uint8_t *const o = out ? out : none;
	const dd_msg_t *m = g->a.test ? NULL : dd_get(g->box, g->a.row);
	int n;
	if (g->a.test) {
		n = snprintf((char *)o, DG_PAYLOAD, "%s TP1 T %u %d %d\n", g->call, g->a.num, i, g->a.n);
		for (int k = 0; n < g->a.size; n++, k++)
			o[n] = (uint8_t)FILLER[k % (int)(sizeof(FILLER) - 1)];
		return n;
	}
	if (!m)
		return 0;
	if (m->kind == DDK_TEXT) {
		const int k = (int)strlen(m->text);
		n = snprintf((char *)o, DG_PAYLOAD, "%s TP1 M %u\n", g->call, g->a.num);
		if (n + k > DG_PAYLOAD)
			return 0;
		memcpy(o + n, m->text, (size_t)k);
		return n + k;
	}
	const int at = i * DG_PIECE, k = g->a.size - at < DG_PIECE ? g->a.size - at : DG_PIECE;
	n = snprintf((char *)o, DG_PAYLOAD, "%s TP1 F %u %d %d %d %08lx", g->call, g->a.num, i, g->a.n, g->a.size, (unsigned long)g->a.crc);
	if (i == 0)
		n += snprintf((char *)o + n, (size_t)(DG_PAYLOAD - n), " %c %s", g->a.k, g->a.name);
	o[n++] = '\n';
	if (n + k > DG_PAYLOAD)
		return 0;
	memcpy(o + n, g->blob + at, (size_t)k);
	return n + k;
}

uint32_t dg_wants(const dg_t *g) { return g->want; }
void dg_file(dg_t *g, uint32_t row, char k, const uint8_t *b, int n)
{
	dd_msg_t *m = dd_get(g->box, row);
	if (g->want != row)
		return;
	g->want = 0;
	if (!m || m->state != DDS_QUEUED)
		return;
	if (n < 1 || n > DG_FILE) {
		dd_fail(g->box, m, n < 1 ? "Its file has gone" : "The file is too big to go");
		return;
	}
	memcpy(g->blob, b, (size_t)n);
	g->nblob = n;
	g->blob_k = k;
	g->have = row;
}

static void begin(dg_t *g)
{
	if (g->test_wanted) {
		g->test_wanted = false;
		memset(&g->a, 0, sizeof(g->a));
		g->a.on = g->a.test = true;
		g->a.serial = ++g->serial;
		g->a.dst = g->test.peer;
		g->a.num = g->test.num = number(g);
		g->a.n = g->test.pieces;
		g->a.size = g->test.speed ? DG_PAYLOAD : 64;
		g->test.bytes = (uint16_t)(g->a.n * g->a.size);
		g->test.state = DGT_RUNNING;
		g->moved = true;
		return;
	}
	dd_msg_t *m = dd_next(g->box, DDW_DMR);
	if (!m)
		return;
	if (m->kind != DDK_TEXT && g->have != m->id) {	// (its file is asked for: whoever reads them brings it)
		g->want = m->id;
		return;
	}
	memset(&g->a, 0, sizeof(g->a));
	g->a.on = true;
	g->a.row = m->id;
	g->a.serial = ++g->serial;
	g->a.dst = m->peer;
	g->a.num = m->num = number(g);
	g->a.n = 1;
	m->crc = 0;
	if (m->kind == DDK_TEXT) {
		m->bytes = (uint32_t)strlen(m->text);
	} else {
		g->a.size = g->nblob;
		g->a.crc = m->crc = inbox_crc32(g->blob, (uint32_t)g->nblob);
		g->a.n = (uint8_t)pieces(g->nblob);
		g->a.k = g->blob_k;
		dg_clean_name(g->a.name, DG_NAME, m->text);
		m->bytes = (uint32_t)g->nblob;
		g->have = 0;
	}
	m->total = g->a.n;
	m->done = 0;
	m->air_ms = 0;
	m->rcpt = DDR_WAIT;
	m->why[0] = 0;
	g->box->serial++;
	if (!piece(g, 0, NULL))
		failed(g, m->kind == DDK_TEXT ? "The message is too long" : "Its name is too long");
}

static uint32_t reserved(const dg_t *g)	// the most that what the radio has of ours, or has just had, can add to its count of air time
{
	uint32_t t = 0;
	const uint64_t held = g->a.out | g->a.stale;
	for (int i = 0; i < g->a.n && i < 64; i++)
		if (held >> i & 1)
			t += worst(g, piece(g, i, NULL));
	for (int i = 0; i < g->nside; i++)
		t += g->side[i].worst;
	return t;
}

bool dg_next(dg_t *g, dg_out_t *o)
{
	if (g->nrcpt) {
		o->dst = g->rcpt[0].dst;
		o->confirmed = true;
		o->ref = (dg_ref_t){ DGR_RECEIPT, 0, g->rcpt[0].serial };
		o->n = g->rcpt[0].n;
		memcpy(o->b, g->rcpt[0].line, (size_t)o->n);
		return true;
	}
	if (!g->a.on && g->call[0] && g->own_id && g->on)
		begin(g);
	if (g->a.on && !g->a.test && !going(g))		// (it has been deleted)
		g->a.on = false;
	// One piece at a time until the other radio has acknowledged one: when it isn't there, only that first one is tried
	if (!g->a.on || g->a.next >= g->a.n || bits(g->a.out) >= (g->a.acked ? DG_WINDOW : 1))
		return false;
	const int n = piece(g, g->a.next, o->b);
	// Never past its time on the air: a piece goes only if it fits with every try it may take, on top of the radio's count so
	// far and the most that everything of ours it has, or just had, can add to that
	if (g->a.air_ms + reserved(g) + SLACK_MS + worst(g, n) > DG_AIR_MS) {
		bool ended = g->a.stale != 0;
		for (int i = 0; i < g->nside; i++)
			ended |= g->side[i].ended;
		if (ended)
			g->poll_now = true;	// the radio's count with what has just ended in it: then there may be room
		else if (!g->a.out && !g->nside)
			failed(g, "The rest wouldn't fit in 2.5 minutes on the air: %d of its %d pieces went", g->a.acked, g->a.n);
		return false;			// else what the radio has may take fewer tries than the most: then there is room
	}
	o->dst = g->a.dst;
	o->confirmed = true;
	o->ref = (dg_ref_t){ DGR_PIECE, g->a.next, g->a.serial };
	o->n = n;
	return true;
}

void dg_handed(dg_t *g, const dg_ref_t *r, int n)
{
	if (r->what == DGR_RECEIPT) {
		if (!g->nrcpt || g->rcpt[0].serial != r->serial)
			return;
		memmove(&g->rcpt[0], &g->rcpt[1], sizeof(g->rcpt[0]) * (size_t)(--g->nrcpt));
		if (g->nside < 8) {
			g->side[g->nside].serial = r->serial;
			g->side[g->nside].worst = worst(g, n);
			g->side[g->nside++].ended = false;
		}
		return;
	}
	if (r->what != DGR_PIECE || !g->a.on || r->serial != g->a.serial)
		return;
	g->a.out |= 1ull << r->piece;
	if (r->piece >= g->a.next)
		g->a.next = (uint8_t)(r->piece + 1);
	if (!g->a.begun) {
		g->a.begun = true;
		g->a.first_ms = now(g);
		dd_msg_t *m = going(g);
		if (m) {
			m->state = DDS_SENDING;
			g->box->serial++;
		}
	}
}

void dg_refused(dg_t *g, const dg_ref_t *r, const char *why)
{
	if (r->what == DGR_RECEIPT) {
		if (g->nrcpt && g->rcpt[0].serial == r->serial)
			memmove(&g->rcpt[0], &g->rcpt[1], sizeof(g->rcpt[0]) * (size_t)(--g->nrcpt));
	} else if (r->what == DGR_PIECE && g->a.on && r->serial == g->a.serial) {
		failed(g, "%s", why);
	}
}

static void wait_for(dg_t *g, bool test, uint32_t row)
{
	int at = 0;
	for (int i = 1; i < 8; i++)	// (a free place, or the one that has waited longest)
		if (g->waiting[at].on && (!g->waiting[i].on || now(g) - g->waiting[i].since > now(g) - g->waiting[at].since))
			at = i;
	g->waiting[at].on = true;
	g->waiting[at].test = test;
	g->waiting[at].row = row;
	g->waiting[at].peer = g->a.dst;
	g->waiting[at].num = g->a.num;
	g->waiting[at].since = now(g);
}

static void all_there(dg_t *g)		// every piece has been acknowledged by the other radio
{
	const bool answer = answers(g, g->a.dst);
	dd_msg_t *m = going(g);
	g->settling.on = true;
	g->settling.test = g->a.test;
	g->settling.row = g->a.row;
	g->settling.air_ms = g->a.air_ms;
	g->poll_now = true;
	if (g->a.test) {
		g->test.acked = g->a.acked;
		g->test.ack_ms = now(g) - g->a.first_ms;
		g->test.state = answer ? DGT_WAITING : DGT_DONE;
		g->moved = true;
	} else if (m) {
		m->state = DDS_THERE;
		m->done = g->a.acked;
		m->air_ms = g->a.air_ms;
		m->rcpt = answer ? DDR_WAIT : DDR_NONE;
		g->box->serial++;
	}
	if (answer && (g->a.test || m))
		wait_for(g, g->a.test, g->a.row);
	g->a.on = false;
}

const char *dg_dropped(int detail)
{
	static const char *const why[] = { [2] = "its data service was busy too long", [3] = "it waited too long", [4] = "it has no DMR ID", [5] = "it is too long",
					   [DG_CANCELED] = "data mode ended on it" };
	return detail == DG_NO_END ? "it never said how it ended" : detail > 1 && detail <= DG_CANCELED ? why[detail] : NULL;
}

void dg_ended(dg_t *g, const dg_ref_t *r, int how, int detail)
{
	if (r->what == DGR_RECEIPT) {
		for (int i = 0; i < g->nside; i++)
			if (g->side[i].serial == r->serial)
				g->side[i].ended = true;
		return;
	}
	const uint64_t bit = 1ull << (r->piece & 63);
	if (r->what != DGR_PIECE || !g->a.on || r->serial != g->a.serial || !(g->a.out & bit))
		return;
	g->a.out &= ~bit;
	g->a.stale |= bit;
	if (how == DG_NOT_DELIVERED) {
		failed(g, "The other radio (%lu) didn't acknowledge it: %d tries", (unsigned long)g->a.dst, g->tries);
	} else if (how != DG_DELIVERED) {
		const char *w = dg_dropped(detail);
		if (w)
			failed(g, "The radio didn't send it: %s", w);
		else
			failed(g, "The radio didn't send it (%d)", detail);
	} else {
		dd_msg_t *m = going(g);
		g->a.acked++;
		if (g->a.test) {
			g->test.acked = g->a.acked;
			g->moved = true;
		} else if (m) {
			m->done = g->a.acked;
			g->box->serial++;
		}
		if (g->a.acked == g->a.n)
			all_there(g);
	}
}

void dg_air(dg_t *g, uint32_t total)
{
	const uint32_t more = g->air_known && total >= g->air_last ? total - g->air_last : 0;
	g->air_last = total;
	g->air_known = true;
	int left = 0;
	for (int i = 0; i < g->nside; i++)	// what has ended is in the count now
		if (!g->side[i].ended)
			g->side[left++] = g->side[i];
	g->nside = left;
	if (g->settling.on) {			// the one that was just acknowledged: the radio was asked at once, before the next began
		g->settling.on = false;
		const uint32_t t = g->settling.air_ms + more;
		if (g->settling.test) {
			g->test.air_ms = t;
			g->moved = true;
		} else {
			dd_msg_t *m = dd_get(g->box, g->settling.row);
			if (m && more) {
				m->air_ms = t;
				g->box->serial++;
			}
		}
		return;
	}
	if (!g->a.on)
		return;
	g->a.air_ms += more;
	g->a.stale = 0;
	dd_msg_t *m = going(g);
	if (m && more) {
		m->air_ms = g->a.air_ms;
		g->box->serial++;
	}
	if (g->a.air_ms >= DG_AIR_MS)		// (dg_next keeps it from this; the radio's own traffic still could)
		failed(g, "Stopped at 2.5 minutes on the air: %d of its %d pieces went", g->a.acked, g->a.n);
}

// ---- What the radio hears -----------------------------------------------------------------------------------------
typedef struct { const char *p; int left; bool none; } words_t;
static int word(words_t *w, const char **t)	// the next word of a line, its length; none: there wasn't one
{
	if (w->left < 0) {
		w->none = true;
		*t = "";
		return 0;
	}
	int n = 0;
	*t = w->p;
	while (n < w->left && w->p[n] != ' ')
		n++;
	w->p += n + 1;
	w->left -= n + 1;
	return n;
}
static bool num(words_t *w, long max, int radix, uint32_t *v)
{
	const char *t;
	const int n = word(w, &t);
	uint64_t x = 0;
	if (w->none || n < 1 || n > 10)
		return false;
	for (int i = 0; i < n; i++) {
		const char c = t[i];
		const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
		if (d >= radix)
			return false;
		x = x * (unsigned)radix + (unsigned)d;
	}
	*v = (uint32_t)x;
	return x <= (max < 0 ? 0xFFFFFFFFull : (uint64_t)max);
}

static void __attribute__((format(printf, 4, 5))) receipt(dg_t *g, uint32_t dst, bool mine, const char *fmt, ...)
{
	if (!mine || !g->call[0] || g->nrcpt >= 8)
		return;
	char t[40];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	g->rcpt[g->nrcpt].dst = dst;
	g->rcpt[g->nrcpt].serial = ++g->serial;
	g->rcpt[g->nrcpt].n = (uint8_t)snprintf(g->rcpt[g->nrcpt].line, sizeof(g->rcpt[0].line), "%s TP1 R %s", g->call, t);
	g->nrcpt++;
}

static dd_msg_t *same(dg_t *g, uint32_t src, uint32_t n, int kind)	// one with that number from there a short while ago: the same again
{
	for (int i = g->box->n - 1; i >= 0; i--) {
		dd_msg_t *m = &g->box->m[i];
		if (m->way == DDW_DMR && !m->out && m->peer == src && m->num == n && m->ms && now(g) - m->ms < DUP_MS)
			return (m->kind != DDK_TEXT) == (kind != DDK_TEXT) ? m : NULL;
	}
	return NULL;
}

static dd_msg_t *add_in(dg_t *g, uint32_t src, const char *call, uint32_t n, int kind, int state)
{
	dd_msg_t *m = dd_add(g->box, DDW_DMR, false, kind, state, g->io->utc(), now(g));
	if (!m)
		return NULL;
	m->peer = src;
	m->num = (uint16_t)n;
	snprintf(m->call, sizeof(m->call), "%s", call);
	return m;
}

static void text_came(dg_t *g, uint32_t src, const char *call, uint32_t n, const uint8_t *b, int len, bool mine)
{
	char t[DG_TEXT + 1];
	int k = 0;
	len = len > DG_TEXT ? DG_TEXT : len;
	for (int i = 0; i < len; i++)
		if (b[i])
			t[k++] = (char)b[i];
	t[k] = 0;
	const dd_msg_t *old = same(g, src, n, DDK_TEXT);
	if (!old || strcmp(old->text, t)) {
		dd_msg_t *m = add_in(g, src, call, n, DDK_TEXT, DDS_CAME);
		if (!m)
			return;
		memcpy(m->text, t, (size_t)k + 1);
		m->bytes = (uint32_t)k;
	}
	receipt(g, src, mine, "%lu M", (unsigned long)n);
}

static dg_in_t *coming(dg_t *g, uint32_t src, uint32_t n, bool test)
{
	for (int i = 0; i < DG_COMING; i++)
		if (g->in[i].on && g->in[i].src == src && g->in[i].num == n && g->in[i].test == test)
			return &g->in[i];
	return NULL;
}
static dg_in_t *room(dg_t *g, uint32_t src, uint32_t n)
{
	for (int i = 0; i < DG_COMING; i++) {
		dg_in_t *in = &g->in[i];
		if (in->on)
			continue;
		memset(in, 0, offsetof(dg_in_t, b));
		in->on = true;
		in->src = src;
		in->num = (uint16_t)n;
		return in;
	}
	return NULL;
}

static void file_came(dg_t *g, uint32_t src, const char *call, uint32_t num_, words_t *w, const uint8_t *b, int len, bool mine)
{
	uint32_t i, n, size, crc;
	if (!num(w, 63, 10, &i) || !num(w, 63, 10, &n) || !num(w, DG_FILE, 10, &size) || !num(w, -1, 16, &crc))
		return;
	if (i >= n || !size || (int)n != pieces((int)size) || len != (i < n - 1 ? DG_PIECE : (int)(size - (n - 1) * DG_PIECE)))
		return;
	dg_in_t *in = coming(g, src, num_, false);
	if (in && in->whole)
		return;			// (all of it is here, and being kept: then its receipt goes)
	if (in && (in->n != n || in->size != size || in->crc != crc)) {
		let_go(g, in, "Another came in its place");
		in = NULL;
	}
	if (!in) {
		in = room(g, src, num_);
		if (!in)
			return;
		in->n = (uint8_t)n;
		in->size = size;
		in->crc = crc;
		const dd_msg_t *old = same(g, src, num_, DDK_FILE);
		in->again = old && old->state == DDS_CAME && old->crc == crc;
		if (!in->again) {
			dd_msg_t *m = add_in(g, src, call, num_, DDK_FILE, DDS_COMING);
			if (!m) {
				in->on = false;
				return;
			}
			m->bytes = size;
			m->crc = crc;
			m->total = n;
			snprintf(m->text, sizeof(m->text), "file");
			in->row = m->id;
		}
	}
	in->mine = mine;
	in->last_ms = now(g);
	memcpy(in->b + i * DG_PIECE, b, (size_t)len);
	in->got |= 1ull << i;
	dd_msg_t *m = in->row ? dd_get(g->box, in->row) : NULL;
	if (i == 0) {
		const char *t;
		const int k = word(w, &t);
		if (!w->none && k == 1 && (*t == 'P' || *t == 'Z' || *t == 'B') && w->left >= 0) {
			char name[128];
			snprintf(name, sizeof(name), "%.*s", w->left, w->p);
			in->k = *t;
			dg_clean_name(in->name, DG_NAME, name);
			if (m) {
				m->kind = in->k == 'P' ? DDK_PHOTO : DDK_FILE;
				snprintf(m->text, sizeof(m->text), "%s", in->name);
			}
		}
	}
	const int here = bits(in->got);
	if (m) {
		m->done = (uint32_t)here;
		g->box->serial++;
	}
	if (here < (int)n) {
		if (i == n - 1)
			receipt(g, src, mine, "%lu F miss %d", (unsigned long)num_, (int)n - here);
		return;
	}
	if (in->again) {
		receipt(g, src, mine, "%lu F ok", (unsigned long)num_);
		in->on = false;
	} else if (!in->k || inbox_crc32(in->b, size) != crc) {
		if (m)
			dd_fail(g->box, m, "It came damaged: its check doesn't match");
		receipt(g, src, mine, "%lu F bad", (unsigned long)num_);
		in->on = false;
	} else {
		in->whole = true;
	}
}

int dg_came(const dg_t *g)
{
	for (int i = 0; i < DG_COMING; i++)
		if (g->in[i].on && g->in[i].whole)
			return i;
	return -1;
}
void dg_kept(dg_t *g, int i, const char *file, uint32_t orig, int w, int h, const char *why)
{
	dg_in_t *in = &g->in[i];
	dd_msg_t *m = dd_get(g->box, in->row);
	in->on = false;
	if (why) {
		if (m)
			dd_fail(g->box, m, why);
		if (!strncmp(why, "It came damaged", 15))
			receipt(g, in->src, in->mine, "%u F bad", in->num);
		return;
	}
	if (m) {
		m->state = DDS_CAME;
		m->orig = orig;
		m->w = (uint16_t)w;
		m->h = (uint16_t)h;
		snprintf(m->file, sizeof(m->file), "%s", file);
		g->box->serial++;
	}
	receipt(g, in->src, in->mine, "%u F ok", in->num);
}

static void test_came(dg_t *g, uint32_t src, uint32_t num_, words_t *w, bool mine)
{
	uint32_t i, n;
	if (!num(w, TEST_MOST - 1, 10, &i) || !num(w, TEST_MOST, 10, &n) || i >= n)
		return;
	dg_in_t *in = coming(g, src, num_, true);
	if (!in) {
		if (n == 1) {		// (a short one is over at once: it takes no place)
			receipt(g, src, mine, "%lu T 1", (unsigned long)num_);
			return;
		}
		in = room(g, src, num_);
		if (!in)
			return;
		in->test = true;
		in->n = (uint8_t)n;
	}
	in->got |= 1ull << i;
	in->last_ms = now(g);
	if (i == n - 1) {
		receipt(g, src, mine, "%lu T %d", (unsigned long)num_, bits(in->got));
		in->on = false;
	}
}

static void receipt_came(dg_t *g, uint32_t src, uint32_t num_, words_t *w)
{
	const char *t;
	const int k = word(w, &t);
	int at = 0;
	while (at < 8 && !(g->waiting[at].on && g->waiting[at].peer == src && g->waiting[at].num == num_))
		at++;
	if (k != 1)
		return;
	if (*t == 'T') {
		uint32_t got;
		if (at < 8 && g->waiting[at].test && g->test.state == DGT_WAITING && g->test.num == num_ && num(w, TEST_MOST, 10, &got)) {
			g->test.rcpt = (int8_t)got;
			g->test.rcpt_ms = now(g) - g->waiting[at].since;
			g->test.state = DGT_DONE;
			g->waiting[at].on = false;
			g->moved = true;
		}
		return;
	}
	dd_msg_t *m = NULL;			// ours with that number to that station that still waits for it, the newest
	for (int i = g->box->n - 1; i >= 0 && !m; i--) {
		dd_msg_t *x = &g->box->m[i];
		if (x->way == DDW_DMR && x->out && x->peer == src && x->num == num_ && (x->state == DDS_SENDING || x->state == DDS_THERE))
			m = x;
	}
	if (!m || *t != (m->kind == DDK_TEXT ? 'M' : 'F'))
		return;
	char how[8] = "ok";
	uint32_t count = 0;
	if (*t == 'F') {
		const char *h;
		const int l = word(w, &h);
		if (w->none || l > 4)
			return;
		snprintf(how, sizeof(how), "%.*s", l, h);
		if (!strcmp(how, "miss") && !num(w, 64, 10, &count))
			return;
	}
	if (at < 8)
		g->waiting[at].on = false;
	const bool now_going = g->a.on && !g->a.test && g->a.row == m->id;	// (before the radio has said the last piece's end)
	m->rcpt = DDR_CAME;
	if (!strcmp(how, "ok")) {
		m->state = DDS_RECEIVED;
		m->done = m->total;
		g->box->serial++;
	} else {
		char why[DD_WHY];
		if (!strcmp(how, "miss"))
			snprintf(why, sizeof(why), "The other station missed %lu of its %lu pieces", (unsigned long)count, (unsigned long)m->total);
		else
			snprintf(why, sizeof(why), "It reached the other station damaged");
		dd_fail(g->box, m, why);
	}
	if (now_going) {
		g->settling.on = true;
		g->settling.test = false;
		g->settling.row = m->id;
		g->settling.air_ms = g->a.air_ms;
		g->a.on = false;
		g->poll_now = true;
	}
}

void dg_receive(dg_t *g, uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *p, int n)
{
	(void)sport;
	char line[164], call[12];
	if (dport != DG_PORT || n < 1)
		return;
	const uint8_t *nl = memchr(p, '\n', (size_t)n);
	const int l = nl ? (int)(nl - p) : n;
	if (l > 160 || memchr(p, 0, (size_t)l))
		return;
	memcpy(line, p, (size_t)l);
	line[l] = 0;
	const uint8_t *b = nl ? nl + 1 : p + n;
	const int len = (int)(p + n - b);
	words_t w = { line, l, false };
	const char *t, *v, *k;
	uint32_t num_;
	const int nc = word(&w, &t), nv = word(&w, &v), nk = word(&w, &k);
	if (w.none || nc > 10 || nv != 3 || memcmp(v, "TP1", 3) || nk != 1)
		return;
	snprintf(call, sizeof(call), "%.*s", nc, t);
	if (!dg_call_ok(call))
		return;
	if (*k == 'E') {
		if (g->io->mail && nl && w.left < 0)
			g->io->mail(src, call, b, len);
		return;
	}
	if (!g->on || !num(&w, 65535, 10, &num_) || !num_)
		return;			// (off, its data mode may still be on for mail)
	heard_from(g, src, call);
	char whose[8];
	base(whose, call);
	const bool mine = g->call[0] && !strcmp(whose, g->call);
	switch (*k) {
	case 'M': text_came(g, src, call, num_, b, len, mine); break;
	case 'F': file_came(g, src, call, num_, &w, b, len, mine); break;
	case 'T': test_came(g, src, num_, &w, mine); break;
	case 'R': receipt_came(g, src, num_, &w); break;
	default: break;
	}
}

// ---- As time goes by ----------------------------------------------------------------------------------------------
void dg_tick(dg_t *g)
{
	if (!past(g, g->look_ms, LOOK_MS))
		return;
	g->look_ms = now(g);
	for (int i = 0; i < 8; i++) {
		if (!g->waiting[i].on || !past(g, g->waiting[i].since, RECEIPT_MS))
			continue;
		g->waiting[i].on = false;
		if (g->waiting[i].test) {
			if (g->test.state == DGT_WAITING)
				test_over(g, DGT_DONE, "");
		} else {
			dd_msg_t *m = dd_get(g->box, g->waiting[i].row);
			if (m && m->state == DDS_THERE) {
				m->rcpt = DDR_NONE;
				g->box->serial++;
			}
		}
	}
	for (int i = 0; i < DG_COMING; i++)
		if (g->in[i].on && !g->in[i].whole && past(g, g->in[i].last_ms, IDLE_MS))
			let_go(g, &g->in[i], "It stopped coming");
}
