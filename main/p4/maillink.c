// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A mail check-in (maillink.h): what follows what, as in Tropo Pi's pi/mail_link.py
#include "maillink.h"
#include "json.h"
#include "pack.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FORMAT_AT	"github.com/cheeseoverdose/tropo-pi pi/README.md#mail"
#define TURN_MS		20000u		// a turn's pieces on the air at the most: the other side says what of them came before more go
#define WAIT_MS		12000u		// the other side's first frame comes within this of our turn's end, or ours goes again
#define QUIET_MS	5000u		// their last frame was due so long ago, and no O came: their turn is over all the same
#define HANDED_MS	6000u		// our last frame has been with the radio for so long: it has gone out by now
#define KEEP_MS		5000u		// what has come is to be written before we say that it is here. No longer than this
#define RETRIES		3		// a turn said again
#define AUTO_TRIES	2		// auto: the hello said so often one way before the other
#define RESERVE_MS	5000u		// kept back from pieces, for the reports, the overs and the goodbye
#define BYE_MS		1000u
#define HELLO_MS	10000u		// ... and from the emails that a hello offers
#define SPARE_MS	4000u		// through the relay each end has half the time less this: the relay sends both's
#define HOME_TURN_MS	(TURN_MS + 12000u)	// the home's turn at the most, its list with it
#define RELAY_IDLE_MS	90000u		// a relay has heard nothing of it for so long: it is over
#define MAX_TURNS	60
#define PART		240		// bytes of a hello or a list in a frame
#define MISSING_MOST	50		// missing pieces that a report has of one email
#define REPORT_MOST	240
#define LIST_MOST	(64 * 1024)	// the home's list, unpacked
enum { F_NOTHING_MORE = 1, F_NO_PIECES = 2, F_LAST = 4 };
enum { FROM_FIELD = 1, FROM_HOME };

static uint8_t *b16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return p + 2; }
static uint32_t g16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t crc32(const uint8_t *b, uint32_t n)
{
	uint32_t c = 0xFFFFFFFFu;
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
	}
	return ~c;
}
static bool bit(const uint8_t *b, int i) { return b[i / 8] >> (i % 8) & 1; }
static void mark(uint8_t *b, int i) { b[i / 8] |= (uint8_t)(1 << (i % 8)); }
static void unmark(uint8_t *b, int i) { b[i / 8] &= (uint8_t)~(1 << (i % 8)); }

static uint32_t now(const ml_t *m) { return m->io.ms(m->io.ctx); }
static bool past(const ml_t *m, uint32_t since, uint32_t ms) { return now(m) - since >= ms; }
static bool reached(const ml_t *m, uint32_t at) { return (int32_t)(now(m) - at) >= 0; }
static bool same(const ax25_addr_t *a, const ax25_addr_t *b) { return !strcmp(a->call, b->call) && a->ssid == b->ssid; }
static void moved(ml_t *m)
{
	if (m->io.moved)
		m->io.moved(m->io.ctx);
}

// ---- A frame ------------------------------------------------------------------------------------------------------
typedef struct { char kind; uint16_t id; uint8_t turn, left; const uint8_t *b; int n; } got_t;
bool ml_is(const uint8_t *info, int n) { return n >= 4 && !memcmp(info, "MAIL", 4); }
static bool parse(const uint8_t *b, int n, got_t *g)
{
	if (n < MF_HEAD || !ml_is(b, n) || b[4] != 1)
		return false;
	*g = (got_t){ .kind = (char)b[5], .id = (uint16_t)g16(b + 6), .turn = b[8], .left = b[9], .b = b + MF_HEAD, .n = n - MF_HEAD };
	return true;
}

int ml_words(const pk_frame_t *f, char *out, size_t n)
{
	char from[PK_CALL], to[PK_CALL], via[80];
	got_t g;
	ax25_addr_format(&f->src, false, from);
	ax25_addr_format(&f->dst, false, to);
	pk_via(f, via, sizeof(via));
	int k = snprintf(out, n, "%s>%s%s%s: <UI> mail ", from, to, via[0] ? "," : "", via);
	if (k < 0 || (size_t)k >= n)
		return k;
	if (!parse(f->info, f->len, &g))
		return k + snprintf(out + k, n - (size_t)k, "(not version 1)");
	const char *what = g.kind == 'H' ? "hello" : g.kind == 'L' ? "list" : g.kind == 'P' ? "piece" : g.kind == 'O' ? "over" : g.kind == 'B' ? "bye" : "?";
	k += snprintf(out + k, n - (size_t)k, "%s", what);
	if (g.kind == 'P' && g.n >= 4 && (size_t)k < n)
		k += snprintf(out + k, n - (size_t)k, " email %lu #%lu", (unsigned long)g16(g.b), (unsigned long)g16(g.b + 2));
	else if ((g.kind == 'H' || g.kind == 'L') && g.n >= 2 && (size_t)k < n)
		k += snprintf(out + k, n - (size_t)k, " %d/%d", g.b[0] + 1, g.b[1]);
	if ((size_t)k < n)
		k += snprintf(out + k, n - (size_t)k, " (check-in %u, turn %u)", g.id, g.turn);
	return k;
}

