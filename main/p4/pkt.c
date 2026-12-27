// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "pkt.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOW		2		// frames with text out unacknowledged: the radio's queue holds two
#define T1_MS		10000u		// an answer is waited for this long, and for each digipeater
#define T1_DIGI_MS	4000u		// ... this much longer, and up to
#define T1_ODD_MS	2000u		// ... this, so that two ends don't keep sending at once
#define T2_MS		1500u		// an acknowledgement waits so long after the last frame with text: the rest of a burst
#define T3_MS		300000u		// a link with nothing going on is looked at this often
#define TRIES		10
#define BEACON_FIRST_MS	60000u		// the first a minute after it is set, or packet comes on; then each at its time

// ---- Frames -------------------------------------------------------------------------------------------------------
static uint8_t *put_addr(uint8_t *p, const ax25_addr_t *a, bool top, bool last)
{
	int n = (int)strnlen(a->call, AX25_CALL_LEN);
	for (int i = 0; i < AX25_CALL_LEN; i++)
		*p++ = (uint8_t)((i < n ? a->call[i] : ' ') << 1);
	*p++ = (uint8_t)(0x60 | (top ? 0x80 : 0) | (a->ssid & 15) << 1 | last);
	return p;
}

int pk_encode(const pk_frame_t *f, uint8_t *out, int max)
{
	const bool text = pk_is_i(f) || pk_is_ui(f);
	const int n = AX25_ADDR_BYTES * (2 + f->ndigi) + 1 + (text ? 1 + f->len : 0);
	if (n > max || f->ndigi > AX25_MAX_DIGIS || !f->dst.call[0] || !f->src.call[0])
		return 0;
	uint8_t *p = put_addr(out, &f->dst, f->command, false);
	p = put_addr(p, &f->src, !f->command, !f->ndigi);
	for (int i = 0; i < f->ndigi; i++)
		p = put_addr(p, &f->digi[i], f->digi[i].h, i == f->ndigi - 1);
	*p++ = f->control;
	if (text) {
		*p++ = f->pid;
		if (f->len)
			memcpy(p, f->info, f->len);
	}
	return n;
}

bool pk_decode(const uint8_t *b, int n, pk_frame_t *f)
{
	ax25_frame_t a;
	const int at = n > 0 ? (int)ax25_decode_addrs(b, (size_t)n, &a) : 0;
	if (!at || at >= n)
		return false;
	f->dst = a.dst;
	f->src = a.src;
	memcpy(f->digi, a.digi, sizeof(f->digi));
	f->ndigi = a.ndigi;
	f->command = a.dst.h && !a.src.h;
	f->control = b[at];
	f->pid = 0;
	int text = at + 1;
	if (pk_is_i(f) || pk_is_ui(f)) {
		if (text >= n)
			return false;		// (one of these has a PID)
		f->pid = b[text++];
	}
	f->info = b + text;
	f->len = (uint16_t)(n - text);
	return true;
}

const char *pk_kind(const pk_frame_t *f)
{
	if (pk_is_i(f))
		return "I";
	if (pk_is_s(f))
		switch (f->control & 15) {
		case PK_RR: return "RR";
		case PK_RNR: return "RNR";
		case PK_REJ: return "REJ";
		default: return "SREJ";
		}
	switch (f->control & ~PK_PF) {
	case PK_SABM: return "SABM";
	case PK_SABME: return "SABME";
	case PK_DISC: return "DISC";
	case PK_DM: return "DM";
	case PK_UA: return "UA";
	case PK_FRMR: return "FRMR";
	case PK_UI: return "UI";
	case PK_XID: return "XID";
	case PK_TEST: return "TEST";
	default: return "U?";
	}
}

static void via_text(const pk_frame_t *f, char *out, size_t n)
{
	int last = -1;
	size_t at = 0;
	for (int i = 0; i < f->ndigi; i++)
		if (f->digi[i].h)
			last = i;
	out[0] = 0;
	for (int i = 0; i < f->ndigi; i++) {
		char c[16];
		ax25_addr_format(&f->digi[i], false, c);
		at += (size_t)snprintf(out + at, n - at, "%s%s%s", i ? "," : "", c, i == last ? "*" : "");
		if (at >= n)
			return;
	}
}
void pk_via(const pk_frame_t *f, char *out, size_t n) { via_text(f, out, n); }

void pk_monitor(const pk_frame_t *f, char *out, size_t n)
{
	char src[16], dst[16], via[128], ctl[24];
	ax25_addr_format(&f->src, false, src);
	ax25_addr_format(&f->dst, false, dst);
	via_text(f, via, sizeof(via));
	const char way = f->command ? 'C' : 'R';
	if (pk_is_i(f))
		snprintf(ctl, sizeof(ctl), "I %c S%d R%d", way, f->control >> 1 & 7, f->control >> 5);
	else if (pk_is_s(f))
		snprintf(ctl, sizeof(ctl), "%s %c R%d", pk_kind(f), way, f->control >> 5);
	else
		snprintf(ctl, sizeof(ctl), "%s %c", pk_kind(f), way);
	size_t at = (size_t)snprintf(out, n, "%s>%s%s%s: <%s%s>", src, dst, via[0] ? "," : "", via, ctl,
				     f->control & PK_PF ? f->command ? " P" : " F" : "");
	if (at >= n)
		return;
	// its text on the same line, line ends as bars
	int end = f->len;
	while (end > 0 && f->info[end - 1] < 32 && f->info[end - 1] != '\t')
		end--;
	bool first = true, cr = false;
	for (int i = 0; i < end && at + 1 < n; i++) {
		const uint8_t c = f->info[i];
		char one[4] = { c == '\t' ? ' ' : (char)c, 0 };
		if (c < 32 && c != '\t') {
			if ((c != '\r' && c != '\n') || (c == '\n' && cr)) {
				cr &= c != '\n';
				continue;
			}
			snprintf(one, sizeof(one), " | ");
		}
		cr = c == '\r';
		at += (size_t)snprintf(out + at, n - at, "%s%s", first ? " " : "", one);
		first = false;
	}
}

