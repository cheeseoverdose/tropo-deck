// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "chat.h"
#include "hw.h"
#include "inbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t mx;
#define LOCK() xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mx)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif

// What pi/chat.py goes by, to the figure
#define HELLO_MS	20000u
#define SYNC_MS		2000u		// one device is sent the list this often at most
#define PACE_MS		12u		// between the packets of a longer answer
#define DAY		86400u
enum { HELLO = 1, HAVE, WANT, POST };
#define HEAD		12
static const uint16_t again_ms[3] = { 0, 350, 1100 };	// a new message goes out this often: nobody says that it came

static const char *const kinds[CHAT_KINDS] = { "Tropo device", "Pi", "tablet", "T-Display P4", "T-Deck", "T-Beam" };
const char *chat_kind(int k) { return kinds[k >= 0 && k < CHAT_KINDS ? k : 0]; }

static chat_cfg_t cfg;
static uint8_t me[6];			// made up at each start: what comes back from here isn't taken for somebody's

// ---- The board, under the lock: oldest first, those taken down in it too ---------------------------------------------
typedef struct {
	chat_post_t p;
	uint32_t from;			// who sent it: it has its photo, or had it first
	uint32_t ask_ms;		// that is asked for again then,
	uint16_t rest_s;		// ... and after this long the next time; 0: at once
	bool here;			// its photo is
} own_t;
static EXT_BSS own_t B[CHAT_KEEP];
static int nb;
static char name[CHAT_NAME + 1];
static uint32_t seen_t;
static uint64_t seen_id;
static uint32_t serial = 1;
static bool dirty;			// it is to be written down,
static uint32_t dirty_ms;		// ... since then
static uint64_t gone[16];		// photos to delete: their messages have gone, or there is no more room for them
static int ngone;
static int room = CHAT_KEEP;		// so many photos are kept, the newest

// ---- Who was heard --------------------------------------------------------------------------------------------------
#define THERE 24
static struct { uint32_t ip, ms, sent_ms; uint16_t port; uint8_t kind; bool same, sent; char name[CHAT_NAME + 1]; } T[THERE];
static bool on;
static bool other_clock;		// another's clock is known to be right:
static uint32_t other_t, other_ms;	// ... what it was, and when that was by hw_ms

// ---- What goes out, and when ------------------------------------------------------------------------------------------
#define OUT 320				// (three devices that miss the whole board at once)
static EXT_BSS struct { uint64_t id; uint32_t at, ip; uint16_t port; uint8_t what; } Q[OUT];
static int nq;
static uint32_t hello_at;

static void later(uint32_t ms, uint8_t what, uint64_t id, uint32_t ip, uint16_t port)
{
	if (nq < OUT) {
		Q[nq].id = id;
		Q[nq].at = hw_ms() + ms;
		Q[nq].ip = ip;
		Q[nq].port = port;
		Q[nq++].what = what;
	}
}

static void hello_in(uint32_t ms)
{
	const uint32_t at = hw_ms() + ms;
	if ((int32_t)(at - hello_at) < 0)
		hello_at = at;
}

static void changed(bool say)		// say: the others are to hear of it soon, and not from all of them at once
{
	serial++;
	if (!dirty) {
		dirty = true;
		dirty_ms = hw_ms();
	}
	if (say)
		hello_in(1500u + hw_rand() % 2000u);
}

// ---- Text -----------------------------------------------------------------------------------------------------------
// A character of UTF-8: how many bytes it takes, 0: none there is
static int utf8(const uint8_t *s, size_t n, uint32_t *c)
{
	const int k = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
	static const uint32_t least[5] = { 0, 0, 0x80, 0x800, 0x10000 };
	if (!k || (size_t)k > n)
		return 0;
	*c = k == 1 ? s[0] : s[0] & (0x7Fu >> k);
	for (int i = 1; i < k; i++) {
		if ((s[i] & 0xC0) != 0x80)
			return 0;
		*c = *c << 6 | (s[i] & 0x3Fu);
	}
	return *c < least[k] || *c > 0x10FFFFu ? 0 : k;
}

static bool shown(uint32_t c)		// not a control character, half of a pair, or one that means something only to who made it up
{
	return !(c < 0x20 || (c >= 0x7F && c < 0xA0) || (c >= 0xD800 && c < 0xF900) || c >= 0xF0000 || (c & 0xFFFE) == 0xFFFE);
}