// ---- How it stands ------------------------------------------------------------------------------------------------
void ml_state(const ml_t *m, ml_state_t *s)
{
	if (!m->on) {
		*s = m->last;
		return;
	}
	memset(s, 0, sizeof(*s));
	s->role = m->role;
	s->state = m->role == MLR_RELAY ? MLS_PASSING : m->listed ? MLS_GOING : MLS_CALLING;
	s->again = m->retries > 0;
	s->tx_ms = m->tx;
	s->rx_ms = m->rx;
	s->budget_ms = m->budget;
	s->passed = m->passed;
	ax25_addr_format(m->role == MLR_RELAY ? &m->s.field : &m->s.home, false, s->peer);
	if (m->through)
		ax25_addr_format(&m->s.relay, false, s->via);
	if (m->role == MLR_RELAY)
		ax25_addr_format(&m->s.home, false, s->home);
	for (int i = 0; i < m->nout; i++) {
		const ml_out_t *o = &m->out[i];
		if (!o->on)
			continue;
		s->to_send++;
		s->sent += o->acked;
		s->of_pieces = (uint16_t)(s->of_pieces + o->pieces);
		s->pieces = (uint16_t)(s->pieces + (o->acked ? o->pieces : o->next));
	}
	for (int i = 0; i < m->nin; i++) {
		const ml_in_t *in = &m->in[i];
		s->to_come++;
		s->came += in->done;
		s->of_pieces = (uint16_t)(s->of_pieces + in->pieces);
		s->pieces = (uint16_t)(s->pieces + (in->done ? in->pieces : in->got));
	}
}

bool ml_wants(const ml_t *m)
{
	return m->on || (m->draining && !reached(m, m->drained)) || (m->set && m->s.role == MLR_RELAY && m->s.way == ML_FM);
}
uint32_t ml_air_left(const ml_t *m) { return m->on && m->budget > m->tx ? m->budget - m->tx : 0; }
void ml_more_air(ml_t *m, uint32_t ms)
{
	if (m->on)
		m->tx += ms;
}

static void let_go(ml_t *m)		// the emails' bytes
{
	for (int i = 0; i < m->nout; i++)
		free((void *)m->out[i].b);
	for (int i = 0; i < m->nin; i++)
		free(m->in[i].b);
	m->nout = m->nin = 0;
}

static void finish(ml_t *m, int state, const char *why)
{
	ml_state_t s;
	char t[ML_WHY];			// (why may be what is let go of here)
	if (!m->on)
		return;
	snprintf(t, sizeof(t), "%s", why);
	ml_state(m, &s);
	s.state = (uint8_t)state;
	memcpy(s.why, t, sizeof(s.why));
	if (m->mine)
		m->io.drop(m->io.ctx);
	m->mine = 0;
	if (m->handed && !m->aired) {
		m->draining = true;
		m->drained = now(m) + 2 * HANDED_MS;
	}
	if (m->role == MLR_FIELD && m->listed && m->s.through == MLT_AUTO)	// the way for the next one: directly again once each has heard the other
		m->ask.by_relay = m->through && !(m->home_direct && m->direct);
	m->on = false;
	m->last = s;
	let_go(m);
	m->nheld = 0;
	m->io.over(m->io.ctx, &m->last);
	moved(m);
}
void ml_failed(ml_t *m, const char *why) { finish(m, MLS_FAILED, why); }
void ml_stop(ml_t *m) { finish(m, MLS_STOPPED, "Stopped"); }

void ml_init(ml_t *m, const ml_io_t *io)
{
	memset(m, 0, sizeof(*m));
	m->io = *io;
	m->on_channel = true;
}
void ml_set(ml_t *m, const ml_setup_t *s)
{
	const bool as_it_was = s ? m->set && s->role == m->s.role && s->way == m->s.way && s->through == m->s.through && same(&s->me, &m->s.me) &&
				   same(&s->field, &m->s.field) && same(&s->home, &m->s.home) && same(&s->relay, &m->s.relay) : !m->set;
	if (as_it_was)
		return;
	finish(m, MLS_STOPPED, "Its settings were changed");
	m->set = s != NULL;
	if (s)
		m->s = *s;
	m->on_channel = true;		// (until the radio says otherwise)
	moved(m);
}

void ml_channel(ml_t *m, bool there)
{
	m->on_channel = there;
	if (!there && m->on)
		finish(m, MLS_FAILED, m->s.way == ML_FM ? "The radio left the mail channel" : m->s.way == ML_70CM ? "The radio left the link's channel" :
			"The radio's channel no longer takes data");
}
void ml_quiet(ml_t *m)
{
	m->draining = false;
	if (m->on && !m->mine && m->handed && !m->aired) {
		m->aired = true;
		m->aired_ms = now(m);
	}
}