bool pk_path(const char *text, ax25_addr_t *digi, uint8_t *n)
{
	int k = 0;
	for (const char *p = text; *p;) {
		if (*p == ' ' || *p == ',' || *p == '\t') {
			p++;
			continue;
		}
		size_t len = strcspn(p, " ,\t");
		if (!(len == 3 && (p[0] | 32) == 'v' && (p[1] | 32) == 'i' && (p[2] | 32) == 'a')) {
			if (k >= AX25_MAX_DIGIS || !ax25_addr_parse(p, len, &digi[k]))
				return false;
			digi[k++].h = false;
		}
		p += len;
	}
	*n = (uint8_t)k;
	return true;
}

static bool same_call(const ax25_addr_t *a, const ax25_addr_t *b) { return !strcmp(a->call, b->call); }
static bool call_of(const char *text, ax25_addr_t *a)
{
	while (*text == ' ')
		text++;
	size_t n = strlen(text);
	while (n && text[n - 1] == ' ')
		n--;
	a->h = false;
	return ax25_addr_parse(text, n, a);
}

// ---- The mailbox's messages ---------------------------------------------------------------------------------------
uint32_t pb_add(pb_t *b, uint32_t utc, const char *from, const char *to, const char *subject, const char *body, int n)
{
	int all = 0;
	for (int i = 0; i < b->n; i++)
		all += b->m[i].n;
	if (n > PB_BODY)
		n = PB_BODY;
	if (b->n >= PB_MAX || all + n > PB_ALL)
		return 0;
	char *own = malloc((size_t)n + 1);
	if (!own)
		return 0;
	memcpy(own, body, (size_t)n);
	own[n] = 0;
	pb_msg_t *m = &b->m[b->n++];
	memset(m, 0, sizeof(*m));
	m->id = ++b->last;
	m->utc = utc;
	snprintf(m->from, sizeof(m->from), "%s", from);
	snprintf(m->to, sizeof(m->to), "%s", to);
	snprintf(m->subject, sizeof(m->subject), "%s", subject);
	m->body = own;
	m->n = (uint16_t)n;
	b->serial++;
	return m->id;
}

pb_msg_t *pb_get(pb_t *b, uint32_t id)
{
	for (int i = 0; i < b->n; i++)
		if (b->m[i].id == id)
			return &b->m[i];
	return NULL;
}

bool pb_delete(pb_t *b, uint32_t id)
{
	for (int i = 0; i < b->n; i++)
		if (b->m[i].id == id) {
			free(b->m[i].body);
			memmove(&b->m[i], &b->m[i + 1], sizeof(b->m[0]) * (size_t)(b->n - i - 1));
			b->n--;
			b->serial++;
			return true;
		}
	return false;
}

void pb_clear(pb_t *b)
{
	for (int i = 0; i < b->n; i++)
		free(b->m[i].body);
	b->n = 0;
	b->serial++;
}

static uint32_t sum(const uint8_t *b, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}
static uint8_t *p32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		*p++ = (uint8_t)(v >> 8 * i);
	return p;
}
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint8_t *put_text(uint8_t *p, const char *t)
{
	const size_t n = strlen(t);
	*p++ = (uint8_t)n;
	memcpy(p, t, n);
	return p + n;
}
static const uint8_t *get_text(const uint8_t *p, const uint8_t *end, char *t, size_t room)
{
	if (!p || p >= end || *p >= room || p + 1 + *p > end)
		return NULL;
	memcpy(t, p + 1, *p);
	t[*p] = 0;
	return p + 1 + *p;
}

#define PB_MAGIC "TPB1"
int pb_pack(const pb_t *b, uint8_t *out, int max)
{
	uint8_t *p = out;
	int need = 16;
	for (int i = 0; i < b->n; i++)
		need += 96 + b->m[i].n;
	if (need > max)
		return 0;
	memcpy(p, PB_MAGIC, 4);
	p = p32(p + 4, b->last);
	*p++ = (uint8_t)b->n;
	for (int i = 0; i < b->n; i++) {
		const pb_msg_t *m = &b->m[i];
		p = p32(p32(p, m->id), m->utc);
		*p++ = m->read;
		p = put_text(put_text(put_text(p, m->from), m->to), m->subject);
		*p++ = (uint8_t)m->n;
		*p++ = (uint8_t)(m->n >> 8);
		memcpy(p, m->body, m->n);
		p += m->n;
	}
	p = p32(p, sum(out, (int)(p - out)));
	return (int)(p - out);
}

bool pb_unpack(pb_t *b, const uint8_t *in, int n)
{
	if (n < 13 || memcmp(in, PB_MAGIC, 4) || g32(in + n - 4) != sum(in, n - 4) || in[8] > PB_MAX)
		return false;
	pb_t *got = calloc(1, sizeof(*got));
	if (!got)
		return false;
	const uint8_t *p = in + 9, *end = in + n - 4;
	bool ok = true;
	got->last = g32(in + 4);
	for (int i = 0; i < in[8] && ok; i++) {
		pb_msg_t *m = &got->m[i];
		ok = end - p >= 9;
		if (!ok)
			break;
		m->id = g32(p);
		m->utc = g32(p + 4);
		m->read = p[8] != 0;
		p = get_text(get_text(get_text(p + 9, end, m->from, sizeof(m->from)), end, m->to, sizeof(m->to)), end, m->subject, sizeof(m->subject));
		ok = p && end - p >= 2;
		if (!ok)
			break;
		m->n = (uint16_t)(p[0] | p[1] << 8);
		p += 2;
		ok = m->n <= PB_BODY && end - p >= m->n && (m->body = malloc((size_t)m->n + 1)) != NULL;
		if (!ok)
			break;
		memcpy(m->body, p, m->n);
		m->body[m->n] = 0;
		p += m->n;
		got->n++;
	}
	ok = ok && p == end;
	if (ok) {
		pb_clear(b);
		const uint32_t s = b->serial;
		*b = *got;
		b->serial = s;
	} else {
		pb_clear(got);
	}
	free(got);
	return ok;
}