static bool leans(uint32_t c)		// it belongs to the character before it
{
	return (c >= 0x300 && c < 0x370) || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0x20D0 && c < 0x2100);
}

void chat_clean(char *out, const char *in, size_t most, bool lines)
{
	const uint8_t *s = (const uint8_t *)in;
	size_t left = strlen(in), n = 0, sure = 0;	// sure: up to here whole characters with all that is on them
	bool full = false;
	while (left) {
		uint32_t c = 0;
		int k = utf8(s, left, &c);
		if (!k) {
			c = '?';		// (a byte that is no part of one)
			k = 1;
		} else if (c == '\r') {
			c = '\n';
			if (left > 1 && s[1] == '\n')
				k = 2;
		}
		const bool nl = c == '\n';
		if (nl || c == '\t')
			c = nl && lines ? '\n' : ' ';
		if ((c == ' ' || c == '\n') && n == 0)
			c = 0;			// nothing at its start
		if (c && (c == '\n' || shown(c))) {
			uint8_t b[4];
			const int w = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
			b[0] = (uint8_t)(w == 1 ? c : w == 2 ? 0xC0 | c >> 6 : w == 3 ? 0xE0 | c >> 12 : 0xF0 | c >> 18);
			for (int i = 1; i < w; i++)
				b[i] = (uint8_t)(0x80 | (c >> 6 * (w - 1 - i) & 0x3F));
			if (!leans(c))
				sure = n;
			if (n + (size_t)w > most) {
				full = true;
				break;
			}
			memcpy(out + n, b, (size_t)w);	// (never past what has been read: it is no longer than that was)
			n += (size_t)w;
		}
		s += k;
		left -= (size_t)k;
	}
	if (full)
		n = sure;
	while (n && (out[n - 1] == ' ' || out[n - 1] == '\n'))
		n--;
	out[n] = 0;
}

// ---- The board --------------------------------------------------------------------------------------------------------
static uint64_t fnv(uint64_t h, const uint8_t *d, size_t n)
{
	while (n--)
		h = (h ^ *d++) * 0x100000001B3ull;
	return h;
}

static uint8_t *put(uint8_t *o, uint64_t v, int n)
{
	for (int i = 0; i < n; i++)
		*o++ = (uint8_t)(v >> 8 * i);
	return o;
}

static uint64_t digest(void)
{
	uint64_t d = 0;
	for (int i = 0; i < nb; i++) {
		uint8_t b[9];
		put(put(b, B[i].p.id, 8), B[i].p.flags & CHAT_GONE, 1);
		d ^= fnv(0xCBF29CE484222325ull, b, 9);
	}
	return d;
}

static int find(uint64_t id)
{
	for (int i = 0; i < nb; i++)
		if (B[i].p.id == id)
			return i;
	return -1;
}

static void photo_goes(own_t *o)
{
	if (o->here && ngone < (int)(sizeof(gone) / sizeof(gone[0])))
		gone[ngone++] = o->p.id;
	o->here = false;
}

static int newer_photos(int i)		// how many messages after this one have a photo
{
	int n = 0;
	while (++i < nb)
		n += B[i].p.bytes != 0;
	return n;
}

static void make_room(void)		// the oldest photos go where there is no room for all
{
	for (int i = nb - 1, n = 0; i >= 0; i--)
		if (B[i].p.bytes && n++ >= room)
			photo_goes(&B[i]);
}

static bool before(const chat_post_t *a, const chat_post_t *b) { return a->t < b->t || (a->t == b->t && a->id < b->id); }

// One that came, or was written here. True: the board is another for it
static bool add(const chat_post_t *p, uint32_t from)
{
	int i = find(p->id);
	if (i >= 0) {
		own_t *o = &B[i];
		if ((o->p.flags & CHAT_GONE) || !(p->flags & CHAT_GONE))
			return false;
		photo_goes(o);
		o->p.flags |= CHAT_GONE;
		o->p.text[0] = 0;
		o->p.bytes = 0;
		return true;
	}
	if (nb == CHAT_KEEP) {
		if (before(p, &B[0].p))
			return false;
		photo_goes(&B[0]);
		memmove(&B[0], &B[1], sizeof(B[0]) * (size_t)(nb - 1));
		nb--;
	}
	for (i = nb; i > 0 && before(p, &B[i - 1].p); i--)
		;
	memmove(&B[i + 1], &B[i], sizeof(B[0]) * (size_t)(nb - i));
	nb++;
	memset(&B[i], 0, sizeof(B[i]));
	B[i].p = *p;
	B[i].from = from;
	return true;
}