// ---- Frames out ---------------------------------------------------------------------------------------------------
static bool put(ml_t *m, char kind, const uint8_t *b, int n, bool piece)	// one more for this turn, if there is time on the air for it
{
	const uint32_t cost = m->s.air(MF_AX25 + (m->through ? AX25_ADDR_BYTES : 0) + MF_HEAD + n);
	const uint32_t back = piece ? RESERVE_MS : kind != 'B' ? BYE_MS : 0;
	if (m->nplan == ML_PLAN || n > (int)sizeof(m->plan[0].b) || m->tx + cost + back > m->budget || (piece && m->turn_tx + cost > TURN_MS))
		return false;
	m->tx += cost;
	m->turn_tx += cost;
	m->plan[m->nplan].kind = kind;
	m->plan[m->nplan].n = n;
	if (n)
		memcpy(m->plan[m->nplan].b, b, (size_t)n);
	m->nplan++;
	return true;
}

static void flush(ml_t *m)		// this turn's go to the radio together, each saying how many follow it
{
	uint8_t *const info = m->info, *const raw = m->raw;
	for (int i = 0; i < m->nplan; i++) {
		const ml_part_t *p = &m->plan[i];
		pk_frame_t f = { .dst = m->s.home, .src = m->s.me, .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = info, .len = (uint16_t)(MF_HEAD + p->n) };
		memcpy(info, "MAIL\1", 5);
		info[5] = (uint8_t)p->kind;
		b16(info + 6, m->id);
		info[8] = m->turn;
		info[9] = (uint8_t)(m->nplan - 1 - i);
		memcpy(info + MF_HEAD, p->b, (size_t)p->n);
		if (m->through) {
			f.digi[0] = m->s.relay;
			f.digi[0].h = false;
			f.ndigi = 1;
		}
		const int n = pk_encode(&f, raw, ML_FRAME);
		if (n && m->io.send(m->io.ctx, raw, n))
			m->mine++;
	}
	m->nplan = 0;
	m->aired = m->expects = m->relays = m->homes = false;
	m->handed = !m->mine;		// (none was taken: as if they had gone, and hadn't been heard)
	m->handed_ms = now(m);
}

static bool some_left(const ml_out_t *o)	// of it there are pieces to send
{
	bool again = false;
	for (int i = 0; i < ML_BITS; i++)
		again |= o->again[i] != 0;
	return o->on && !o->acked && (again || o->next < o->pieces);
}
static bool piece(ml_t *m, const ml_out_t *o, int i)
{
	uint8_t b[4 + MF_PIECE];
	const uint32_t at = (uint32_t)i * MF_PIECE, n = o->n - at < MF_PIECE ? o->n - at : MF_PIECE;
	b16(b16(b, o->num), (uint32_t)i);
	memcpy(b + 4, o->b + at, n);
	return put(m, 'P', b, 4 + (int)n, true);
}
static void pieces(ml_t *m)		// those asked for again first, then new ones, while there is time for them
{
	for (int k = 0; k < m->nout; k++) {
		ml_out_t *o = &m->out[k];
		if (!o->on || o->acked)
			continue;
		for (int i = 0; i < o->pieces; i++)
			if (bit(o->again, i)) {
				if (!piece(m, o, i))
					return;
				unmark(o->again, i);
			}
		for (; o->next < o->pieces; o->next++)
			if (!piece(m, o, o->next))
				return;
	}
}

static int report(const ml_t *m, uint8_t *b)	// what has come of theirs
{
	int n = 1;
	b[0] = 0;
	for (int k = 0; k < m->nin; k++) {
		const ml_in_t *in = &m->in[k];
		const int state = in->done ? 0 : in->got || in->lost ? 1 : 2;
		int missing = 0;
		if (state == 1 && !in->lost)	// (one that couldn't be kept stays at home, and nothing of it is asked for)
			for (int i = 0; i < in->pieces && missing < MISSING_MOST; i++)
				missing += !bit(in->have, i);
		if (n + 4 + 2 * missing > REPORT_MOST)
			break;
		b16(b + n, in->num);
		b[n + 2] = (uint8_t)state;
		b[n + 3] = (uint8_t)missing;
		n += 4;
		for (int i = 0, left = missing; left; i++)
			if (!bit(in->have, i)) {
				b16(b + n, (uint32_t)i);
				n += 2;
				left--;
			}
		b[0]++;
	}
	return n;
}
static uint8_t flags(const ml_t *m)	// our O's, with our pieces of this turn before it
{
	uint8_t f = F_NOTHING_MORE;
	for (int i = 0; i < m->nout; i++)
		if (some_left(&m->out[i]))
			f = 0;
	if (m->tx + m->s.air(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) + RESERVE_MS > m->budget)
		f |= F_NO_PIECES;
	// another turn takes an over with its report: is there time for one after this one's
	int n = 1;
	for (int i = 0; i < m->nin && n + 12 <= REPORT_MOST; i++)
		n += 12;
	if (m->tx + 2 * m->s.air(MF_AX25 + MF_HEAD + 1 + n) + BYE_MS > m->budget)
		f |= F_LAST;
	return f;
}
static bool say_over(ml_t *m)		// ... and it is what is said again if nobody answers
{
	ml_part_t *p = &m->said[0];
	p->kind = 'O';
	p->b[0] = flags(m);
	p->n = 1 + report(m, p->b + 1);
	m->nsaid = 1;
	return put(m, 'O', p->b, p->n, false);
}
static bool say_again(ml_t *m)
{
	for (int i = 0; i < m->nsaid; i++)
		if (!put(m, m->said[i].kind, m->said[i].b, m->said[i].n, false))
			return false;
	return true;
}