// ---- A link -------------------------------------------------------------------------------------------------------
static uint32_t now(const pk_t *e) { return e->io.ms(e->io.ctx); }
static bool past(const pk_t *e, uint32_t at) { return (int32_t)(now(e) - at) >= 0; }
static void moved(pk_t *e) { e->io.moved(e->io.ctx); }

static void put(pk_t *e, const pk_frame_t *f)
{
	uint8_t b[PK_FRAME_MAX];
	const int n = pk_encode(f, b, sizeof(b));
	if (!n)
		return;
	e->io.send(e->io.ctx, b, n);
	e->io.frame(e->io.ctx, true, f, b, n);
}

static void link_put(pk_t *e, pk_link_t *l, uint8_t control, bool command, const uint8_t *text, int n)
{
	pk_frame_t f = { .dst = l->remote, .src = l->local, .ndigi = l->nvia, .command = command, .control = control, .pid = AX25_PID_NONE,
			 .info = text, .len = (uint16_t)n };
	memcpy(f.digi, l->via, sizeof(f.digi));
	put(e, &f);
	if (!pk_is_u(&f))
		l->owe = false;			// (it says what has come)
}
static void put_u(pk_t *e, pk_link_t *l, uint8_t kind, bool pf, bool command) { link_put(e, l, (uint8_t)(kind | (pf ? PK_PF : 0)), command, NULL, 0); }
static void put_s(pk_t *e, pk_link_t *l, uint8_t kind, bool pf, bool command)
{
	link_put(e, l, (uint8_t)(l->vr << 5 | (pf ? PK_PF : 0) | kind), command, NULL, 0);
}
static void put_i(pk_t *e, pk_link_t *l, int ns) { link_put(e, l, (uint8_t)(l->vr << 5 | ns << 1), true, l->sent[ns].b, l->sent[ns].n); }

static void t1_start(pk_t *e, pk_link_t *l)
{
	l->t1 = now(e) + T1_MS + T1_DIGI_MS * l->nvia + e->io.rnd(e->io.ctx) % T1_ODD_MS;
	l->t1_on = true;
}
static void t3_start(pk_t *e, pk_link_t *l)
{
	l->t3 = now(e) + T3_MS;
	l->t3_on = true;
}