static bool up(const own_t *o) { return !(o->p.flags & CHAT_GONE); }
static bool unseen(const own_t *o)
{
	return up(o) && !(o->p.flags & CHAT_MINE) && (o->p.t > seen_t || (o->p.t == seen_t && o->p.id > seen_id));
}

// What the time is, and whether that is known: this device's own clock, else another's that says its own is right
static uint32_t now_is(bool *sure)
{
	const uint32_t t = cfg.time ? cfg.time() : 0;
	*sure = t || other_clock;
	return t ? t : other_clock ? other_t + (hw_ms() - other_ms) / 1000u : 0;
}

// ---- The packets ------------------------------------------------------------------------------------------------------
typedef struct { const uint8_t *p; size_t n; bool bad; } in_t;
static uint64_t get(in_t *i, int n)
{
	uint64_t v = 0;
	if (i->n < (size_t)n) {
		i->bad = true;
		i->n = 0;
		return 0;
	}
	for (int k = 0; k < n; k++)
		v |= (uint64_t)i->p[k] << 8 * k;
	i->p += n;
	i->n -= (size_t)n;
	return v;
}

static void get_text(in_t *i, size_t n, char *o, size_t most, bool lines)
{
	static char b[1024];		// (one at a time: under the lock, or before there is anybody else)
	if (n > i->n || n >= sizeof(b)) {
		i->bad = true;
		i->n = 0;
		o[0] = 0;
		return;
	}
	memcpy(b, i->p, n);
	b[n] = 0;
	for (size_t k = 0; k < n; k++)
		if (!b[k])
			b[k] = ' ';
	i->p += n;
	i->n -= n;
	chat_clean(b, b, most, lines);
	memcpy(o, b, strlen(b) + 1);
}

// A message, as it is sent and as it is kept
static uint8_t *put_post(uint8_t *o, const chat_post_t *p, uint8_t flags)
{
	const size_t who = strlen(p->who), dev = strlen(p->on), text = strlen(p->text);
	o = put(put(put(o, p->id, 8), flags, 1), p->kind, 1);
	o = put(put(o, p->t, 4), who, 1);
	memcpy(o, p->who, who);
	o = put(o + who, dev, 1);
	memcpy(o, p->on, dev);
	o = put(o + dev, text, 2);
	memcpy(o, p->text, text);
	return put(put(put(put(o + text, p->bytes, 4), p->bytes ? p->w : 0, 2), p->bytes ? p->h : 0, 2), p->bytes ? p->crc : 0, 4);
}

static bool get_post(in_t *i, chat_post_t *p)
{
	memset(p, 0, sizeof(*p));
	p->id = get(i, 8);
	p->flags = (uint8_t)get(i, 1);
	p->kind = (uint8_t)get(i, 1);
	p->t = (uint32_t)get(i, 4);
	get_text(i, (size_t)get(i, 1), p->who, CHAT_NAME, false);
	get_text(i, (size_t)get(i, 1), p->on, CHAT_NAME, false);
	get_text(i, (size_t)get(i, 2), p->text, CHAT_TEXT, true);
	if (i->bad)
		return false;
	if (i->n >= 12) {			// (one from before there were photos ends here)
		p->bytes = (uint32_t)get(i, 4);
		p->w = (uint16_t)get(i, 2);
		p->h = (uint16_t)get(i, 2);
		p->crc = (uint32_t)get(i, 4);
	}
	if (p->bytes > CHAT_PHOTO || !p->w || !p->h || (p->flags & CHAT_GONE))
		p->bytes = 0;
	if (p->flags & CHAT_GONE)
		p->text[0] = 0;
	return p->text[0] || p->bytes || (p->flags & CHAT_GONE);
}