static bool in_parts(ml_t *m, char kind, const char *text, const jw_t *w)	// a line of text and packed JSON, as what is said (and again)
{
	uint32_t nz = 0;
	uint8_t *z = w->full ? NULL : mf_pack_file((const uint8_t *)w->b, w->n, &nz);
	const uint32_t nt = (uint32_t)strlen(text) + 1, all = nt + nz;
	const int of = (int)((all + PART - 1) / PART);
	const bool ok = z && of <= ML_PLAN - 4;
	m->nsaid = 0;
	for (int i = 0; ok && i < of; i++) {
		ml_part_t *p = &m->said[m->nsaid++];
		p->kind = kind;
		p->b[0] = (uint8_t)i;
		p->b[1] = (uint8_t)of;
		p->n = 2;
		for (uint32_t at = (uint32_t)i * PART; at < all && p->n < 2 + PART; at++)
			p->b[p->n++] = at < nt ? (uint8_t)text[at] : z[at - nt];
	}
	free(z);
	return ok;
}

// ---- The field's side ---------------------------------------------------------------------------------------------
static void again(ml_t *m, const char *why);
static uint32_t email_air(const ml_t *m, uint32_t n)
{
	const uint32_t k = (uint32_t)mf_pieces(n);
	return (k - 1) * m->s.air(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) + m->s.air(MF_AX25 + MF_HEAD + MF_NUMBER + (int)(n - (k - 1) * MF_PIECE));
}

static void call(ml_t *m, uint32_t spent)	// the hello, this way: a new check-in, as far as the home can tell
{
	char me[PK_CALL], home[PK_CALL], via[PK_CALL] = "", text[160];
	static const char wont[] = "The check-in doesn't fit its time on the air";
	m->on = true;
	m->role = MLR_FIELD;
	m->id = (uint16_t)(1 + m->io.rnd(m->io.ctx) % 0xFFFF);
	m->turn = m->retries = m->their = 0;
	m->turns = 0;
	m->budget = m->through ? (ML_CHECKIN_MS - SPARE_MS) / 2 : ML_CHECKIN_MS;
	m->tx = spent;
	m->turn_tx = 0;
	m->last_heard = m->seen = now(m);
	m->listed = m->home_direct = m->direct = m->heard = m->due = m->closing = false;
	m->expects = m->relays = m->homes = m->handed = m->aired = false;
	m->mine = m->nplan = m->nsaid = 0;
	m->part_have = 0;
	m->part_of = 0;
	const uint32_t kept = m->tx + RESERVE_MS + HELLO_MS;
	uint32_t room = m->budget > kept ? m->budget - kept : 0;
	char *b = malloc(2048);
	jw_t w = { .b = b, .max = b ? 2048 : 0, .full = !b };
	int n = 0;
	jw_put(&w, "{\"out\":[");
	for (int i = 0; i < m->nout; i++) {
		ml_out_t *o = &m->out[i];
		const uint32_t cost = o->b && o->n ? email_air(m, o->n) : 0;
		o->on = cost && cost <= room && n < ML_EMAILS && o->n <= MF_EMAIL && !o->acked;	// (acked: at home since a hello the other way)
		o->num = (uint16_t)o->row;
		o->next = 0;
		memset(o->again, 0, sizeof(o->again));
		if (!o->on)
			continue;
		room -= cost;
		o->pieces = mf_pieces(o->n);
		o->crc = crc32(o->b, o->n);
		jw_put(&w, "%s[%u,%lu,%lu]", n++ ? "," : "", o->num, (unsigned long)o->n, (unsigned long)o->crc);
	}
	jw_put(&w, "],\"want\":[");
	for (int i = 0; i < m->ask.nwant; i++)
		jw_put(&w, "%s%u", i ? "," : "", m->ask.want[i]);
	jw_put(&w, "],\"rest\":[");
	for (int i = 0; i < m->ask.nrest; i++)
		jw_put(&w, "%s%u", i ? "," : "", m->ask.rest[i]);
	jw_put(&w, "],\"got\":[");
	for (int i = 0; i < m->ask.ngot; i++)
		jw_put(&w, "%s[%u,%lu]", i ? "," : "", m->ask.got[i].num, (unsigned long)m->ask.got[i].crc);
	jw_put(&w, "],\"budget\":%lu.%lu}", (unsigned long)(m->budget / 1000u), (unsigned long)(m->budget % 1000u / 100u));
	ax25_addr_format(&m->s.me, false, me);
	ax25_addr_format(&m->s.home, false, home);
	if (m->through)
		ax25_addr_format(&m->s.relay, false, via);
	snprintf(text, sizeof(text), "Tropo P4 mail check-in, %s to %s%s%s. Format: %s", me, home, via[0] ? " through " : "", via, FORMAT_AT);
	const bool ok = in_parts(m, 'H', text, &w);
	free(b);
	if (ok) {
		ml_part_t *p = &m->said[m->nsaid++];
		p->kind = 'O';
		p->n = 2;
		p->b[0] = n ? 0 : F_NOTHING_MORE;
		p->b[1] = 0;
	}
	if (!ok || !say_again(m)) {
		finish(m, MLS_FAILED, wont);
		return;
	}
	flush(m);
	moved(m);
}