static void news(pk_t *e, const char *peer, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void news(pk_t *e, const char *peer, const char *fmt, ...)
{
	char t[160];
	va_list a;
	va_start(a, fmt);
	int n = vsnprintf(t, sizeof(t), fmt, a);
	va_end(a);
	e->io.line(e->io.ctx, PKL_SYS, peer, t, n < (int)sizeof(t) ? n : (int)sizeof(t) - 1, false, false);
}

static int sent_n(const pk_link_t *l)
{
	int n = 0;
	for (int i = 0; i < 8; i++)
		n += l->sent[i].out;
	return n;
}

int pk_waiting(const pk_link_t *l)
{
	int n = l->q_n;
	for (int i = 0; i < 8; i++)
		n += l->sent[i].out ? l->sent[i].n : 0;
	return n;
}

static void reset(pk_link_t *l)
{
	l->vs = l->vr = l->va = l->tries = 0;
	l->their_busy = l->rejected = l->asking = l->owe = false;
	memset(l->sent, 0, sizeof(l->sent));
}

static void queue(pk_link_t *l, const char *t, int n)	// (more than there is room for is left out: a caller that asks and doesn't read)
{
	for (int i = 0; i < n && l->q_n < PK_QUEUE; i++)
		l->q[(l->q_at + l->q_n++) % PK_QUEUE] = (uint8_t)t[i];
}

static void push(pk_t *e, pk_link_t *l)	// what the window, the other end and the queue allow
{
	while (l->state == PK_UP && !l->asking && !l->their_busy && l->q_n && sent_n(l) < WINDOW) {
		const int ns = l->vs, n = l->q_n < PK_TEXT ? l->q_n : PK_TEXT;
		for (int i = 0; i < n; i++)
			l->sent[ns].b[i] = l->q[(l->q_at + i) % PK_QUEUE];
		l->q_at = (uint16_t)((l->q_at + n) % PK_QUEUE);
		l->q_n = (uint16_t)(l->q_n - n);
		l->sent[ns].n = (uint8_t)n;
		l->sent[ns].out = true;
		l->vs = (l->vs + 1) & 7;
		put_i(e, l, ns);
		if (!l->t1_on)
			t1_start(e, l);
		l->t3_on = false;
	}
}

static void take_back(pk_link_t *l)	// what has gone out and nobody has acknowledged waits again, before the rest
{
	for (int ns = (l->vs + 7) & 7, k = sent_n(l); k > 0; k--, ns = (ns + 7) & 7) {
		const int n = l->sent[ns].n;
		if (l->q_n + n > PK_QUEUE)
			break;
		l->q_at = (uint16_t)((l->q_at + PK_QUEUE - n) % PK_QUEUE);
		for (int i = 0; i < n; i++)
			l->q[(l->q_at + i) % PK_QUEUE] = l->sent[ns].b[i];
		l->q_n = (uint16_t)(l->q_n + n);
	}
}

static void whole_line(pk_t *e, pk_link_t *l);
static void box_hello(pk_t *e, pk_link_t *l);

static void set_state(pk_t *e, pk_link_t *l, int state, const char *why)
{
	const int was = l->state;
	char peer[PK_CALL + 6];
	if (state == was)
		return;
	ax25_addr_format(&l->remote, false, peer);
	if (state == PK_OFF && l->nrx && l->role == PK_TERM)
		whole_line(e, l);		// (what had come of a line)
	l->state = (uint8_t)state;
	if (state == PK_OFF) {
		l->t1_on = l->t3_on = false;
		snprintf(l->why, sizeof(l->why), "%s", why);
		l->q_n = 0;
		memset(l->sent, 0, sizeof(l->sent));
		l->nrx = 0;
		l->open = false;
		free(l->body);
		l->body = NULL;
	}
	if (l->role == PK_BOX) {
		if (state == PK_UP)
			box_hello(e, l);
	} else if (state == PK_UP) {
		news(e, peer, "*** Connected to %s", peer);
	} else if (state == PK_OFF) {
		news(e, peer, "*** %s %s%s%s", was == PK_CALLING ? "No link to" : "Disconnected from", peer, why[0] ? ": " : "", why);
	}
	moved(e);
}

static bool acked_to(pk_t *e, pk_link_t *l, int nr)	// what we sent before nr has come. False: that is out of the window
{
	if (((nr - l->va) & 7) > ((l->vs - l->va) & 7))
		return false;
	bool any = false;
	while (l->va != nr) {
		l->sent[l->va].out = false;
		l->va = (l->va + 1) & 7;
		any = true;
	}
	if (any) {
		l->tries = 0;
		if (!l->asking) {
			if (sent_n(l)) {
				t1_start(e, l);
			} else {
				l->t1_on = false;
				t3_start(e, l);
			}
		}
	}
	return true;
}

static void again_from(pk_t *e, pk_link_t *l, int nr)	// everything after nr once more, in order
{
	for (int ns = nr; ns != l->vs; ns = (ns + 1) & 7)
		if (l->sent[ns].out)
			put_i(e, l, ns);
	if (sent_n(l))
		t1_start(e, l);
}

static void text_in(pk_t *e, pk_link_t *l, const uint8_t *b, int n);

static void on_u(pk_t *e, pk_link_t *l, const pk_frame_t *f)
{
	const bool pf = (f->control & PK_PF) != 0;
	const int was = l->state;
	switch (f->control & ~PK_PF) {
	case PK_SABM:
		if (!f->command)
			break;
		if (was == PK_UP && l->fresh)	// our answer to its call never came, and nor did what we said after it
			take_back(l);
		reset(l);
		put_u(e, l, PK_UA, pf, false);
		l->t1_on = false;
		t3_start(e, l);
		if (was != PK_UP) {
			l->fresh = true;
			set_state(e, l, PK_UP, "");
		} else if (l->role == PK_TERM && !l->fresh) {
			char peer[PK_CALL + 6];
			ax25_addr_format(&l->remote, false, peer);
			news(e, peer, "*** %s started the link again", peer);
		}
		push(e, l);
		break;
	case PK_UA:
		if (f->command)
			break;
		if (was == PK_CALLING) {
			reset(l);
			l->t1_on = false;
			t3_start(e, l);
			set_state(e, l, PK_UP, "");
			push(e, l);
		} else if (was == PK_ENDING) {
			set_state(e, l, PK_OFF, "");
		}
		break;
	case PK_DISC:
		if (!f->command)
			break;
		put_u(e, l, was != PK_OFF ? PK_UA : PK_DM, pf, false);
		set_state(e, l, PK_OFF, was == PK_UP ? "the other station ended it" : "");
		break;
	case PK_DM:
		if (f->command)
			break;
		if (was == PK_CALLING)
			set_state(e, l, PK_OFF, "busy, or nobody there to connect to");
		else if (was != PK_OFF)
			set_state(e, l, PK_OFF, was == PK_ENDING ? "" : "the link was lost");
		break;
	case PK_FRMR:
		set_state(e, l, PK_OFF, "the other station couldn't follow (FRMR)");
		break;
	default: break;
	}
}

static void on_i(pk_t *e, pk_link_t *l, const pk_frame_t *f)
{
	const bool pf = (f->control & PK_PF) != 0;
	if (!acked_to(e, l, f->control >> 5))
		return;
	if ((f->control >> 1 & 7) == l->vr) {
		l->vr = (l->vr + 1) & 7;
		l->rejected = false;
		l->owe = true;
		l->last_rx = now(e);
		text_in(e, l, f->info, f->len);
		if (pf && l->state == PK_UP)
			put_s(e, l, PK_RR, true, false);	// asked: answered at once
	} else if (!l->rejected) {
		l->rejected = true;
		put_s(e, l, PK_REJ, pf, false);		// one is missing: from there again, please
	} else if (pf) {
		put_s(e, l, PK_RR, true, false);
	}
}

static void on_s(pk_t *e, pk_link_t *l, const pk_frame_t *f)
{
	const bool pf = (f->control & PK_PF) != 0;
	const int kind = f->control & 15, nr = f->control >> 5;
	if (!acked_to(e, l, nr))
		return;
	l->their_busy = kind == PK_RNR;
	if (l->their_busy && (l->q_n || sent_n(l)) && !l->t1_on)
		t1_start(e, l);				// asked again in a while whether it has room
	if (f->command && pf)
		put_s(e, l, PK_RR, true, false);	// where are we? Here
	if (l->asking && !f->command && pf) {		// the answer to that from us: on from where it is
		l->asking = false;
		l->tries = 0;
		l->t1_on = false;
		if (sent_n(l))
			again_from(e, l, nr);
		else
			t3_start(e, l);
	} else if (kind == PK_REJ && !l->asking) {
		again_from(e, l, nr);
	}
}

static void link_receive(pk_t *e, pk_link_t *l, const pk_frame_t *f)
{
	if (pk_is_u(f)) {
		on_u(e, l, f);
		return;
	}
	if (l->state != PK_UP)
		return;
	l->fresh = false;
	if (pk_is_i(f))
		on_i(e, l, f);
	else
		on_s(e, l, f);
	push(e, l);
}

static void hang_up(pk_t *e, pk_link_t *l)
{
	if (l->state == PK_UP) {
		l->q_n = 0;
		set_state(e, l, PK_ENDING, "");
		l->tries = 0;
		put_u(e, l, PK_DISC, true, true);
		t1_start(e, l);
		l->t3_on = false;
	} else if (l->state != PK_OFF) {
		set_state(e, l, PK_OFF, l->state == PK_CALLING ? "called off" : "");
	}
}

static void link_tick(pk_t *e, pk_link_t *l)
{
	if (l->t1_on && past(e, l->t1)) {
		l->t1_on = false;
		if (++l->tries > TRIES) {
			if (l->state == PK_UP)
				put_u(e, l, PK_DM, false, false);
			set_state(e, l, PK_OFF, l->state == PK_ENDING ? "" : "no answer");
			return;
		}
		if (l->state == PK_CALLING) {
			put_u(e, l, PK_SABM, true, true);
		} else if (l->state == PK_ENDING) {
			put_u(e, l, PK_DISC, true, true);
		} else if (l->state == PK_UP) {
			l->asking = true;
			put_s(e, l, PK_RR, true, true);		// where are you?
		}
		t1_start(e, l);
	} else if (l->t3_on && l->state == PK_UP && !l->t1_on && past(e, l->t3)) {
		l->t3_on = false;
		l->asking = true;
		l->tries = 0;
		put_s(e, l, PK_RR, true, true);
		t1_start(e, l);
	}
	push(e, l);
	if (l->owe && l->state == PK_UP && now(e) - l->last_rx >= T2_MS)	// still owed once the burst it was for is over: by itself
		put_s(e, l, PK_RR, false, false);
}

// ---- What comes over it -------------------------------------------------------------------------------------------
static void box_line(pk_t *e, pk_link_t *l, char *t);

static void whole_line(pk_t *e, pk_link_t *l)
{
	char peer[PK_CALL + 6];
	l->rx[l->nrx] = 0;
	const int n = l->nrx;
	l->nrx = 0;
	if (l->role == PK_BOX) {
		box_line(e, l, l->rx);
		return;
	}
	ax25_addr_format(&l->remote, false, peer);
	e->io.line(e->io.ctx, PKL_RX, peer, l->rx, n, l->open, false);
	l->open = false;
}

static void text_in(pk_t *e, pk_link_t *l, const uint8_t *b, int n)
{
	for (int i = 0; i < n && l->state == PK_UP; i++) {
		const uint8_t c = b[i];
		const bool after_cr = l->cr;
		l->cr = c == '\r';
		if (c == '\n' && after_cr)
			continue;
		if (c == '\r' || c == '\n') {
			whole_line(e, l);
		} else if (c == 0x1A && l->role == PK_BOX) {	// (the other way there is to end a message)
			if (l->nrx)
				whole_line(e, l);
			char ex[] = "/EX";
			if (l->at == 2)
				box_line(e, l, ex);
		} else if (c >= 32 || c == '\t') {
			l->rx[l->nrx++] = (char)c;
			if (l->role == PK_BOX && l->nrx >= (int)sizeof(l->rx) - 1) {
				whole_line(e, l);
			} else if (l->role == PK_TERM && l->nrx >= 200) {	// a very long one is shown as it comes
				char peer[PK_CALL + 6];
				ax25_addr_format(&l->remote, false, peer);
				e->io.line(e->io.ctx, PKL_RX, peer, l->rx, l->nrx, l->open, true);
				l->open = true;
				l->nrx = 0;
			}
		}
	}
}

// ---- The mailbox: one caller --------------------------------------------------------------------------------------
enum { AT_COMMAND, AT_SUBJECT, AT_BODY };
static void out(pk_link_t *l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void out(pk_link_t *l, const char *fmt, ...)
{
	char t[256];
	va_list a;
	va_start(a, fmt);
	int n = vsnprintf(t, sizeof(t), fmt, a);
	va_end(a);
	queue(l, t, n < (int)sizeof(t) ? n : (int)sizeof(t) - 1);
}
static void prompt(pk_link_t *l)
{
	char c[PK_CALL + 6];
	ax25_addr_format(&l->local, false, c);
	out(l, "%s>\r", c);
}

static bool base_is(const char *call, const char *base)	// that station, whatever its SSID
{
	const size_t n = strlen(base);
	return !strncmp(call, base, n) && (call[n] == 0 || call[n] == '-');
}
static bool theirs(const pk_link_t *l, const pb_msg_t *m)	// left for whoever called, or by them
{
	return base_is(m->to, l->remote.call) || base_is(m->from, l->remote.call);
}

static void box_hello(pk_t *e, pk_link_t *l)
{
	char me[PK_CALL + 6];
	const ax25_addr_t t = { .ssid = e->set.term_ssid };
	ax25_addr_t own = t;
	snprintf(own.call, sizeof(own.call), "%s", e->me.call);
	ax25_addr_format(&own, false, me);
	int n = 0;
	for (int i = 0; i < e->box->n; i++)
		n += theirs(l, &e->box->m[i]);
	l->at = AT_COMMAND;
	out(l, "Tropo P4 mailbox of %s. %d message%s for you. H for help.\r", me, n, n == 1 ? "" : "s");
	prompt(l);
}

static pb_msg_t *box_find(pk_t *e, const pk_link_t *l, const char *arg)
{
	char *end;
	const unsigned long n = strtoul(arg, &end, 10);
	pb_msg_t *m = end != arg && !*end ? pb_get(e->box, (uint32_t)n) : NULL;
	return m && theirs(l, m) ? m : NULL;
}

static void box_line(pk_t *e, pk_link_t *l, char *t)
{
	char when[32];
	if (l->at == AT_SUBJECT) {
		while (*t == ' ' || *t == '\t')
			t++;
		snprintf(l->subject, sizeof(l->subject), "%s", t);
		for (size_t n = strlen(l->subject); n && l->subject[n - 1] == ' ';)
			l->subject[--n] = 0;
		l->at = AT_BODY;
		l->nbody = 0;
		out(l, "Enter the message. End it with /EX on a line of its own.\r");
		return;
	}
	if (l->at == AT_BODY) {
		const char *s = t;
		while (*s == ' ' || *s == '\t')
			s++;
		if (s[0] == '/' && (s[1] | 32) == 'e' && (s[2] | 32) == 'x' && strspn(s + 3, " \t") == strlen(s + 3)) {
			char who[PK_CALL + 6];
			ax25_addr_format(&l->remote, false, who);
			int a = 0, b = l->nbody;
			while (a < b && l->body[a] == '\n')
				a++;
			while (b > a && l->body[b - 1] == '\n')
				b--;
			const uint32_t id = pb_add(e->box, e->io.utc(e->io.ctx), who, l->to, l->subject, l->body ? l->body + a : "", b - a);
			free(l->body);
			l->body = NULL;
			l->at = AT_COMMAND;
			if (id)
				out(l, "Message %u saved for %s.\r", (unsigned)id, l->to);
			else
				out(l, "Sorry, the mailbox is full. It wasn't saved.\r");
			prompt(l);
			moved(e);
			return;
		}
		const int n = (int)strlen(t);
		if (l->body && l->nbody + n + 1 <= PB_BODY) {
			memcpy(l->body + l->nbody, t, (size_t)n);
			l->nbody += n;
			l->body[l->nbody++] = '\n';
		}
		return;
	}
	char *rest, *cmd = strtok_r(t, " \t", &rest), *arg = cmd ? strtok_r(NULL, " \t", &rest) : NULL;
	if (!cmd) {
		prompt(l);
		return;
	}
	if (!arg)
		arg = cmd + strlen(cmd);
	for (char *c = cmd; *c; c++)
		if (*c >= 'a' && *c <= 'z')
			*c = (char)(*c - 32);
#define IS(x) !strcmp(cmd, x)
	if (IS("H") || IS("?") || IS("HELP")) {
		out(l, "Commands:\rL        list your messages\rR n      read message n\rS CALL   leave a message for CALL\r");
		out(l, "K n      delete message n\rB        bye\r");
	} else if (IS("L") || IS("LM") || IS("LIST")) {
		int n = 0;
		for (int i = 0; i < e->box->n; i++) {
			const pb_msg_t *m = &e->box->m[i];
			if (!theirs(l, m))
				continue;
			e->io.when(e->io.ctx, when, sizeof(when), m->utc);
			out(l, "%-4u %s %-9s > %-9s %s\r", (unsigned)m->id, when, m->from, m->to, m->subject);
			n++;
		}
		if (!n)
			out(l, "No messages.\r");
	} else if (IS("R") || IS("READ")) {
		pb_msg_t *m = box_find(e, l, arg);
		if (!m) {
			out(l, "No message %.12s for you. L lists them.\r", arg);
		} else {
			e->io.when(e->io.ctx, when, sizeof(when), m->utc);
			out(l, "Msg %u from %s to %s, %s\rSubject: %s\r\r", (unsigned)m->id, m->from, m->to, when, m->subject);
			for (int i = 0; i < m->n; i++)
				queue(l, m->body[i] == '\n' ? "\r" : &m->body[i], 1);
			out(l, "\r[End of message %u]\r", (unsigned)m->id);
			if (base_is(m->to, l->remote.call) && !m->read) {
				m->read = true;
				e->box->serial++;
				moved(e);
			}
		}
	} else if (IS("S") || IS("SP") || IS("SEND")) {
		ax25_addr_t to = { .ssid = e->set.term_ssid };
		snprintf(to.call, sizeof(to.call), "%s", e->me.call);
		if (*arg && !call_of(arg, &to)) {
			char me[PK_CALL + 6];
			ax25_addr_format(&e->me, false, me);
			out(l, "S CALL: CALL is a callsign, like %s.\r", me);
			prompt(l);
			return;
		}
		char c[PK_CALL + 6];
		ax25_addr_format(&to, false, c);
		snprintf(l->to, sizeof(l->to), "%.9s", c);
		free(l->body);
		l->body = malloc(PB_BODY);
		if (!l->body) {
			out(l, "Sorry, there is no room for one now.\r");
			prompt(l);
			return;
		}
		l->at = AT_SUBJECT;
		out(l, "Subject:\r");
		return;
	} else if (IS("K") || IS("KM") || IS("KILL") || IS("D")) {
		pb_msg_t *m = box_find(e, l, arg);
		if (!m) {
			out(l, "No message %.12s of yours. L lists them.\r", arg);
		} else {
			const unsigned id = (unsigned)m->id;
			pb_delete(e->box, m->id);
			out(l, "Message %u deleted.\r", id);
			moved(e);
		}
	} else if (IS("B") || IS("BYE") || IS("Q") || IS("QUIT")) {
		out(l, "73, goodbye.\r");
		l->bye = true;
		return;
	} else {
		out(l, "%.10s? H for help.\r", cmd);
	}
#undef IS
	prompt(l);
}

// ---- The engine ---------------------------------------------------------------------------------------------------
void pk_init(pk_t *e, const pk_io_t *io, pb_t *box)
{
	memset(e, 0, sizeof(*e));
	e->io = *io;
	e->box = box;
	e->set.box_ssid = 1;
	e->set.box_on = true;
	snprintf(e->set.to.call, sizeof(e->set.to.call), "CQ");
	for (int i = 1; i < PK_LINKS; i++)
		e->link[i].role = PK_BOX;
}

void pk_drop(pk_t *e, const char *why)
{
	for (int i = 0; i < PK_LINKS; i++)
		set_state(e, &e->link[i], PK_OFF, why);
}

static void beacon_first(pk_t *e)
{
	e->beacon_on = e->set.beacon[0] && e->set.beacon_min;
	e->beacon_at = now(e) + BEACON_FIRST_MS;
}

void pk_set(pk_t *e, const pk_setup_t *s)
{
	const bool numbers = s->term_ssid != e->set.term_ssid || s->box_ssid != e->set.box_ssid;
	const bool beacon = strcmp(s->beacon, e->set.beacon) || s->beacon_min != e->set.beacon_min;
	if (numbers)
		pk_drop(e, "the callsigns' numbers were changed");
	e->set = *s;
	if (!s->box_on)
		for (int i = 1; i < PK_LINKS; i++)
			hang_up(e, &e->link[i]);
	if (beacon)
		beacon_first(e);
}

void pk_call(pk_t *e, const char *call)
{
	ax25_addr_t a;
	const bool ok = call && call[0] && call_of(call, &a);
	if (ok != e->known || (ok && !same_call(&a, &e->me))) {
		pk_drop(e, e->known ? "the radio's callsign has changed" : "");
		e->known = ok;
		if (ok)
			e->me = a;
		beacon_first(e);
		moved(e);
	} else if (ok) {
		e->me = a;
	}
}

void pk_power(pk_t *e, bool on)
{
	if (on == e->on)
		return;
	if (!on)
		pk_drop(e, "packet was turned off");
	e->on = on;
	if (on)
		beacon_first(e);
	moved(e);
}

bool pk_mine(const pk_t *e, const char *call) { return e->known && base_is(call, e->me.call); }

// To somebody with whom there is no link: there is none
static void refuse(pk_t *e, const pk_frame_t *f)
{
	pk_frame_t r = { .dst = f->src, .src = f->dst, .ndigi = f->ndigi, .command = false, .control = (uint8_t)(PK_DM | (f->control & PK_PF)) };
	r.dst.h = r.src.h = false;
	for (int i = 0; i < f->ndigi; i++) {		// (back the way it came)
		r.digi[i] = f->digi[f->ndigi - 1 - i];
		r.digi[i].h = false;
	}
	put(e, &r);
}

static bool addr_is(const ax25_addr_t *a, const ax25_addr_t *b) { return a->ssid == b->ssid && same_call(a, b); }

static const char *const EVERYONE[] = { "CQ", "QST", "ALL" };
static void said(pk_t *e, const pk_frame_t *f)	// to everyone, or to us without a link: the channel's chat
{
	bool ours = e->known && same_call(&f->dst, &e->me);
	for (size_t i = 0; i < sizeof(EVERYONE) / sizeof(EVERYONE[0]); i++)
		ours |= !strcmp(f->dst.call, EVERYONE[i]);
	if (!ours || f->pid != AX25_PID_NONE)
		return;
	char t[PK_FRAME_MAX + 1], peer[PK_CALL + 6];
	int n = 0;
	for (int i = 0; i < f->len && n < (int)sizeof(t) - 1; i++) {
		const uint8_t c = f->info[i];
		if (c == '\r' || c == '\n') {
			if (c == '\r' && i + 1 < f->len && f->info[i + 1] == '\n')
				i++;
			t[n++] = '\n';
		} else if (c >= 32 || c == '\t') {
			t[n++] = (char)c;
		}
	}
	int a = 0;
	while (n && (t[n - 1] == '\n' || t[n - 1] == ' '))
		n--;
	while (a < n && (t[a] == '\n' || t[a] == ' '))
		a++;
	ax25_addr_format(&f->src, false, peer);
	if (n > a)
		e->io.line(e->io.ctx, PKL_UI, peer, t + a, n - a, false, false);
}

void pk_receive(pk_t *e, const uint8_t *b, int n)
{
	pk_frame_t f;
	if (!pk_decode(b, n, &f))
		return;
	const bool ui = pk_is_ui(&f);
	const int what = ui && f.pid == AX25_PID_NONE && e->io.what ? e->io.what(e->io.ctx, &f) : PKW_NONE;
	e->io.frame(e->io.ctx, false, &f, b, n);
	if (what == PKW_MAIL) {		// between stations of one callsign: before the look at whether it is one of ours
		e->io.taken(e->io.ctx, what, &f);
		return;
	}
	if (ui && what == PKW_NONE)
		e->io.ui(e->io.ctx, &f);		// (another SSID of ours is a station: its tracker)
	if (e->known && same_call(&f.src, &e->me))
		return;				// one of ours, repeated by a digipeater
	e->io.heard(e->io.ctx, &f);
	if (f.ndigi && !f.digi[f.ndigi - 1].h)
		return;				// it hasn't been through all of its digipeaters: the copy that has comes later
	if (what == PKW_MEMO) {
		e->io.taken(e->io.ctx, what, &f);
		return;
	}
	if (!e->on)
		return;
	if (ui) {
		said(e, &f);
		return;
	}
	if (!e->known || !same_call(&f.dst, &e->me))
		return;
	const bool box = f.dst.ssid == e->set.box_ssid, term = f.dst.ssid == e->set.term_ssid;
	if (!box && !term)
		return;				// (another SSID of ours may be another station of ours)
	pk_link_t *l = NULL;
	for (int i = 0; i < PK_LINKS && !l; i++)
		if (e->link[i].state != PK_OFF && addr_is(&e->link[i].local, &f.dst) && addr_is(&e->link[i].remote, &f.src))
			l = &e->link[i];
	if (!l) {
		const bool calls = pk_is_u(&f) && (f.control & ~PK_PF) == PK_SABM && f.command;
		char who[PK_CALL + 6];
		ax25_addr_format(&f.src, false, who);
		if (calls && term && !(box && e->set.box_on)) {
			if (e->link[0].state == PK_OFF)
				l = &e->link[0];
			else
				news(e, who, "*** %s tried to connect while you were busy", who);
		} else if (calls && box && e->set.box_on) {
			for (int i = 1; i < PK_LINKS && !l; i++)
				if (e->link[i].state == PK_OFF)
					l = &e->link[i];
		}
		if (!l) {
			if (f.command)
				refuse(e, &f);
			return;
		}
		const uint8_t role = l->role;
		free(l->body);
		memset(l, 0, sizeof(*l));
		l->role = role;
		l->local = f.dst;
		l->remote = f.src;
		l->local.h = l->remote.h = false;
		l->nvia = f.ndigi;
		for (int i = 0; i < f.ndigi; i++) {
			l->via[i] = f.digi[f.ndigi - 1 - i];
			l->via[i].h = false;
		}
	}
	link_receive(e, l, &f);
}

void pk_tick(pk_t *e)
{
	if (e->on && e->known && e->beacon_on && past(e, e->beacon_at)) {
		pk_frame_t f = { .src = e->me, .ndigi = e->set.nvia, .command = true, .control = PK_UI, .pid = AX25_PID_NONE,
				 .info = (const uint8_t *)e->set.beacon, .len = (uint16_t)strlen(e->set.beacon) };
		e->beacon_at = now(e) + e->set.beacon_min * 60000u;
		snprintf(f.dst.call, sizeof(f.dst.call), "BEACON");
		f.src.ssid = e->set.term_ssid;
		f.src.h = false;
		memcpy(f.digi, e->set.via, sizeof(f.digi));
		put(e, &f);
	}
	for (int i = 0; i < PK_LINKS; i++) {
		pk_link_t *l = &e->link[i];
		if (l->state == PK_OFF)
			continue;
		link_tick(e, l);
		if (l->bye && l->state == PK_UP && !pk_waiting(l)) {	// the mailbox has said goodbye, and that has come
			l->bye = false;
			hang_up(e, l);
		}
	}
	// text with no end to its line yet: a prompt shows after a quiet second; anything else after 20 (the rest may be on its way)
	pk_link_t *t = &e->link[0];
	if (t->nrx && t->state == PK_UP) {
		const uint32_t quiet = now(e) - t->last_rx;
		int k = t->nrx;
		while (k && t->rx[k - 1] == ' ')
			k--;
		if (quiet >= 20000 || (quiet >= 1000 && k && strchr(">:?#$]", t->rx[k - 1]))) {
			char peer[PK_CALL + 6];
			ax25_addr_format(&t->remote, false, peer);
			e->io.line(e->io.ctx, PKL_RX, peer, t->rx, t->nrx, t->open, true);
			t->open = true;
			t->nrx = 0;
		}
	}
}

const char *pk_connect(pk_t *e, const char *call, const char *via)
{
	pk_link_t *l = &e->link[0];
	ax25_addr_t to, digi[AX25_MAX_DIGIS];
	uint8_t n = 0;
	if (!e->known)
		return "The radio has no callsign: set it in its Tools > APRS";
	if (l->state != PK_OFF)
		return "Connected already: disconnect first";
	if (!call_of(call, &to))
		return "That isn't a callsign";
	if (!pk_path(via, digi, &n))
		return "The digipeaters aren't callsigns, or are more than eight";
	if (same_call(&to, &e->me) && to.ssid == e->set.term_ssid)
		return "That is your own callsign";
	memset(l, 0, sizeof(*l));
	l->role = PK_TERM;
	l->local = e->me;
	l->local.ssid = e->set.term_ssid;
	l->local.h = false;
	l->remote = to;
	memcpy(l->via, digi, sizeof(digi[0]) * n);
	l->nvia = n;
	char who[PK_CALL + 6], way[128];
	pk_frame_t f = { .ndigi = n };
	memcpy(f.digi, digi, sizeof(digi[0]) * n);
	via_text(&f, way, sizeof(way));
	ax25_addr_format(&to, false, who);
	news(e, who, "Connecting to %s%s%s", who, n ? " via " : "", way);
	reset(l);
	set_state(e, l, PK_CALLING, "");
	put_u(e, l, PK_SABM, true, true);
	t1_start(e, l);
	return NULL;
}

void pk_disconnect(pk_t *e) { hang_up(e, &e->link[0]); }

const char *pk_say(pk_t *e, const char *text)
{
	pk_link_t *l = &e->link[0];
	char who[PK_CALL + 6];
	const int n = (int)strlen(text);
	if (l->state == PK_UP) {
		if (l->q_n + n + 1 > PK_QUEUE)
			return "Too much is waiting to go: give it a moment";
		ax25_addr_format(&l->remote, false, who);
		e->io.line(e->io.ctx, PKL_TX, who, text, n, false, false);
		queue(l, text, n);
		queue(l, "\r", 1);
		push(e, l);
		moved(e);
		return NULL;
	}
	if (l->state != PK_OFF)
		return "Wait until it is connected";
	if (!e->known)
		return "The radio has no callsign: set it in its Tools > APRS";
	if (strspn(text, " \t") == strlen(text))
		return "Nothing to send";
	pk_frame_t f = { .dst = e->set.to, .src = e->me, .ndigi = e->set.nvia, .command = true, .control = PK_UI, .pid = AX25_PID_NONE };
	f.dst.h = f.src.h = false;
	f.src.ssid = e->set.term_ssid;
	memcpy(f.digi, e->set.via, sizeof(f.digi));
	for (int at = 0; at < n; at += PK_TEXT) {
		f.info = (const uint8_t *)text + at;
		f.len = (uint16_t)(n - at < PK_TEXT ? n - at : PK_TEXT);
		put(e, &f);
	}
	ax25_addr_format(&e->set.to, false, who);
	e->io.line(e->io.ctx, PKL_UITX, who, text, n, false, false);
	return NULL;
}