static uint8_t *head(uint8_t *o, uint8_t what)
{
	memcpy(o, "TCh1", 4);
	o[4] = what;
	o[5] = cfg.kind;
	memcpy(o + 6, me, 6);
	return o + HEAD;
}

// Made when it goes, of what there is then. 0: there is nothing to send any more
static size_t make(uint8_t *b, uint8_t what, uint64_t id)
{
	uint8_t *o = head(b, what);
	if (what == HELLO) {
		bool sure;
		const uint32_t t = now_is(&sure);
		o = put(put(put(put(o, (uint64_t)nb, 1), sure, 1), sure ? t : 0, 4), digest(), 8);
		*o++ = 0;			// (what this one is called: nothing)
	} else if (what == HAVE) {
		*o++ = (uint8_t)nb;
		for (int i = 0; i < nb; i++)
			o = put(put(o, B[i].p.id, 8), B[i].p.flags & CHAT_GONE, 1);
	} else {
		const int i = find(id);
		if (i < 0)
			return 0;
		o = put_post(o, &B[i].p, B[i].p.flags & (CHAT_GONE | CHAT_GUESS));
	}
	return (size_t)(o - b);
}

void chat_heard(const uint8_t *d, size_t n, uint32_t ip, uint16_t port)
{
	if (n < HEAD || memcmp(d, "TCh1", 4) || !memcmp(d + 6, me, 6))
		return;
	static uint8_t want[CHAT_PACKET];	// (the network's task's alone)
	size_t wants = 0;
	const uint32_t now = hw_ms();
	in_t in = { d + HEAD, n - HEAD, false };
	LOCK();
	int k = 0, old = 0;			// (old: the first free place, or the one that was heard the longest ago)
	for (; k < THERE && !(T[k].ip == ip && T[k].port == port); k++)
		if (T[old].ip && (!T[k].ip || now - T[k].ms > now - T[old].ms))
			old = k;
	if (k == THERE) {
		k = old;
		memset(&T[k], 0, sizeof(T[k]));
		T[k].ip = ip;
		T[k].port = port;
		serial++;
		for (int i = 0; i < nb; i++)	// (it may have a photo that nobody else had)
			B[i].rest_s = 0;
		hello_in(300u + hw_rand() % 1200u);	// it is to know soon that this one is here
	} else if (now - T[k].ms > CHAT_HERE_MS) {
		serial++;
		hello_in(300u + hw_rand() % 1200u);
	}
	T[k].ms = now;
	T[k].kind = d[5];
	switch (d[4]) {
	case HELLO: {
		get(&in, 1);
		const bool sure = get(&in, 1);
		const uint32_t t = (uint32_t)get(&in, 4);
		const uint64_t theirs = get(&in, 8);
		char called[CHAT_NAME + 1];
		get_text(&in, (size_t)get(&in, 1), called, CHAT_NAME, false);
		if (in.bad)
			break;
		const bool same = theirs == digest();
		if (T[k].same != same || strcmp(T[k].name, called))
			serial++;
		T[k].same = same;
		snprintf(T[k].name, sizeof(T[k].name), "%s", called);
		if (sure && t > 1700000000u) {
			other_clock = true;
			other_t = t;
			other_ms = now;
		}
		if (!same && (!T[k].sent || now - T[k].sent_ms > SYNC_MS)) {
			T[k].sent = true;
			T[k].sent_ms = now;
			later(hw_rand() % 300u, HAVE, 0, ip, port);
		}
		break;
	}
	case HAVE: {
		static uint8_t theirs[CHAT_KEEP];	// of each here: 1 it has it, 2 it has it as taken down
		memset(theirs, 0, sizeof(theirs));
		uint8_t *o = head(want, WANT) + 1;
		int c = (int)get(&in, 1), asked = 0;
		while (c-- > 0) {
			const uint64_t id = get(&in, 8);
			const uint8_t down = (uint8_t)get(&in, 1) & CHAT_GONE;
			if (in.bad)
				break;
			const int i = find(id);
			if (i >= 0)
				theirs[i] = down ? 2 : 1;
			if ((i < 0 || (down && up(&B[i]))) && asked < CHAT_KEEP) {
				o = put(o, id, 8);
				asked++;
			}
		}
		if (in.bad)
			break;
		want[HEAD] = (uint8_t)asked;
		wants = asked ? (size_t)(o - want) : 0;
		uint32_t at = PACE_MS;
		for (int i = 0; i < nb; i++)
			if (!theirs[i] || (theirs[i] == 1 && !up(&B[i]))) {
				later(at, POST, B[i].p.id, ip, port);
				at += PACE_MS;
			}
		break;
	}
	case WANT: {
		int c = (int)get(&in, 1);
		for (uint32_t at = 0; c-- > 0; at += PACE_MS) {
			const uint64_t id = get(&in, 8);
			if (in.bad)
				break;
			if (find(id) >= 0)
				later(at, POST, id, ip, port);
		}
		break;
	}
	case POST: {
		static chat_post_t p;
		bool sure;
		const uint32_t t = now_is(&sure);
		if (!get_post(&in, &p))
			break;
		p.flags &= CHAT_GONE | CHAT_GUESS;
		// (one from a clock that is days ahead would stand under all that is written after it)
		if (!(sure && p.t > t + DAY) && add(&p, ip))
			changed(true);
		break;
	}
	default: break;
	}
	UNLOCK();
	if (wants && cfg.send)
		cfg.send(want, wants, ip, port);
}