const char *ml_start(ml_t *m, const ml_out_t *out, int n)
{
	const char *why = m->on ? "A check-in is under way" : !m->set ? "Mail isn't set up yet" : m->s.role != MLR_FIELD ? "Only the field station checks in" :
			  !m->on_channel ? "The radio isn't on its channel" : NULL;
	if (why) {
		for (int i = 0; i < n; i++)
			free((void *)out[i].b);
		return why;
	}
	m->nin = 0;
	m->nout = 0;
	for (int i = 0; i < n; i++) {
		if (m->nout < ML_OUT) {
			m->out[m->nout] = out[i];
			m->out[m->nout++].acked = false;
		} else {
			free((void *)out[i].b);
		}
	}
	const bool relay = m->s.way == ML_FM && m->s.through != MLT_OFF;	// (a relay passes packets on: over the others it goes directly)
	m->through = relay && (m->s.through == MLT_ALWAYS || m->ask.by_relay);
	m->other = relay && m->s.through == MLT_AUTO;
	m->other_through = !m->through;
	m->passed = 0;
	m->rx = 0;
	m->began = now(m);
	m->draining = false;
	call(m, 0);
	return m->on ? NULL : m->last.why;
}

static void field_end(ml_t *m, int state, const char *why)
{
	if (state == MLS_DONE) {
		char *b = malloc(256);
		jw_t w = { .b = b, .max = b ? 256 : 0, .full = !b };
		uint32_t nz = 0;
		int n = 0;
		jw_put(&w, "{\"got\":[");
		for (int i = 0; i < m->nin; i++)
			if (m->in[i].done)
				jw_put(&w, "%s%u", n++ ? "," : "", m->in[i].num);
		jw_put(&w, "]}");
		uint8_t *z = w.full ? NULL : mf_pack_file((const uint8_t *)b, w.n, &nz);
		m->turn++;
		if (z && put(m, 'B', z, (int)nz, false))
			flush(m);
		m->nplan = 0;
		free(z);
		free(b);
	}
	if (m->listed) {		// what the next hello says
		ml_ask_t *a = &m->ask;
		a->ngot = 0;
		for (int i = 0; i < m->nin; i++)
			if (m->in[i].done) {
				a->got[a->ngot].num = m->in[i].num;
				a->got[a->ngot++].crc = m->in[i].crc;
				int k = 0;
				for (int j = 0; j < a->nwant; j++)
					if (a->want[j] != m->in[i].num)
						a->want[k++] = a->want[j];
				a->nwant = (uint8_t)k;
			}
		a->nrest = 0;
	}
	if (m->mine) {			// over once the radio has the goodbye
		m->closing = true;
		m->end = (uint8_t)state;
		snprintf(m->why, sizeof(m->why), "%s", why);
		return;
	}
	finish(m, state, why);
}

static void field_turn(ml_t *m)		// theirs is over: ours
{
	bool in = true, out = true, left = false;
	m->turns++;
	if (!m->listed) {
		again(m, "The home station's list didn't come through");
		return;
	}
	if (m->turns > MAX_TURNS) {
		field_end(m, MLS_FAILED, "Too many turns: the channel may be busy");
		return;
	}
	for (int i = 0; i < m->nin; i++)
		in &= m->in[i].done || m->in[i].lost;
	for (int i = 0; i < m->nout; i++) {
		out &= !m->out[i].on || m->out[i].acked;
		left |= some_left(&m->out[i]);
	}
	const bool last = (m->their & F_LAST) != 0;
	if ((last || (m->their & F_NO_PIECES) || in) && (last || out || ((flags(m) & F_NO_PIECES) && !left))) {
		field_end(m, MLS_DONE, "");
		return;
	}
	m->turn++;
	m->turn_tx = 0;
	m->retries = 0;
	m->heard = false;
	pieces(m);
	if (!say_over(m)) {
		m->nplan = 0;
		field_end(m, MLS_DONE, "");
		return;
	}
	flush(m);
	moved(m);
}

static void again(ml_t *m, const char *why)	// nobody has answered our turn
{
	if (!m->listed && m->other && m->retries + 1 >= AUTO_TRIES) {	// ... this way: the other one
		if (m->mine)
			m->io.drop(m->io.ctx);
		m->other = false;
		m->through = m->other_through;
		call(m, m->tx);
		return;
	}
	if (m->retries >= RETRIES) {
		field_end(m, MLS_FAILED, why);
		return;
	}
	m->retries++;
	m->turn_tx = 0;
	m->heard = false;
	if (!say_again(m)) {
		m->nplan = 0;
		field_end(m, MLS_FAILED, "Out of time on the air for this check-in");
		return;
	}
	flush(m);
	moved(m);
}

static void acknowledged(ml_t *m, ml_out_t *o)
{
	o->acked = true;
	memset(o->again, 0, sizeof(o->again));
	m->io.at_home(m->io.ctx, o->row, o->num);
}

static void take_list(ml_t *m, js_t j)	// the home's list, all of it
{
	js_t l, v, x;
	int64_t n, size, crc;
	m->listed = true;
	m->direct = js_true(js_get(j, "direct"));
	for (l = js_list(js_get(j, "send")); js_next(&l, &v) && m->nin < ML_EMAILS;) {
		js_t e = js_list(v), num, bytes, sum, who = { NULL, 0 }, about = { NULL, 0 };
		if (!js_next(&e, &num) || !js_next(&e, &bytes) || !js_next(&e, &sum) || !js_whole(num, 0, 0xFFFF, &n) || !js_whole(bytes, 1, MF_EMAIL, &size) ||
		    !js_whole(sum, 0, 0xFFFFFFFF, &crc))
			continue;
		bool had = false;
		for (int i = 0; i < m->nin; i++)
			had |= m->in[i].num == n;
		if (had)
			continue;
		ml_in_t *in = &m->in[m->nin++];
		memset(in, 0, sizeof(*in));
		in->num = (uint16_t)n;
		in->n = (uint32_t)size;
		in->crc = (uint32_t)crc;
		in->pieces = mf_pieces(in->n);
		if (js_next(&e, &who))
			js_text(who, in->who, sizeof(in->who));
		if (js_next(&e, &about))
			js_text(about, in->subject, sizeof(in->subject));
		in->done = m->io.have(m->io.ctx, in->num, in->crc);	// it came last time, and our goodbye wasn't heard
		in->b = in->done ? NULL : calloc(1, in->n);
		in->lost = !in->done && !in->b;
	}
	for (l = js_list(js_get(j, "have")); js_next(&l, &v);)
		for (int i = 0; js_whole(v, 0, 0xFFFF, &n) && i < m->nout; i++)
			if (m->out[i].on && !m->out[i].acked && m->out[i].num == n)
				acknowledged(m, &m->out[i]);
	ml_wait_t *w = calloc(ML_WAITING, sizeof(*w));
	int nw = 0;
	for (l = js_list(js_get(j, "wait")); w && js_next(&l, &v) && nw < ML_WAITING;) {
		js_t e = js_list(v), f[6];
		int k = 0;
		int64_t what, t;
		while (k < 6 && js_next(&e, &f[k]))
			k++;
		if (k < 6 || !js_whole(f[0], 0, 0xFFFF, &n) || !js_whole(f[5], 0, 0xFFFF, &what))
			continue;
		w[nw].num = (uint16_t)n;
		js_text(f[1], w[nw].from, sizeof(w[nw].from));
		js_text(f[2], w[nw].subject, sizeof(w[nw].subject));
		w[nw].bytes = js_whole(f[3], 0, 0xFFFFFFFF, &size) ? (uint32_t)size : 0;
		w[nw].air_s = js_whole(f[4], 0, 0xFFFF, &t) ? (uint16_t)t : 0;
		w[nw].photo = what & 1;
		w[nw].file = what >> 1 & 1;
		nw++;
	}
	if (!js_whole(js_get(j, "held"), 0, 1000000, &n))
		n = 0;
	if (w)
		m->io.waits(m->io.ctx, w, nw, (int)n);
	free(w);
	for (l = js_list(js_get(j, "results")); js_next(&l, &v);) {
		js_t e = js_list(v), how, why;
		char h[12], t[ML_WHY];
		if (js_next(&e, &x) && js_next(&e, &how) && js_next(&e, &why) && js_whole(x, 0, 0xFFFF, &n) && js_text(how, h, sizeof(h)) &&
		    (!strcmp(h, "mailed") || !strcmp(h, "failed"))) {
			js_text(why, t, sizeof(t));
			m->io.result(m->io.ctx, (uint16_t)n, h[0] == 'm', t);
		}
	}
}

static void list_part(ml_t *m, const got_t *g)
{
	const int most = (int)(sizeof(m->parts) / sizeof(m->parts[0]));
	if (g->n < 3 || !g->b[1] || g->b[0] >= g->b[1] || g->b[1] > most || g->n - 2 > PART)
		return;
	const int at = g->b[0], of = g->b[1];
	if (of != m->part_of) {
		m->part_of = of;
		m->part_have = 0;
	}
	m->part_have |= 1ull << at;
	m->part_n[at] = (uint8_t)(g->n - 2);
	memcpy(m->parts[at], g->b + 2, (size_t)g->n - 2);
	if (m->part_have != (1ull << of) - 1)
		return;
	uint8_t *b = malloc((size_t)of * PART), *t = NULL;
	size_t n = 0, nt = 0;
	for (int i = 0; b && i < of; i++) {
		memcpy(b + n, m->parts[i], m->part_n[i]);
		n += m->part_n[i];
	}
	const uint8_t *z = b ? memchr(b, 0, n) : NULL;
	if (z)
		t = pack_open(z + 1, n - (size_t)(z + 1 - b), NULL, 0, LIST_MOST, &nt);
	const js_t j = t ? js_open((const char *)t, nt) : (js_t){ NULL, 0 };
	if (j.n && *j.p == '{') {
		take_list(m, j);
	} else {			// parts of two, or damaged: from the beginning
		m->part_have = 0;
		m->part_of = 0;
	}
	free(t);
	free(b);
	moved(m);
}