// ---- Kept in a file -----------------------------------------------------------------------------------------------------
#define FILE_MAX (64 + CHAT_KEEP * (1 + 26 + 2 * CHAT_NAME + CHAT_TEXT + 8))
static bool file_path(char *p, size_t n, const char *what)
{
	const int k = cfg.dir ? snprintf(p, n, "%s/%s", cfg.dir, what) : -1;
	return k > 0 && (size_t)k < n;
}

static void save(void)
{
	char p[96], q[96];
	uint8_t *b = malloc(FILE_MAX), *o = b;
	if (!b || !file_path(p, sizeof(p), "chat.bin") || !file_path(q, sizeof(q), "chat.new")) {
		free(b);
		return;
	}
	LOCK();
	memcpy(o, "TCb1", 4);
	o = put(put(put(o + 4, seen_t, 4), seen_id, 8), strlen(name), 1);
	memcpy(o, name, strlen(name));
	o = put(o + strlen(name), (uint64_t)nb, 1);
	for (int i = 0; i < nb; i++)
		o = put_post(o, &B[i].p, B[i].p.flags);
	UNLOCK();
	const size_t n = (size_t)(o - b);
	put(o, inbox_crc32(b, (uint32_t)n), 4);
	FILE *f = fopen(q, "wb");
	bool ok = f && fwrite(b, 1, n + 4, f) == n + 4;
	ok = f && fclose(f) == 0 && ok;
	free(b);
	if (!ok) {
		if (f)
			remove(q);		// no room for it: the last one stays
		return;
	}
	remove(p);				// (on a FAT card nothing takes another's place by itself)
	rename(q, p);
}

static bool load(const char *what)
{
	char p[96];
	struct stat st;
	uint8_t *b = NULL;
	bool ok = false;
	if (!file_path(p, sizeof(p), what) || stat(p, &st) != 0 || st.st_size < 22 || st.st_size > FILE_MAX)
		return false;
	const size_t n = (size_t)st.st_size;
	FILE *f = fopen(p, "rb");
	b = f ? malloc(n) : NULL;
	if (b && fread(b, 1, n, f) == n && !memcmp(b, "TCb1", 4)) {
		in_t c = { b + n - 4, 4, false }, i = { b + 4, n - 8, false };
		if (get(&c, 4) == inbox_crc32(b, (uint32_t)(n - 4))) {
			seen_t = (uint32_t)get(&i, 4);
			seen_id = get(&i, 8);
			get_text(&i, (size_t)get(&i, 1), name, CHAT_NAME, false);
			static chat_post_t q;
			for (int k = (int)get(&i, 1); k > 0 && !i.bad; k--)
				if (get_post(&i, &q))
					add(&q, 0);
			ok = true;
		}
	}
	free(b);
	if (f)
		fclose(f);
	return ok;
}