static void take_piece(ml_t *m, const got_t *g)
{
	if (g->n <= 4)
		return;
	const uint32_t num = g16(g->b), at = g16(g->b + 2) * MF_PIECE, n = (uint32_t)g->n - 4;
	ml_in_t *in = NULL;
	for (int i = 0; i < m->nin; i++)
		if (m->in[i].num == num)
			in = &m->in[i];
	if (!in || in->done || in->keeping || in->lost || at >= in->n || n != (in->n - at < MF_PIECE ? in->n - at : MF_PIECE))
		return;
	const int i = (int)(at / MF_PIECE);
	memcpy(in->b + at, g->b + 4, n);
	if (!bit(in->have, i)) {
		mark(in->have, i);
		in->got++;
	}
	if (in->got == in->pieces) {
		if (crc32(in->b, in->n) == in->crc) {
			in->keeping = true;
			m->io.came(m->io.ctx, in);
		} else {		// damaged somewhere: all of it again
			memset(in->have, 0, sizeof(in->have));
			in->got = 0;
		}
	}
	moved(m);
}
void ml_kept(ml_t *m, uint16_t num, uint32_t crc, bool ok)
{
	for (int i = 0; m->on && i < m->nin; i++)
		if (m->in[i].num == num && m->in[i].crc == crc && m->in[i].keeping) {
			m->in[i].keeping = false;
			m->in[i].done = ok;
			m->in[i].lost = !ok;
			moved(m);
		}
}

static void take_report(ml_t *m, const got_t *g)	// their O: its flags, and what they have of ours
{
	const uint8_t *b = g->b;
	m->their = g->n ? b[0] : 0;
	int at = 2;
	for (int k = g->n > 1 ? b[1] : 0; k && at + 4 <= g->n; k--) {
		const uint32_t num = g16(b + at);
		const int state = b[at + 2], n = b[at + 3];
		at += 4;
		ml_out_t *o = NULL;
		for (int i = 0; i < m->nout; i++)
			if (m->out[i].on && m->out[i].num == num && !m->out[i].acked)
				o = &m->out[i];
		if (o && state == 0)
			acknowledged(m, o);
		for (int i = 0; o && state == 1 && i < n && at + 2 * i + 2 <= g->n; i++) {
			const int p = (int)g16(b + at + 2 * i);
			if (p < o->next)
				mark(o->again, p);
		}
		for (int i = 0; o && state == 2 && i < o->next; i++)
			mark(o->again, i);
		at += 2 * n;
	}
	moved(m);
}

// ---- A relay: it passes a check-in on -----------------------------------------------------------------------------
static void pass_on(ml_t *m)		// the turn that was heard is over: on to the other side
{
	for (int i = 0; i < m->nheld; i++) {
		const uint32_t cost = m->s.air(m->held[i].n);
		if (m->tx + cost > m->budget) {
			finish(m, MLS_FAILED, "The relay's time on the air for this check-in ran out");
			return;
		}
		m->tx += cost;
		m->passed++;
		if (m->io.send(m->io.ctx, m->held[i].b, m->held[i].n))
			m->mine++;
	}
	m->nheld = 0;
	m->side = 0;
	m->handed = m->aired = false;
	moved(m);
}

static void relay(ml_t *m, const pk_frame_t *f, const got_t *g)
{
	const ml_setup_t *s = &m->s;
	if (!m->on_channel || f->ndigi != 1 || f->digi[0].h || !same(&f->digi[0], &s->me))
		return;
	const int side = same(&f->src, &s->field) && same(&f->dst, &s->home) ? FROM_FIELD : same(&f->src, &s->home) && same(&f->dst, &s->field) ? FROM_HOME : 0;
	if (!side)
		return;
	if (!m->on || g->id != m->id) {
		if (side != FROM_FIELD || g->kind != 'H')	// only one that the field begins
			return;
		finish(m, MLS_STOPPED, "A new check-in started");
		m->on = true;
		m->role = MLR_RELAY;
		m->id = g->id;
		m->turn = m->retries = m->their = m->side = 0;
		m->budget = ML_CHECKIN_MS;
		m->tx = m->turn_tx = m->rx = 0;
		m->began = now(m);
		m->listed = m->ending = m->through = m->closing = m->due = false;
		m->handed = m->aired = false;
		m->passed = 0;
		m->mine = m->nheld = m->nin = m->nout = m->nplan = 0;
		m->draining = false;
	}
	m->last_heard = m->seen = now(m);
	if (m->side != side) {
		m->nheld = 0;		// the other's turn, that wasn't over: this one heard it directly, and goes on
		m->side = (uint8_t)side;
	}
	pk_frame_t to = *f;
	to.digi[0].h = true;
	if (m->nheld < ML_PLAN) {
		uint8_t *b = m->held[m->nheld].b;
		const int n = pk_encode(&to, b, ML_FRAME);
		bool had = n < 1;
		for (int i = 0; i < m->nheld; i++)
			had |= m->held[i].n == n && !memcmp(m->held[i].b, b, (size_t)n);
		if (!had)
			m->held[m->nheld++].n = (uint16_t)n;
	}
	m->expect = now(m) + g->left * s->frame_ms + QUIET_MS;
	if (g->kind == 'B')
		m->ending = true;
	if (!g->left)
		pass_on(m);
	else
		moved(m);
}

// ---- What the radio hears, and has taken ----------------------------------------------------------------------------
void ml_receive(ml_t *m, const pk_frame_t *f)
{
	got_t g;
	if (!m->set || !parse(f->info, f->len, &g))
		return;
	if (m->s.role == MLR_RELAY) {
		if (m->s.way == ML_FM)
			relay(m, f, &g);
		return;
	}
	if (!m->on || g.id != m->id)
		return;
	bool passed = true;
	for (int i = 0; i < f->ndigi; i++)
		passed &= f->digi[i].h;
	if (same(&f->src, &m->s.me) && same(&f->dst, &m->s.home)) {
		if (f->ndigi && passed) {	// one of ours that the relay is passing on: it works, and is done with our turn then
			m->seen = now(m);
			m->relay_end = m->seen + g.left * m->s.frame_ms + QUIET_MS;
			m->relays = true;
		}
		return;
	}
	if (!same(&f->dst, &m->s.me) || !same(&f->src, &m->s.home) || m->closing || f->ndigi != (m->through ? 1 : 0) ||
	    (m->through && !same(&f->digi[0], &m->s.relay)))
		return;
	m->seen = now(m);
	if (!passed) {			// the home's turn on its way to the relay, heard directly: only that, the relay's is what counts
		m->home_direct = true;
		m->home_end = m->seen + g.left * m->s.frame_ms + QUIET_MS;
		m->homes = true;
		return;
	}
	m->rx += m->s.air(MF_AX25 + MF_HEAD + g.n + 2 * AX25_ADDR_BYTES * f->ndigi);
	m->last_heard = m->seen;
	m->heard = m->expects = true;
	m->expect = m->seen + g.left * m->s.frame_ms + QUIET_MS;
	if (g.kind == 'L' && !m->listed) {
		list_part(m, &g);
	} else if (g.kind == 'P') {
		take_piece(m, &g);
	} else if (g.kind == 'O' && g.turn == m->turn && !m->due) {
		take_report(m, &g);
		m->due = true;
		m->due_ms = now(m);
	}
}

void ml_gone(ml_t *m, const uint8_t *b, int n, const char *why)
{
	pk_frame_t f;
	got_t g;
	if (!m->on || !m->mine || !pk_decode(b, n, &f) || !parse(f.info, f.len, &g) || g.id != m->id)
		return;
	m->mine--;
	if (why) {
		char t[ML_WHY];
		snprintf(t, sizeof(t), "The radio didn't send it: %s", why);
		finish(m, MLS_FAILED, t);
	} else if (!m->mine) {
		m->handed = true;
		m->handed_ms = now(m);
	}
}

// ---- As time goes by ----------------------------------------------------------------------------------------------
void ml_tick(ml_t *m)
{
	if (m->draining && reached(m, m->drained))
		m->draining = false;
	if (!m->on)
		return;
	if (m->role == MLR_RELAY) {
		if (m->nheld && reached(m, m->expect))
			pass_on(m);		// its last frames didn't come through: what did goes on
		else if (!m->mine && !m->nheld && (m->ending || past(m, m->seen, RELAY_IDLE_MS)))
			finish(m, MLS_DONE, m->ending ? "" : "Nothing more heard of it");
		return;
	}
	if (m->closing) {
		if (!m->mine)
			finish(m, m->end, m->why);
		return;
	}
	if (m->due) {
		bool keeping = false;
		for (int i = 0; i < m->nin; i++)
			keeping |= m->in[i].keeping;
		if (!keeping || past(m, m->due_ms, KEEP_MS)) {
			m->due = false;
			field_turn(m);
		}
		return;
	}
	if (m->mine)
		return;
	if (!m->aired) {
		if (!m->handed || !past(m, m->handed_ms, HANDED_MS))
			return;
		m->aired = true;
		m->aired_ms = now(m);
	}
	if (m->heard) {
		if (reached(m, m->expect)) {	// their O was lost: their turn is over
			m->due = true;
			m->due_ms = now(m);
		}
	} else if (!m->through) {
		if (past(m, m->aired_ms, WAIT_MS))
			again(m, m->s.way == ML_FM ? "No answer from the home station: is it on, on the mail channel, and in range?" : m->s.way == ML_70CM ?
				 "No answer from the home station: is it on, on the link's channel with its mail set to the 70 cm link too, and in range?" :
				 "No answer from the home station: is it on, on the same DMR channel with its mail set to DMR data too, and in range?");
	// through the relay: it passes ours on, the home answers, it passes that on, each in its own time
	} else if (m->homes) {
		if (reached(m, m->home_end + WAIT_MS))
			again(m, "The relay didn't pass the home station's answer on");
	} else if (m->relays) {
		if (reached(m, m->relay_end + WAIT_MS + HOME_TURN_MS))
			again(m, "No answer from the home station through the relay: is it on, on the mail channel, and in the relay's range?");
	} else if (past(m, m->aired_ms, WAIT_MS)) {
		again(m, "No answer from the relay: is it on, on the mail channel, and in range?");
	}
}