static void look_for_photos(void)
{
	for (int i = 0; i < nb; i++) {		// (each by itself: a card takes a while)
		char p[200];
		struct stat st;
		LOCK();
		const uint64_t id = i < nb && B[i].p.bytes ? B[i].p.id : 0;
		const uint32_t bytes = id ? B[i].p.bytes : 0;
		UNLOCK();
		if (!id || !cfg.photo)
			continue;
		const bool is = cfg.photo(id, p, sizeof(p)) && stat(p, &st) == 0 && (uint32_t)st.st_size == bytes;
		LOCK();
		const int k = find(id);
		if (k >= 0 && B[k].here != is) {
			B[k].here = is;
			B[k].rest_s = 0;
			serial++;
		}
		UNLOCK();
	}
	LOCK();
	make_room();
	UNLOCK();
}

static volatile bool card_moved;
void chat_card(int photos)
{
	room = photos;
	card_moved = true;
}

void chat_start(const chat_cfg_t *c)
{
#ifdef ESP_PLATFORM
	if (!mx)
		mx = xSemaphoreCreateMutex();
#endif
	cfg = *c;
	for (int i = 0; i < 6; i++)
		me[i] = (uint8_t)hw_rand();
	nb = nq = ngone = 0;
	name[0] = 0;
	seen_t = 0;
	seen_id = 0;
	on = other_clock = dirty = false;
	memset(T, 0, sizeof(T));
	serial++;
	if (!load("chat.bin"))
		load("chat.new");		// (it was written, and the power went before it had its name)
	card_moved = true;
}

// ---- The network's turn ---------------------------------------------------------------------------------------------------
void chat_net(bool now)
{
	LOCK();
	if (on != now) {
		on = now;
		serial++;
		nq = 0;
		memset(T, 0, sizeof(T));
		hello_at = hw_ms() + (now ? 200u + hw_rand() % 600u : 0);
	}
	UNLOCK();
}
bool chat_on(void) { return on; }

uint32_t chat_step(void)
{
	static uint8_t b[CHAT_PACKET];		// (this task's alone)
	uint32_t wait = 1000;
	uint64_t go[sizeof(gone) / sizeof(gone[0])];
	LOCK();
	const int ngo = ngone;
	memcpy(go, gone, sizeof(go));
	ngone = 0;
	UNLOCK();
	for (int i = 0; i < ngo; i++) {
		char p[200];
		if (cfg.photo && cfg.photo(go[i], p, sizeof(p)))
			remove(p);
	}
	if (card_moved) {
		card_moved = false;
		look_for_photos();
	}
	LOCK();
	const bool write = dirty && hw_ms() - dirty_ms > 500u;
	if (write)
		dirty = false;
	if (on && (int32_t)(hw_ms() - hello_at) >= 0) {
		hello_at = hw_ms() + HELLO_MS / 10u * 9u + hw_rand() % (HELLO_MS / 5u);
		later(0, HELLO, 0, 0, 0);
	}
	UNLOCK();
	if (write)
		save();
	for (;;) {				// what is due, in the order it was to go
		LOCK();
		int k = -1;
		const uint32_t now = hw_ms();
		for (int i = 0; i < nq; i++)
			if ((int32_t)(now - Q[i].at) >= 0 && (k < 0 || (int32_t)(Q[i].at - Q[k].at) < 0))
				k = i;
		if (k < 0) {
			for (int i = 0; i < nq; i++)
				if (Q[i].at - now < wait)
					wait = Q[i].at - now;
			if (on && hello_at - now < wait)
				wait = hello_at - now;
			if (dirty && wait > 501u)
				wait = 501;
			UNLOCK();
			return wait;
		}
		const typeof(Q[0]) q = Q[k];
		memmove(&Q[k], &Q[k + 1], sizeof(Q[0]) * (size_t)(nq - k - 1));
		nq--;
		const size_t n = on ? make(b, q.what, q.id) : 0;
		UNLOCK();
		if (n && cfg.send)
			cfg.send(b, n, q.ip, q.port);
	}
}

// ---- Photos -----------------------------------------------------------------------------------------------------------
bool chat_photo_path(uint64_t id, char *path, size_t n)
{
	LOCK();
	const int i = find(id);
	const bool is = i >= 0 && B[i].here;
	UNLOCK();
	return is && cfg.photo && cfg.photo(id, path, n);
}

bool chat_photo_here(uint64_t id)
{
	LOCK();
	const int i = find(id);
	const bool is = i >= 0 && B[i].here;
	UNLOCK();
	return is;
}

bool chat_ask(chat_ask_t *a)
{
	char p[200];
	bool found = false;
	const uint32_t now = hw_ms();
	if (!on || !cfg.photo || !cfg.photo(0, p, sizeof(p)))	// (there is nowhere to keep one)
		return false;
	LOCK();
	for (int i = nb - 1; i >= 0 && !found; i--) {
		if (!B[i].p.bytes || B[i].here || (B[i].rest_s && (int32_t)(now - B[i].ask_ms) < 0) || newer_photos(i) >= room)
			continue;
		a->id = B[i].p.id;
		a->bytes = B[i].p.bytes;
		a->n = 0;
		if (B[i].from)
			a->ip[a->n++] = B[i].from;
		for (int k = 0; k < THERE && a->n < CHAT_ASK; k++)
			if (T[k].ip && T[k].ip != B[i].from && now - T[k].ms < CHAT_HERE_MS)
				a->ip[a->n++] = T[k].ip;
		if (a->n) {
			found = true;
		} else {
			B[i].rest_s = 2;		// (nobody is here to ask)
			B[i].ask_ms = now + 2000u;
		}
	}
	UNLOCK();
	return found;
}

bool chat_got(uint64_t id, const uint8_t *d, uint32_t n)
{
	char p[200];
	LOCK();
	int i = find(id);
	const bool it = d && i >= 0 && B[i].p.bytes == n && n > 2 && d[0] == 0xFF && d[1] == 0xD8;
	const uint32_t crc = i >= 0 ? B[i].p.crc : 0;
	UNLOCK();
	bool ok = it && inbox_crc32(d, n) == crc && cfg.photo && cfg.photo(id, p, sizeof(p));
	if (ok) {
		FILE *f = fopen(p, "wb");
		ok = f && fwrite(d, 1, n, f) == n;
		ok = f && fclose(f) == 0 && ok;
		if (f && !ok)
			remove(p);		// a full card: no half of one is left
	}
	LOCK();
	i = find(id);
	if (i >= 0 && ok) {
		B[i].here = true;
		B[i].rest_s = 0;
		make_room();
		serial++;
	} else if (i >= 0) {			// asked for again after 1, 2, 4 .. seconds, and then each minute
		B[i].rest_s = B[i].rest_s ? B[i].rest_s < 32 ? (uint16_t)(B[i].rest_s * 2) : 60 : 1;
		B[i].ask_ms = hw_ms() + B[i].rest_s * 1000u;
	}
	UNLOCK();
	if (ok && i < 0)
		remove(p);			// (its message went meanwhile)
	return ok;
}

// ---- The screens' side ------------------------------------------------------------------------------------------------------
uint32_t chat_serial(void) { return serial; }

int chat_count(void)
{
	int c = 0;
	LOCK();
	for (int i = 0; i < nb; i++)
		c += up(&B[i]);
	UNLOCK();
	return c;
}

bool chat_get(int n, chat_post_t *p)
{
	bool ok = false;
	LOCK();
	for (int i = 0; i < nb && !ok; i++)
		if (up(&B[i]) && n-- == 0) {
			*p = B[i].p;
			ok = true;
		}
	UNLOCK();
	return ok;
}

int chat_unread(void)
{
	int c = 0;
	LOCK();
	for (int i = 0; i < nb; i++)
		c += unseen(&B[i]);
	UNLOCK();
	return c;
}

bool chat_newest(chat_post_t *p)
{
	bool ok = false;
	LOCK();
	for (int i = nb - 1; i >= 0 && !ok; i--)
		if (unseen(&B[i])) {
			*p = B[i].p;
			ok = true;
		}
	UNLOCK();
	return ok;
}

void chat_read(void)
{
	LOCK();
	int i = nb - 1;
	while (i >= 0 && !up(&B[i]))
		i--;
	if (i >= 0 && (B[i].p.t > seen_t || (B[i].p.t == seen_t && B[i].p.id > seen_id))) {
		seen_t = B[i].p.t;
		seen_id = B[i].p.id;
		changed(false);
	}
	UNLOCK();
}

bool chat_look(void)
{
	LOCK();
	hello_in(0);
	for (int i = 0; i < nb; i++)
		B[i].rest_s = 0;
	const bool is = on;
	UNLOCK();
	return is;
}

bool chat_name(char *b, size_t n)
{
	LOCK();
	snprintf(b, n, "%s", name);
	UNLOCK();
	return b[0] != 0;
}

void chat_set_name(const char *s)
{
	char b[128], c[128];
	snprintf(b, sizeof(b), "%s", s);
	chat_clean(c, b, CHAT_NAME, false);
	LOCK();
	if (strcmp(name, c)) {
		memcpy(name, c, strlen(c) + 1);
		changed(false);
	}
	UNLOCK();
}

uint64_t chat_post(const char *text, const uint8_t *jpg, uint32_t n, uint16_t w, uint16_t h)
{
	chat_post_t *p = calloc(1, sizeof(*p));		// (the screens' task posts, and the one that packs photos)
	char *b = malloc(1024), path[200];
	uint64_t id = 0;
	bool sure;
	if (!p || !b || n > CHAT_PHOTO)
		goto out;
	snprintf(b, 1024, "%s", text);
	chat_clean(b, b, CHAT_TEXT, true);
	memcpy(p->text, b, strlen(b) + 1);
	if (!p->text[0] && !jpg)
		goto out;
	while (!id)
		id = (uint64_t)hw_rand() << 32 | hw_rand();
	if (jpg) {
		FILE *f = cfg.photo && cfg.photo(id, path, sizeof(path)) ? fopen(path, "wb") : NULL;
		bool ok = f && fwrite(jpg, 1, n, f) == n;
		ok = f && fclose(f) == 0 && ok;
		if (!ok) {
			if (f)
				remove(path);
			id = 0;
			goto out;
		}
		p->bytes = n;
		p->w = w;
		p->h = h;
		p->crc = inbox_crc32(jpg, n);
	}
	LOCK();
	const uint32_t now = now_is(&sure);
	uint32_t newest = 0;
	for (int i = 0; i < nb; i++)
		if (B[i].p.t > newest && (!sure || B[i].p.t < now + DAY))
			newest = B[i].p.t;
	p->id = id;
	p->t = now > newest ? now : newest + 1;	// under all that is there, whatever this device's clock says
	p->flags = CHAT_MINE | (sure ? 0 : CHAT_GUESS);
	p->kind = cfg.kind;
	snprintf(p->who, sizeof(p->who), "%s", name);
	add(p, 0);
	const int i = find(id);
	if (i >= 0)
		B[i].here = jpg != NULL;
	make_room();
	changed(true);
	for (int k = 0; k < 3; k++)
		later(again_ms[k], POST, id, 0, 0);
	UNLOCK();
out:
	free(p);
	free(b);
	return id;
}

bool chat_down(uint64_t id)
{
	LOCK();
	const int i = find(id);
	const bool ok = i >= 0 && up(&B[i]) && (B[i].p.flags & CHAT_MINE);
	if (ok) {
		photo_goes(&B[i]);
		B[i].p.flags |= CHAT_GONE;
		B[i].p.text[0] = 0;
		B[i].p.bytes = 0;
		changed(true);
		for (int k = 0; k < 3; k++)
			later(again_ms[k], POST, id, 0, 0);
	}
	UNLOCK();
	return ok;
}

int chat_there(chat_there_t *t, int max)
{
	static const uint8_t order[CHAT_KINDS] = { CHAT_PI, CHAT_TABLET, CHAT_P4, CHAT_TDECK, CHAT_TBEAM, CHAT_OTHER };
	int n = 0;
	const uint32_t now = hw_ms();
	LOCK();
	for (int k = 0; k < CHAT_KINDS; k++)
		for (int i = 0; i < THERE && n < max; i++) {
			if (!T[i].ip || now - T[i].ms >= CHAT_HERE_MS || (T[i].kind < CHAT_KINDS ? T[i].kind : CHAT_OTHER) != order[k])
				continue;
			t[n].kind = order[k];
			t[n].same = T[i].same;
			snprintf(t[n].name, sizeof(t[n].name), "%s", T[i].name);
			n++;
		}
	UNLOCK();
	return n;
}

uint64_t chat_digest(void)
{
	LOCK();
	const uint64_t d = digest();
	UNLOCK();
	return d;
}
