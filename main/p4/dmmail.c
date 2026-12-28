// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: mail over the radio (dmmail.h), all but its pages: how it is set up; the emails, each a file of its own in the P4's
// own flash (mail/<number>.m1: the email as it goes on the air, and before it where what was attached is kept) with a list of them;
// the one that is being written; and the check-in, whose frames go as packets (dmpkt.c), as DMR data or over the 70 cm link
// (dmdata.c). Files are read and written by the task that writes the photos; the check-in itself runs on the cable's
#include "dmmail.h"
#include "ddbox.h"
#include "dmrdata.h"
#include "linkdata.h"
#include "picture.h"
#include "webp.h"
#include "../inbox.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define CFG_VERSION	1
#define MAIL_HZ		144650000u	// New Zealand's packet and data channel on 2 m
#define NEAR_HZ		2500u		// the radio is on a channel when it is this near to it
#define START_MS	12000u		// the radio's data mode has come on within this, or it won't
#define KEEP_FILE	"dm32mail"
#define DRAFT_FILE	"dm32draft"
#define INDEX_MOST	(96 * 1024)
#define DRAFT_MOST	(64 * 1024)
#define FILE_MOST	(MF_EMAIL + 1024)
#define READ_MOST	(256 * 1024)	// a file that is packed for the air
#define OPEN_MOST	(2 * 1024 * 1024)	// ... and one that comes out of a packed one
#define SETTLE_MS	1500u
const uint16_t mail_sizes[MZ_N] = { 2600, 4200, 6000 };

static mail_cfg_t cfg;
static bool started;
static volatile bool moved;		// a page shows something that has changed
static EXT_BSS ml_t M;			// (under the lock, as what follows)
static char call[12];			// the radio's own callsign, with its number, as it was last known

// ---- The emails -----------------------------------------------------------------------------------------------------
static EXT_BSS mail_t mm[MAILS];	// the oldest first
static int nmm;
static uint32_t next_id = 1, serial, waits_utc, last_utc;
static EXT_BSS ml_wait_t waits[ML_WAITING];
static int nwaits, nheld;
static struct { int n; char who[ML_WHO], subject[80]; } news;	// what has come since it was last said
static EXT_BSS struct { bool on, loaded; uint32_t ms; int n; ml_out_t out[ML_OUT]; } ask;	// a check-in that is to begin
typedef struct { uint16_t num; uint32_t crc, n; uint8_t *b; char who[ML_WHO], subject[ML_SUBJECT]; } came_t;
static EXT_BSS came_t came[ML_EMAILS];		// whole, and to be written
static int ncame;
static volatile bool save_due, sweep_due, draft_due, open_due, send_due;

static void changed(void)
{
	serial++;
	moved = true;
}
static mail_t *get(uint32_t id)
{
	for (int i = 0; i < nmm; i++)
		if (mm[i].id == id)
			return &mm[i];
	return NULL;
}
static void take_out(int i)
{
	memmove(&mm[i], &mm[i + 1], sizeof(mm[0]) * (size_t)(nmm - i - 1));
	nmm--;
	sweep_due = true;
	changed();
}
static mail_t *add(int box, uint32_t id)	// one more, in its box: where that is full the oldest goes, one that has been read first
{
	const int most = box == MB_IN ? MAIL_IN : box == MB_OUT ? MAIL_OUT : MAIL_SENT;
	int n = 0, old = -1;
	for (int i = 0; i < nmm; i++)
		if (mm[i].box == box) {
			n++;
			if (old < 0 || (!mm[old].read && mm[i].read))
				old = i;
		}
	if (n >= most && box == MB_OUT)
		return NULL;
	if (n >= most)
		take_out(old);
	if (nmm == MAILS)
		return NULL;
	mail_t *m = &mm[nmm++];
	memset(m, 0, sizeof(*m));
	m->id = id;
	m->box = (uint8_t)box;
	changed();
	return m;
}

int mail_count(int box, int *unread)
{
	int n = 0, u = 0;
	app_lock();
	for (int i = 0; i < nmm; i++)
		if (mm[i].box == box) {
			n++;
			u += !mm[i].read;
		}
	app_unlock();
	if (unread)
		*unread = u;
	return n;
}
bool mail_at(int box, int at, mail_t *m)
{
	bool ok = false;
	app_lock();
	for (int i = nmm - 1; i >= 0 && !ok; i--)
		if (mm[i].box == box && !at--) {
			*m = mm[i];
			ok = true;
		}
	app_unlock();
	return ok;
}
bool mail_get(uint32_t id, mail_t *m)
{
	app_lock();
	const mail_t *in = get(id);
	if (in)
		*m = *in;
	app_unlock();
	return in != NULL;
}
void mail_read(uint32_t id)
{
	app_lock();
	mail_t *m = get(id);
	if (m && !m->read) {
		m->read = true;
		changed();
	}
	app_unlock();
}
void mail_delete(uint32_t id)
{
	app_lock();
	for (int i = 0; i < nmm; i++)
		if (mm[i].id == id) {
			take_out(i);
			break;
		}
	app_unlock();
}
uint32_t mail_serial(void) { return serial; }
int mail_new(void)
{
	int u = 0;
	(void)mail_count(MB_IN, &u);
	return u;
}

int mail_waits(ml_wait_t *w, int max, int *held, uint32_t *utc)
{
	app_lock();
	const int n = nwaits < max ? nwaits : max;
	memcpy(w, waits, sizeof(*w) * (size_t)n);
	*held = nheld;
	*utc = waits_utc;
	app_unlock();
	return n;
}
static bool among(const uint16_t *a, int n, uint16_t num)
{
	for (int i = 0; i < n; i++)
		if (a[i] == num)
			return true;
	return false;
}
bool mail_wanted(uint16_t num)
{
	app_lock();
	const bool r = among(M.ask.want, M.ask.nwant, num);
	app_unlock();
	return r;
}
void mail_want(uint16_t num, bool first)
{
	app_lock();
	ml_ask_t *a = &M.ask;
	int n = 0;
	for (int i = 0; i < a->nwant; i++)
		if (a->want[i] != num)
			a->want[n++] = a->want[i];
	if (first && n == ML_WANT)
		memmove(a->want, a->want + 1, sizeof(a->want[0]) * (size_t)--n);
	if (first)
		a->want[n++] = num;
	a->nwant = (uint8_t)n;
	changed();
	app_unlock();
}
bool mail_rest_asked(uint16_t num)
{
	app_lock();
	const bool r = among(M.ask.rest, M.ask.nrest, num);
	app_unlock();
	return r;
}
void mail_rest(uint16_t num)
{
	app_lock();
	ml_ask_t *a = &M.ask;
	if (!among(a->rest, a->nrest, num)) {
		if (a->nrest == ML_REST)
			memmove(a->rest, a->rest + 1, sizeof(a->rest[0]) * (size_t)--a->nrest);
		a->rest[a->nrest++] = num;
		changed();
	}
	app_unlock();
}
int mail_book(char list[][MF_ADDRESS], int max)
{
	int n = 0;
	app_lock();
	for (int i = nmm - 1; i >= 0 && n < max; i--) {
		bool had = !strchr(mm[i].who, '@');
		for (int k = 0; k < n; k++)
			had |= !strcmp(list[k], mm[i].who);
		if (!had)
			memcpy(list[n++], mm[i].who, MF_ADDRESS);
	}
	app_unlock();
	return n;
}

// ---- Kept over a restart: the list; and a file for each email ---------------------------------------------------------
typedef struct { uint8_t *b; int n, max; bool bad; } pen_t;	// it writes, or (max: how much there is) it reads
static void put(pen_t *p, const void *v, int n)
{
	if (p->n + n > p->max) {
		p->bad = true;
		return;
	}
	memcpy(p->b + p->n, v, (size_t)n);
	p->n += n;
}
static void put32(pen_t *p, uint32_t v) { put(p, &v, 4); }
static void put_text(pen_t *p, const char *t)
{
	const uint8_t k = (uint8_t)strnlen(t, 255);
	put(p, &k, 1);
	put(p, t, k);
}
static void take(pen_t *p, void *v, int n)
{
	if (p->n + n > p->max) {
		p->bad = true;
		memset(v, 0, (size_t)n);
		return;
	}
	memcpy(v, p->b + p->n, (size_t)n);
	p->n += n;
}
static uint32_t take32(pen_t *p)
{
	uint32_t v;
	take(p, &v, 4);
	return v;
}
static void take_text(pen_t *p, char *t, int max)
{
	uint8_t k;
	char b[256];
	take(p, &k, 1);
	take(p, b, k);
	b[k] = 0;
	snprintf(t, (size_t)max, "%s", b);
}
static uint32_t sum(const uint8_t *b, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

#define MAGIC "TPL1"
static int pack_all(uint8_t *b, int max)	// (with the lock held)
{
	pen_t p = { b, 0, max, false };
	put(&p, MAGIC, 4);
	put32(&p, next_id);
	put32(&p, waits_utc);
	put32(&p, last_utc);
	const uint8_t k[8] = { M.ask.nwant, M.ask.nrest, M.ask.ngot, M.ask.by_relay, (uint8_t)nwaits, M.last.state, M.last.role, 0 };
	put(&p, k, 8);
	put32(&p, (uint32_t)nheld);
	put(&p, M.ask.want, 2 * M.ask.nwant);
	put(&p, M.ask.rest, 2 * M.ask.nrest);
	for (int i = 0; i < M.ask.ngot; i++) {
		put(&p, &M.ask.got[i].num, 2);
		put32(&p, M.ask.got[i].crc);
	}
	const uint8_t l[4] = { M.last.sent, M.last.to_send, M.last.came, M.last.to_come };
	put(&p, l, 4);
	put32(&p, M.last.tx_ms);
	put32(&p, M.last.passed);
	put_text(&p, M.last.peer);
	put_text(&p, M.last.via);
	put_text(&p, M.last.why);
	for (int i = 0; i < nwaits; i++) {
		const ml_wait_t *w = &waits[i];
		put(&p, &w->num, 2);
		put(&p, &w->air_s, 2);
		put32(&p, w->bytes);
		put(&p, (const uint8_t[2]){ w->photo, w->file }, 2);
		put_text(&p, w->from);
		put_text(&p, w->subject);
	}
	put32(&p, (uint32_t)nmm);
	for (int i = 0; i < nmm; i++) {
		const mail_t *m = &mm[i];
		put32(&p, m->id);
		put32(&p, m->utc);
		put32(&p, m->crc);
		put32(&p, m->bytes);
		put32(&p, m->more);
		put(&p, &m->num, 2);
		put(&p, (const uint8_t[6]){ m->box, m->state, m->others, m->read, m->photo, m->file }, 6);
		put_text(&p, m->who);
		put_text(&p, m->name);
		put_text(&p, m->subject);
		put_text(&p, m->why);
	}
	put32(&p, sum(b, p.n));
	return p.bad ? 0 : p.n;
}
static bool open_all(uint8_t *b, int n)	// (before anybody else is there)
{
	uint32_t s = 0;
	char magic[4];
	uint8_t k[8], l[4], f[6];
	if (n < 40)
		return false;
	memcpy(&s, b + n - 4, 4);
	if (s != sum(b, n - 4))
		return false;
	pen_t p = { b, 0, n - 4, false };
	take(&p, magic, 4);
	if (memcmp(magic, MAGIC, 4))
		return false;
	next_id = take32(&p);
	waits_utc = take32(&p);
	last_utc = take32(&p);
	take(&p, k, 8);
	nheld = (int)take32(&p);
	if (k[0] > ML_WANT || k[1] > ML_REST || k[2] > ML_EMAILS || k[4] > ML_WAITING)
		return false;
	M.ask.nwant = k[0];
	M.ask.nrest = k[1];
	M.ask.ngot = k[2];
	M.ask.by_relay = k[3] == 1;
	nwaits = k[4];
	M.last.state = k[5];
	M.last.role = k[6];
	take(&p, M.ask.want, 2 * k[0]);
	take(&p, M.ask.rest, 2 * k[1]);
	for (int i = 0; i < k[2]; i++) {
		take(&p, &M.ask.got[i].num, 2);
		M.ask.got[i].crc = take32(&p);
	}
	take(&p, l, 4);
	M.last.sent = l[0];
	M.last.to_send = l[1];
	M.last.came = l[2];
	M.last.to_come = l[3];
	M.last.tx_ms = take32(&p);
	M.last.passed = (uint16_t)take32(&p);
	take_text(&p, M.last.peer, sizeof(M.last.peer));
	take_text(&p, M.last.via, sizeof(M.last.via));
	take_text(&p, M.last.why, sizeof(M.last.why));
	for (int i = 0; i < nwaits; i++) {
		ml_wait_t *w = &waits[i];
		take(&p, &w->num, 2);
		take(&p, &w->air_s, 2);
		w->bytes = take32(&p);
		take(&p, l, 2);
		w->photo = l[0] == 1;
		w->file = l[1] == 1;
		take_text(&p, w->from, sizeof(w->from));
		take_text(&p, w->subject, sizeof(w->subject));
	}
	const uint32_t c = take32(&p);
	for (nmm = 0; nmm < (int)c && nmm < MAILS && !p.bad; nmm++) {
		mail_t *m = &mm[nmm];
		m->id = take32(&p);
		m->utc = take32(&p);
		m->crc = take32(&p);
		m->bytes = take32(&p);
		m->more = take32(&p);
		take(&p, &m->num, 2);
		take(&p, f, 6);
		m->box = f[0];
		m->state = f[1];
		m->others = f[2];
		m->read = f[3] == 1;
		m->photo = f[4] == 1;
		m->file = f[5] == 1;
		take_text(&p, m->who, sizeof(m->who));
		take_text(&p, m->name, sizeof(m->name));
		take_text(&p, m->subject, sizeof(m->subject));
		take_text(&p, m->why, sizeof(m->why));
		if (m->id >= next_id)
			next_id = m->id + 1;
	}
	return !p.bad;
}

static bool path_of(uint32_t id, char *p, size_t n)
{
	const char *r = hw_flash_root();
	return r && snprintf(p, n, "%s/mail/%lu.m1", r, (unsigned long)id) < (int)n;
}
static uint8_t *read_all(const char *path, int most, int *n)	// *n -1: it is too big
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	*n = 0;
	if (f && fseek(f, 0, SEEK_END) == 0) {
		const long k = ftell(f);
		if (k > most) {
			*n = -1;
		} else if (k > 0 && (b = malloc((size_t)k)) != NULL) {
			rewind(f);
			*n = (int)fread(b, 1, (size_t)k, f);
			if (*n != k) {
				free(b);
				b = NULL;
				*n = 0;
			}
		}
	}
	if (f)
		fclose(f);
	return b;
}

#define FILE_MAGIC "TPM1"
// An email: which box it is for, its number on the air, where what came with it is; and itself. The list can be made again from these
static bool file_write(uint32_t id, int box, uint16_t num, const char kept[][64], int nkept, const uint8_t *b, uint32_t n)
{
	char path[128];
	uint8_t head[8 + MF_ATTS * 65];
	pen_t p = { head, 0, sizeof(head), false };
	put(&p, FILE_MAGIC, 4);
	put(&p, (const uint8_t[2]){ (uint8_t)nkept, (uint8_t)box }, 2);
	put(&p, &num, 2);
	for (int i = 0; i < nkept; i++)
		put_text(&p, kept[i]);
	const char *r = hw_flash_root();
	if (!r || !path_of(id, path, sizeof(path)))
		return false;
	char dir[96];
	snprintf(dir, sizeof(dir), "%s/mail", r);
	mkdir(dir, 0775);
	FILE *f = fopen(path, "wb");
	bool ok = f && fwrite(head, 1, (size_t)p.n, f) == (size_t)p.n && fwrite(b, 1, n, f) == n;
	if (f)
		ok = fclose(f) == 0 && ok;
	if (f && !ok)
		remove(path);
	return ok;
}
static uint8_t *file_read(uint32_t id, int *box, uint16_t *num, char kept[][64], uint32_t *n)	// ... from malloc
{
	char path[128];
	int all = 0;
	uint8_t *b = path_of(id, path, sizeof(path)) ? read_all(path, FILE_MOST, &all) : NULL;
	pen_t p = { b, 0, all, false };
	char magic[4];
	uint8_t k[2];
	uint16_t no;
	*n = 0;
	if (!b)
		return NULL;
	take(&p, magic, 4);
	take(&p, k, 2);
	take(&p, &no, 2);
	if (box)
		*box = k[1];
	if (num)
		*num = no;
	for (int i = 0; i < k[0] && k[0] <= MF_ATTS; i++) {
		char t[64];
		take_text(&p, t, sizeof(t));
		if (kept)
			memcpy(kept[i], t, sizeof(t));
	}
	if (p.bad || memcmp(magic, FILE_MAGIC, 4) || k[0] > MF_ATTS || !k[1] || k[1] > MB_OUT || p.n >= all) {
		free(b);
		return NULL;
	}
	*n = (uint32_t)(all - p.n);
	memmove(b, b + p.n, *n);
	return b;
}

// ---- What the check-in asks for and brings: with the lock held --------------------------------------------------------
static uint32_t air_dmr(int n) { return (3u + (uint32_t)((28 + 17 + n + 4 + 11) / 12)) * 60u; }	// (an unconfirmed datagram at the slower rate)
static uint32_t air_link(int n) { return lk_air_ms(n, true); }
static int way_now(void) { return cfg.role == MLR_RELAY ? ML_FM : cfg.way; }

// Its frames, where they don't go as packets: until the radio has room for the next
static EXT_BSS struct { uint16_t n; uint8_t b[ML_FRAME]; } q[ML_PLAN];
static int q_at, q_n, with_radio;	// with_radio: datagrams of ours that it has, and hasn't said the end of
static bool posted;			// the link's engine has the first of them

static uint32_t io_ms(void *c) { (void)c; return hw_ms(); }
static uint32_t io_rnd(void *c) { (void)c; return hw_rand(); }
static bool io_send(void *c, const uint8_t *f, int n)
{
	(void)c;
	if (way_now() == ML_FM)
		return dm32_pkt_send(f, n, DMK_MAIL);
	if (q_n == ML_PLAN || n > ML_FRAME)
		return false;
	const int at = (q_at + q_n) % ML_PLAN;
	memcpy(q[at].b, f, (size_t)n);
	q[at].n = (uint16_t)n;
	q_n++;
	return true;
}
static void io_drop(void *c)
{
	(void)c;
	dm32_pkt_drop(DMK_MAIL);
	q_n = 0;
	if (posted)
		dm_data_unpost();
	posted = false;
}
static bool io_have(void *c, uint16_t num, uint32_t crc)
{
	(void)c;
	for (int i = 0; i < nmm; i++)
		if (mm[i].box == MB_IN && mm[i].num == num && mm[i].crc == crc)
			return true;
	return false;
}
static void io_came(void *c, const ml_in_t *in)
{
	(void)c;
	came_t *k = ncame < ML_EMAILS ? &came[ncame] : NULL;
	uint8_t *b = k ? malloc(in->n) : NULL;
	if (!b) {
		ml_kept(&M, in->num, in->crc, false);
		return;
	}
	memcpy(b, in->b, in->n);
	*k = (came_t){ .num = in->num, .crc = in->crc, .n = in->n, .b = b };
	memcpy(k->who, in->who, sizeof(k->who));
	memcpy(k->subject, in->subject, sizeof(k->subject));
	ncame++;
	photo_poke();
}
static void io_at_home(void *c, uint32_t row, uint16_t num)
{
	(void)c;
	mail_t *m = get(row);
	if (!m || m->box != MB_OUT)
		return;
	mail_t t = *m;				// (from its box to the other: where the newest are)
	take_out((int)(m - mm));
	m = add(MB_SENT, t.id);
	if (m) {
		t.box = MB_SENT;
		t.state = MS_AT_HOME;
		t.num = num;
		*m = t;
	}
}
static void io_waits(void *c, const ml_wait_t *w, int n, int held)
{
	(void)c;
	memcpy(waits, w, sizeof(*w) * (size_t)n);
	nwaits = n;
	nheld = held;
	waits_utc = app_time();
	ml_ask_t *a = &M.ask;			// (what isn't there any more can't come first)
	int k = 0;
	for (int i = 0; i < a->nwant; i++) {
		bool there = false;
		for (int j = 0; j < n; j++)
			there |= w[j].num == a->want[i];
		for (int j = 0; j < M.nin; j++)
			there |= M.in[j].num == a->want[i];
		if (there)
			a->want[k++] = a->want[i];
	}
	a->nwant = (uint8_t)k;
	changed();
}
static void io_result(void *c, uint16_t num, bool ok, const char *why)
{
	(void)c;
	for (int i = nmm - 1; i >= 0; i--)
		if (mm[i].box == MB_SENT && mm[i].num == num) {
			mm[i].state = ok ? MS_MAILED : MS_FAILED;
			snprintf(mm[i].why, sizeof(mm[i].why), "%s", why);
			changed();
			return;
		}
}
static void io_over(void *c, const ml_state_t *s)
{
	(void)c;
	(void)s;
	last_utc = app_time();
	changed();
}
static void io_moved(void *c) { (void)c; moved = true; }

static void refuse(const char *why)	// a check-in that was asked for doesn't begin
{
	for (int i = 0; i < ask.n; i++)
		free((void *)ask.out[i].b);
	ask.n = 0;
	ask.on = false;
	if (!why)
		return;
	memset(&M.last, 0, sizeof(M.last));
	M.last.state = MLS_FAILED;
	M.last.role = MLR_FIELD;
	snprintf(M.last.why, sizeof(M.last.why), "%s", why);
	last_utc = app_time();
	changed();
}

// ---- The radio, whichever way mail goes -------------------------------------------------------------------------------
static bool there[3];			// its data mode is on, on a channel where mail goes

static bool setup(ml_setup_t *s)	// from the settings and the radio's callsign. False: something is missing
{
	ax25_addr_t a;
	memset(s, 0, sizeof(*s));
	if (cfg.role == MLR_OFF || !call[0] || !ax25_addr_parse(call, strlen(call), &a) || !ax25_addr_parse(cfg.home, strlen(cfg.home), &s->home))
		return false;
	s->role = cfg.role;
	s->way = (uint8_t)way_now();
	s->through = cfg.role == MLR_FIELD && s->way == ML_FM ? cfg.through : MLT_OFF;
	s->me = a;
	s->me.ssid = cfg.role == MLR_RELAY ? cfg.relay_ssid : cfg.ssid;
	s->me.h = false;
	if (cfg.role == MLR_RELAY) {
		s->relay = s->me;
		if (!ax25_addr_parse(cfg.field, strlen(cfg.field), &s->field)) {
			s->field = s->me;
			s->field.ssid = 7;
		}
	} else {
		s->field = s->me;
		if (s->through && !ax25_addr_parse(cfg.relay, strlen(cfg.relay), &s->relay))
			return false;
	}
	s->frame_ms = s->way == ML_70CM ? 7000 : 2600;
	s->air = s->way == ML_70CM ? air_link : s->way == ML_DMR ? air_dmr : mf_frame_ms;
	return true;
}
static bool alike(const ax25_addr_t *a, const ax25_addr_t *b) { return !strcmp(a->call, b->call) && a->ssid == b->ssid; }
static const char *missing(void)	// (with the lock held)
{
	ml_setup_t s;
	if (cfg.role == MLR_OFF)
		return "Mail isn't set up yet";
	if (!cfg.home[0])
		return "Say what your home station's callsign is first";
	if (!call[0])
		return "The radio has no callsign: set it in its Tools > APRS";
	if (cfg.role == MLR_FIELD && way_now() == ML_FM && cfg.through && !cfg.relay[0])
		return "Say what your relay's callsign is first, or turn the relay off";
	if (!setup(&s))
		return "One of the callsigns isn't right";
	if (alike(&s.me, &s.home) || alike(&s.field, &s.home) || (s.relay.call[0] && (alike(&s.relay, &s.home) || alike(&s.relay, &s.field))))
		return s.relay.call[0] ? "The three stations need a number each after the callsign" : "This station and your home station need different numbers after the callsign";
	if (s.relay.call[0] && (strcmp(s.relay.call, s.me.call) || strcmp(s.home.call, s.me.call) || strcmp(s.field.call, s.me.call)))
		return "Through a relay all three need one callsign, each with its own number: a radio sends no frames of another's";
	return NULL;
}
static void settle(void)		// the settings, or the radio's callsign, are others: the engine is told
{
	ml_setup_t s;
	const bool ok = !missing() && setup(&s);
	ml_set(&M, ok ? &s : NULL);
}

static void begin(void)			// everything is there: the check-in begins
{
	const char *why = ml_start(&M, ask.out, ask.n);
	ask.n = 0;				// (they are the engine's now)
	ask.on = false;
	if (why && M.last.state != MLS_FAILED)
		refuse(why);
	moved = true;
}

// How the radio is, each time it has been asked. why: what is wrong with where it is, NULL nothing. quiet: it has nothing of ours
static void radio(int way, bool is_on, bool on_channel, bool quiet, const char *why)
{
	there[way] = is_on && on_channel;
	if (way != way_now())
		return;
	if (is_on)
		ml_channel(&M, on_channel);
	if (!is_on || quiet)
		ml_quiet(&M);
	if (!ask.on)
		return;
	if (is_on && (!on_channel || why))
		refuse(why ? why : "The radio isn't on its channel");
	else if (is_on && ask.loaded)
		begin();
	else if (!is_on && hw_ms() - ask.ms > START_MS)
		refuse(way == ML_FM ? "Packet mode didn't come on in the radio" : way == ML_DMR ? "Data mode didn't come on in the radio" : "The link's data mode didn't come on in the radio");
}

void dm_mail_polled(const dm_pkt_t *p)
{
	char a[20], b[20], t[160];
	const char *why = NULL;
	app_lock();
	if (p->call[0] && strcmp(call, p->call)) {
		snprintf(call, sizeof(call), "%s", p->call);
		settle();
	}
	const uint32_t off = p->rx_hz > cfg.hz ? p->rx_hz - cfg.hz : cfg.hz - p->rx_hz;
	const bool near = off <= NEAR_HZ;
	if (!near) {
		dm_mhz_text(a, sizeof(a), p->rx_hz);
		dm_mhz_text(b, sizeof(b), cfg.hz);
		snprintf(t, sizeof(t), "The radio is on %s: put it on your mail channel, %s", a, b);
		why = t;
	} else if (!p->can_send) {
		why = "This channel can't send packets: that takes FM simplex in the amateur band, with transmit allowed";
	}
	radio(ML_FM, p->on, near, !p->queued && !p->sending && !dm32_pkt_waiting(), why);
	app_unlock();
}
void dm_mail_dmr(const dm_dg_t *d)
{
	char t[160];
	if (!d->can)
		snprintf(t, sizeof(t), "%s: mail over DMR data needs a DMR simplex channel in the amateur band", dm32_dg_why(d->deny));
	app_lock();
	radio(ML_DMR, d->on, d->can, !d->queued && !q_n && !with_radio, d->can ? NULL : t);
	app_unlock();
}
static char link_call[12];		// what the radio calls itself on the link
static const char *link_wrong(void)	// the radios find each other by callsign there: ours for mail has to be the radio's
{
	static char t[ML_WHY];
	char me[PK_CALL];
	if (cfg.role != MLR_FIELD || way_now() != ML_70CM || !M.set || !link_call[0])
		return NULL;
	ax25_addr_format(&M.s.me, false, me);
	if (!strcmp(me, link_call))
		return NULL;
	snprintf(t, sizeof(t), "On the 70 cm link this station has to be its radio's callsign: the radio is %s, and mail's is %s. Give both the same number", link_call, me);
	return t;
}
void dm_mail_link(const dm_lk_t *d)
{
	app_lock();
	snprintf(link_call, sizeof(link_call), "%s", d->call);
	const char *why = link_wrong();
	if (!d->on_channel)
		why = "The radio isn't on the link's channel";
	radio(ML_70CM, d->on, d->on_channel, !d->queued && !q_n, why);
	app_unlock();
}

// ... and what it hears, takes and refuses: with the lock held
void dm_mail_frame(const pk_frame_t *f)
{
	if (way_now() == ML_FM)
		ml_receive(&M, f);
}
void dm_mail_heard(int way, const uint8_t *b, int n)
{
	pk_frame_t f;
	if (way == way_now() && pk_decode(b, n, &f) && pk_is_ui(&f) && ml_is(f.info, f.len))
		ml_receive(&M, &f);
}
void dm_mail_gone(const uint8_t *f, int n, const char *why) { ml_gone(&M, f, n, why); }
void dm_mail_over(int way, const char *why)
{
	there[way] = false;
	if (way != way_now())
		return;
	with_radio = 0;
	if (ask.on && strcmp(why, "packet was turned off"))
		refuse(why);
	ml_failed(&M, why);
	q_n = 0;
	posted = false;
}
void dm_mail_tick(void)
{
	ml_tick(&M);
}
bool dm_mail_wants(int way)
{
	return started && way == way_now() && (ask.on || ml_wants(&M));
}
bool dm_mail_holds(int way) { return started && way == way_now() && (ask.on || ml_busy(&M)); }

// DMR data: the next frame as a datagram to the home station's radio
bool dm_mail_waits(int way) { return started && way == way_now() && q_n > 0; }
bool dm_mail_dgram(dg_out_t *o, uint32_t to)
{
	if (!q_n || way_now() != ML_DMR)
		return false;
	ax25_addr_t a = { 0 };
	(void)ax25_addr_parse(call, strlen(call), &a);
	memset(o, 0, sizeof(*o));
	o->dst = to;
	o->confirmed = false;
	o->ref.what = DGR_MAIL;
	o->n = snprintf((char *)o->b, sizeof(o->b), "%s TP1 E\n", a.call);
	memcpy(o->b + o->n, q[q_at].b, q[q_at].n);
	o->n += q[q_at].n;
	return true;
}
static void next(const char *why)	// the first of them is with the radio, or (why) won't be
{
	static uint8_t f[ML_FRAME];
	const int n = q[q_at].n;
	if (!q_n)
		return;
	memcpy(f, q[q_at].b, (size_t)n);
	q_at = (q_at + 1) % ML_PLAN;
	q_n--;
	ml_gone(&M, f, n, why);
}
void dm_mail_took(const char *why)
{
	with_radio += !why;
	next(why);
}
void dm_mail_ended(bool sent, const char *why)
{
	char t[ML_WHY];
	if (with_radio)
		with_radio--;
	if (sent)
		return;
	snprintf(t, sizeof(t), "The radio didn't send a frame: %s", why);
	ml_failed(&M, t);
}
// The 70 cm link: the next as a message of the link's to the home station
bool dm_mail_post(lk_t *g)
{
	pk_frame_t f;
	char to[PK_CALL];
	if (!q_n || posted || way_now() != ML_70CM || !pk_decode(q[q_at].b, q[q_at].n, &f))
		return false;
	ax25_addr_format(&f.dst, false, to);
	posted = lk_post(g, to, q[q_at].b, q[q_at].n, air_link(q[q_at].n) + ml_air_left(&M));
	return posted;
}
void dm_mail_posted(bool sent, const char *why, uint32_t air)
{
	const uint32_t was = q_n ? air_link(q[q_at].n) : 0;
	posted = false;
	if (air > was)
		ml_more_air(&M, air - was);	// (blocks that were sent again)
	if (sent) {
		next(NULL);
		if (!q_n)
			ml_quiet(&M);		// (the other radio has all of this turn)
	} else {
		ml_failed(&M, why);
	}
}

static int power_use(void)		// (from the cable's task, without the lock)
{
	app_lock();
	const int way = way_now();
	const bool r = started && there[way] && ml_wants(&M);
	app_unlock();
	return !r ? DMP_NONE : way == ML_DMR ? DMP_HERE : DMP_APRS;
}
static void power_keep(const dm_power_hold_t *h) { hw_kv_set("dmpower", h, sizeof(*h)); }
static void power_want(void) { dm32_power_want(cfg.role == MLR_OFF ? MAIL_LEVEL_OWN : cfg.level, way_now() == ML_DMR ? DMP_HERE : DMP_APRS); }

// ---- How it is set up -------------------------------------------------------------------------------------------------
const mail_cfg_t *mail_cfg(void) { return &cfg; }
const char *mail_cfg_set(const mail_cfg_t *c)
{
	const char *why = NULL;
	app_lock();
	if (ask.on || ml_busy(&M))
		why = "A check-in is under way: change it when that is over";
	if (!why) {
		if (c->role != cfg.role) {	// (how the last check-in went, or was passed on, isn't about this one)
			memset(&M.last, 0, sizeof(M.last));
			last_utc = 0;
		}
		cfg = *c;
		cfg.version = CFG_VERSION;
		there[ML_FM] = false;		// (until the radio has been asked again: the channel may be another)
		settle();
		changed();
	}
	app_unlock();
	if (why)
		return why;
	hw_kv_set("dmmail", &cfg, sizeof(cfg));
	power_want();
	return NULL;
}
void mail_me(char out[PK_CALL])
{
	ax25_addr_t a;
	app_lock();
	out[0] = 0;
	if (call[0] && ax25_addr_parse(call, strlen(call), &a)) {
		a.ssid = cfg.role == MLR_RELAY ? cfg.relay_ssid : cfg.ssid;
		ax25_addr_format(&a, false, out);
	}
	app_unlock();
}
const char *mail_missing(void)
{
	app_lock();
	const char *r = missing();
	app_unlock();
	return r;
}
const char *mail_warning(void)
{
	app_lock();
	const char *r = link_wrong();
	app_unlock();
	return r;
}

// ---- The check-in -----------------------------------------------------------------------------------------------------
bool mail_asking(void) { return ask.on; }
void mail_state(ml_state_t *s, uint32_t *utc)
{
	app_lock();
	ml_state(&M, s);
	*utc = last_utc;
	app_unlock();
}
const char *mail_checkin(void)
{
	const dm_view_t *v = dm_now();
	const char *why = cfg.role != MLR_FIELD ? "Only the field station checks in" : v->state != DM_READY ? "There is no DM-32 on the cable" : mail_missing();
	const int way = way_now();
	if (!why && way == ML_FM)
		why = !v->pkt.built ? "The radio's firmware has no packet radio: update Tropo on it" : v->pkt.kiss ? "The radio's host port is set to KISS: packet can't come on" : NULL;
	else if (!why)
		why = dm_data_cant_mail(way == ML_DMR ? DDW_DMR : DDW_LINK);
	app_lock();
	if (!why && (ask.on || ml_busy(&M)))
		why = "A check-in is under way";
	if (!why) {
		ask.on = true;
		ask.loaded = false;
		ask.n = 0;
		ask.ms = hw_ms();
		moved = true;
	}
	app_unlock();
	if (why)
		return why;
	photo_poke();
	dm_pkt_want();
	dm_data_want();
	return NULL;
}
void mail_stop(void)
{
	app_lock();
	if (ask.on) {
		refuse("Stopped");
		M.last.state = MLS_STOPPED;
	}
	ml_stop(&M);
	app_unlock();
}

// ---- The one that is being written ------------------------------------------------------------------------------------
static EXT_BSS mail_draft_t D;		// changed by the screens' task alone; where the files' reads it, under the lock
static uint32_t draft_kept, draft_ms;	// D.serial as it is in its file; when it last changed
static EXT_BSS struct {			// one thing at a time for the files' task to add to it
	volatile bool due, done;
	bool file;
	photo_id_t id;
	char name[INBOX_NAME + 8];
	int size, at;
	uint32_t most, draft;		// draft: of which one, by its number
	mail_att_t a;
	char say[120];
} job;
static uint32_t draft_id;		// another each time one is begun
static volatile bool sending, sent;	// it is on its way into the outbox; it is there
static char said[120];
static bool says;

const mail_draft_t *mail_draft(void) { return &D; }
static uint8_t *draft_pack(uint32_t *n, bool dated)	// as it goes. dated: with when that is, not only as long as it will be
{
	mf_t *e = calloc(1, sizeof(*e));
	char *text = malloc(MF_TEXT * 3 + 1);
	uint8_t *b = NULL;
	*n = 0;
	if (e && text) {
		char me[PK_CALL];
		mail_me(me);
		snprintf(e->from, sizeof(e->from), "%s", me);
		d_to_utf8(e->to, sizeof(e->to), D.to);
		d_to_utf8(e->subject, sizeof(e->subject), D.subject);
		d_to_utf8(text, MF_TEXT * 3 + 1, D.text);
		e->text = text;
		e->approve = D.approve;
		const uint32_t t = app_time();
		e->date = !dated ? 1800000000u : t ? t + MF_UNIX : 0;
		for (int i = 0; i < D.natt; i++) {
			mf_att_t *a = &e->att[e->natt++];
			a->photo = D.att[i].photo;
			memcpy(a->name, D.att[i].name, sizeof(a->name));
			a->b = D.att[i].b;
			a->n = D.att[i].n;
		}
		b = mf_pack(e, n);
	}
	free(text);
	free(e);
	return b;
}
static void drafted(void)		// it is another now
{
	uint32_t n = 0;
	uint8_t *b = draft_pack(&n, false);
	free(b);
	D.bytes = n;
	D.serial++;
	draft_ms = hw_ms();
	moved = true;
}
static void draft_clear(void)
{
	app_lock();
	for (int i = 0; i < D.natt; i++)
		free(D.att[i].b);
	const uint32_t s = D.serial;
	memset(&D, 0, sizeof(D));
	D.serial = s + 1;
	draft_id++;
	draft_ms = hw_ms();
	app_unlock();
	moved = true;
}
void mail_draft_new(const char *to, const char *subject)
{
	draft_clear();
	says = false;			// (that was of the one before it)
	app_lock();
	D.there = true;
	D.approve = true;
	snprintf(D.to, sizeof(D.to), "%s", to);
	snprintf(D.subject, sizeof(D.subject), "%s", subject);
	app_unlock();
	drafted();
}
#define SET(what, t) do { app_lock(); snprintf(what, sizeof(what), "%s", t); app_unlock(); drafted(); } while (0)
void mail_draft_to(const char *t) { SET(D.to, t); }
void mail_draft_subject(const char *t) { SET(D.subject, t); }
void mail_draft_text(const char *t) { SET(D.text, t); }
void mail_draft_approve(bool on)
{
	D.approve = on;
	drafted();
}
void mail_draft_drop(int i)
{
	if (i < 0 || i >= D.natt || mail_draft_busy())
		return;
	app_lock();
	free(D.att[i].b);
	memmove(&D.att[i], &D.att[i + 1], sizeof(D.att[0]) * (size_t)(D.natt - i - 1));
	D.natt--;
	app_unlock();
	drafted();
}
void mail_draft_away(void) { draft_clear(); }
uint32_t mail_draft_room(int less)
{
	const uint32_t most = mf_room(MF_EMAIL_MS), have = D.bytes - (less >= 0 && less < D.natt ? D.att[less].n : 0);
	return most > have ? most - have : 0;
}
bool mail_draft_busy(void) { return job.due || sending; }
void mail_draft_photo(const photo_id_t *id, int size, int at)
{
	if (mail_draft_busy())
		return;
	const uint32_t room = mail_draft_room(at), names = at >= 0 ? 0 : 4 + 20;	// (its name goes with it)
	job.file = false;
	job.id = *id;
	job.size = size;
	job.at = at;
	job.most = mail_sizes[size] + names < room ? mail_sizes[size] : room > names ? room - names : 0;
	job.draft = draft_id;
	job.done = false;
	job.due = true;
	photo_poke();
}
void mail_draft_file(const char *name)
{
	if (mail_draft_busy())
		return;
	job.file = true;
	snprintf(job.name, sizeof(job.name), "%s", name);
	job.at = -1;
	job.most = mail_draft_room(-1);
	job.draft = draft_id;
	job.done = false;
	job.due = true;
	photo_poke();
}
const char *mail_draft_send(void)
{
	char to[sizeof(D.to)], bad[MF_ADDRESS];
	static char why[160];
	if (cfg.role != MLR_FIELD)
		return "Make this P4 the field station first: Mail, Settings";
	if (mail_draft_busy())
		return "A moment: something is being added to it";
	if (!mf_addresses(to, sizeof(to), D.to, bad)) {
		snprintf(why, sizeof(why), bad[0] ? "%.70s isn't an email address" : D.to[0] ? "Ten addresses are the most" : "Say who it is to", bad);
		return why;
	}
	if (!D.subject[strspn(D.subject, " ")] && !D.text[strspn(D.text, " \n")] && !D.natt)
		return "Write something first";
	if (mf_air_ms(D.bytes) > MF_EMAIL_MS)
		return "It takes more than a minute on the air: take out a photo or some text";
	if (mail_count(MB_OUT, NULL) >= MAIL_OUT)
		return "The outbox is full: check in first";
	SET(D.to, to);
	sending = true;
	send_due = true;
	photo_poke();
	return NULL;
}
const char *mail_draft_said(void)
{
	if (!says)
		return NULL;
	says = false;
	return said;
}

// ---- The files' task ----------------------------------------------------------------------------------------------------
static const char *root(void) { return hw_sd_ok() ? hw_sd_root() : hw_flash_root(); }

static void as_in(mail_t *m, const mf_t *e)	// what the list has of an email that has come
{
	m->utc = e->date > MF_UNIX ? e->date - MF_UNIX : app_time();
	m->more = e->more;
	mf_who(e->from, m->name, sizeof(m->name), m->who, sizeof(m->who));
	snprintf(m->subject, sizeof(m->subject), "%.*s", (int)sizeof(m->subject) - 1, e->subject);
}
static void as_out(mail_t *m, const char *to, const char *subject)	// ... and of one that is to go
{
	m->read = true;
	snprintf(m->who, sizeof(m->who), "%.*s", (int)strcspn(to, ","), to);
	for (const char *c = to; (c = strchr(c, ',')) != NULL; c++)
		m->others++;
	snprintf(m->subject, sizeof(m->subject), "%.*s", (int)sizeof(m->subject) - 1, subject);
}

// First of all, once: emails with a file that the list doesn't have. The P4 was switched off before the list was written with them in
// it, and home has been told that they are here; or the list is damaged, and all of them are looked for
static bool adopt(void)
{
	static EXT_BSS mf_t e;
	static uint32_t ids[MAILS];
	static bool done;
	const char *r = hw_flash_root();
	char path[160];
	int n = 0;
	if (done)
		return false;
	done = true;
	if (!r)
		return true;
	snprintf(path, sizeof(path), "%s/mail", r);
	DIR *d = opendir(path);
	for (struct dirent *x; d && (x = readdir(d)) != NULL;) {
		char *end;
		const uint32_t id = (uint32_t)strtoul(x->d_name, &end, 10);
		if (end == x->d_name || strcasecmp(end, ".m1") || id < next_id || (n == MAILS && id < ids[0]))
			continue;
		if (n == MAILS)
			memmove(ids, ids + 1, sizeof(ids[0]) * (size_t)--n);
		int i = n++;
		for (; i && ids[i - 1] > id; i--)
			ids[i] = ids[i - 1];
		ids[i] = id;
	}
	if (d)
		closedir(d);
	for (int i = 0; i < n; i++) {
		uint32_t k = 0;
		int box = 0;
		uint16_t num = 0;
		uint8_t *b = file_read(ids[i], &box, &num, NULL, &k);
		const bool ok = b && !mf_open(b, k, &e);
		app_lock();
		next_id = ids[i] + 1;
		mail_t *m = ok ? add(box, ids[i]) : NULL;
		if (m) {
			m->num = num;
			m->bytes = k;
			m->crc = inbox_crc32(b, k);
			if (box == MB_IN)
				as_in(m, &e);
			else
				as_out(m, e.to, e.subject);
			if (box == MB_OUT)
				m->utc = e.date > MF_UNIX ? e.date - MF_UNIX : app_time();
			for (int a = 0; a < e.natt; a++) {
				m->photo |= e.att[a].photo;
				m->file |= !e.att[a].photo;
			}
		}
		app_unlock();
		if (ok)
			free((void *)e.text);
		free(b);
	}
	if (n)
		ui_dirty_from_task();
	return true;
}

static bool keep_one(void)		// one that has come: what is attached to it into inbox/, itself into its file, and into the list
{
	static EXT_BSS mf_t e;
	static EXT_BSS char kept[MF_ATTS][64];
	app_lock();
	const bool any = ncame > 0;
	const came_t c = any ? came[0] : (came_t){ 0 };
	app_unlock();
	if (!any)
		return false;
	const char *why = mf_open(c.b, c.n, &e);
	bool photos = false, file = false;
	memset(kept, 0, sizeof(kept));
	for (int i = 0; !why && i < e.natt; i++) {
		const mf_att_t *a = &e.att[i];
		char safe[INBOX_NAME + 1], path[160], name[MF_NAME + 8];
		const char *r = root();
		size_t n = a->n;
		uint8_t *own = a->photo ? NULL : mf_open_file(a->b, a->n, OPEN_MOST, &n);
		const uint8_t *b = a->photo ? a->b : own;
		const char *dot = strrchr(a->name, '.');
		snprintf(name, sizeof(name), "%s%s", a->name, a->photo && (!dot || strcasecmp(dot, ".webp")) ? ".webp" : "");
		inbox_safe_name(name, safe);
		if (b && r && inbox_keep(r, safe, b, (uint32_t)n, path, sizeof(path)))
			snprintf(kept[i], sizeof(kept[0]), "inbox/%.57s", strrchr(path, '/') + 1);
		free(own);
		photos |= a->photo;
		file |= !a->photo;
	}
	app_lock();
	const uint32_t id = next_id++;
	app_unlock();
	const bool ok = file_write(id, MB_IN, c.num, (const char (*)[64])kept, why ? 0 : e.natt, c.b, c.n);
	app_lock();
	mail_t *m = ok ? add(MB_IN, id) : NULL;
	if (m) {
		m->num = c.num;
		m->crc = c.crc;
		m->bytes = c.n;
		m->photo = photos;
		m->file = file;
		if (why) {			// (it was right on the way: its form is one that this can't read)
			m->state = MS_FAILED;
			m->utc = app_time();
			snprintf(m->name, sizeof(m->name), "%s", c.who);
			snprintf(m->subject, sizeof(m->subject), "%s", c.subject);
			snprintf(m->why, sizeof(m->why), "It came, and can't be read here: %s. It is in the mailbox at home", why);
		} else {
			as_in(m, &e);
		}
		news.n++;
		snprintf(news.who, sizeof(news.who), "%s", m->name[0] ? m->name : m->who);
		snprintf(news.subject, sizeof(news.subject), "%.79s", m->subject);
	}
	ncame--;
	memmove(&came[0], &came[1], sizeof(came[0]) * (size_t)ncame);
	ml_kept(&M, c.num, c.crc, m != NULL);
	app_unlock();
	if (!why)
		free((void *)e.text);
	free(c.b);
	if (photos)
		photo_look();
	ui_dirty_from_task();
	return true;
}

static bool load(void)			// the emails that wait to go: for the check-in
{
	static EXT_BSS ml_out_t o[ML_OUT];
	int n = 0;
	app_lock();
	const bool due = ask.on && !ask.loaded;
	for (int i = 0; due && i < nmm && n < ML_OUT; i++)
		if (mm[i].box == MB_OUT) {
			memset(&o[n], 0, sizeof(o[n]));
			o[n].row = mm[i].id;
			snprintf(o[n].who, sizeof(o[n].who), "%.*s", (int)sizeof(o[n].who) - 1, mm[i].who);
			snprintf(o[n++].subject, sizeof(o[0].subject), "%.*s", (int)sizeof(o[0].subject) - 1, mm[i].subject);
		}
	app_unlock();
	if (!due)
		return false;
	int k = 0;
	for (int i = 0; i < n; i++) {
		o[k] = o[i];
		o[k].b = file_read(o[i].row, NULL, NULL, NULL, &o[k].n);
		k += o[k].b != NULL;
	}
	app_lock();
	if (ask.on && !ask.loaded) {
		memcpy(ask.out, o, sizeof(o[0]) * (size_t)k);
		ask.n = k;
		ask.loaded = true;
		k = 0;
	}
	app_unlock();
	for (int i = 0; i < k; i++)
		free((void *)o[i].b);
	return true;
}

static bool do_job(void)		// a photo or a file for the one that is being written
{
	if (!job.due || job.done)
		return false;
	mail_att_t *a = &job.a;
	memset(a, 0, sizeof(*a));
	job.say[0] = 0;
	if (!job.file) {
		size_t n = 0;
		int w = 0, h = 0;
		char name[MF_NAME + 8];
		a->photo = true;
		a->b = job.most >= 900 ? photo_fit(&job.id, job.most, 480, false, &n, &w, &h, name, sizeof(name)) : NULL;
		a->n = (uint32_t)n;
		a->size = (uint8_t)job.size;
		a->w = (uint16_t)w;
		a->h = (uint16_t)h;
		a->from = job.id;
		if (a->b)
			dg_clean_name(a->name, MF_NAME, name);
		else
			snprintf(job.say, sizeof(job.say), job.most < 900 ? "There is no room left in it for a photo" : "That photo couldn't be made small enough");
	} else {
		char path[160];
		const char *r = root();
		int n = 0;
		uint8_t *b = r && snprintf(path, sizeof(path), "%s/inbox/%s", r, job.name) < (int)sizeof(path) ? read_all(path, READ_MOST, &n) : NULL;
		a->b = b ? mf_pack_file(b, (size_t)n, &a->n) : NULL;
		a->orig = b ? (uint32_t)n : 0;
		free(b);
		dg_clean_name(a->name, MF_NAME, job.name);
		if (!a->b)
			snprintf(job.say, sizeof(job.say), n < 0 ? "That file is too big" : "That file can't be read");
		else if (a->n > MF_FILE)
			snprintf(job.say, sizeof(job.say), "It is %.1f KB once it is packed: 5 KB is the most for a file", (double)(a->n + 50) / 1024.0);
		else if (a->n + 4 + strlen(a->name) > job.most)
			snprintf(job.say, sizeof(job.say), "There is no room left in it for that file");
		if (job.say[0]) {
			free(a->b);
			a->b = NULL;
		}
	}
	app_lock();
	job.done = true;
	app_unlock();
	ui_dirty_from_task();
	return true;
}

static uint8_t *draft_copy(uint32_t *n, bool date)	// (the screens' task doesn't change it while this holds the lock)
{
	app_lock();
	uint8_t *b = D.there ? draft_pack(n, date) : NULL;
	app_unlock();
	return b;
}
static bool send_it(void)		// into the outbox
{
	if (!send_due)
		return false;
	send_due = false;
	uint32_t n = 0;
	uint8_t *b = draft_copy(&n, true);
	char to[sizeof(D.to)], subject[2 * MF_SUBJECT];
	bool photo_ = false, file = false;
	app_lock();
	const uint32_t id = next_id++;
	snprintf(to, sizeof(to), "%s", D.to);
	d_to_utf8(subject, sizeof(subject), D.subject);
	for (int i = 0; i < D.natt; i++) {
		photo_ |= D.att[i].photo;
		file |= !D.att[i].photo;
	}
	app_unlock();
	const bool ok = b && file_write(id, MB_OUT, (uint16_t)id, NULL, 0, b, n);
	app_lock();
	mail_t *m = ok ? add(MB_OUT, id) : NULL;
	if (m) {
		m->utc = app_time();
		m->bytes = n;
		m->crc = inbox_crc32(b, n);
		m->photo = photo_;
		m->file = file;
		as_out(m, to, subject);
	}
	app_unlock();
	free(b);
	app_lock();
	sent = m != NULL;
	sending = false;
	if (!m) {
		snprintf(said, sizeof(said), "It couldn't be written down: is the P4's memory full?");
		says = true;
	}
	app_unlock();
	ui_dirty_from_task();
	return true;
}

#define DRAFT_MAGIC "TPD1"
static bool draft_save(void)
{
	if (!draft_due)
		return false;
	draft_due = false;
	uint32_t n = 0, s;
	uint8_t head[16 + MF_ATTS * 80];
	pen_t p = { head, 0, sizeof(head), false };
	put(&p, DRAFT_MAGIC, 4);
	app_lock();
	s = D.serial;
	const uint8_t k = (uint8_t)D.natt;
	put(&p, &k, 1);
	for (int i = 0; i < D.natt; i++) {	// what they were made of, for another size
		put(&p, (const uint8_t[2]){ D.att[i].size, D.att[i].from.came }, 2);
		put32(&p, D.att[i].orig);
		put(&p, &D.att[i].w, 2);
		put(&p, &D.att[i].h, 2);
		put_text(&p, D.att[i].from.name);
	}
	app_unlock();
	uint8_t *b = draft_copy(&n, true), *all = b ? malloc((size_t)p.n + n) : NULL;
	if (all) {
		memcpy(all, head, (size_t)p.n);
		memcpy(all + p.n, b, n);
		if (dm_keep_write(DRAFT_FILE, all, p.n + (int)n))
			draft_kept = s;
	} else if (!b && dm_keep_write(DRAFT_FILE, (const uint8_t *)DRAFT_MAGIC, 4)) {	// there is none
		draft_kept = s;
	}
	free(all);
	free(b);
	return true;
}
static void draft_load(void)
{
	static EXT_BSS mf_t e;
	for (int old = 0; old < 2; old++) {
		int n = 0;
		uint8_t *b = dm_keep_read(DRAFT_FILE, old, DRAFT_MOST, &n);
		pen_t p = { b, 0, n, false };
		char magic[4] = "";
		uint8_t k = 0;
		static mail_att_t a[MF_ATTS];
		if (b)
			take(&p, magic, 4);
		if (!b || memcmp(magic, DRAFT_MAGIC, 4)) {
			free(b);
			continue;
		}
		memset(a, 0, sizeof(a));
		if (n > 4)
			take(&p, &k, 1);
		for (int i = 0; i < k && k <= MF_ATTS; i++) {
			uint8_t f[2];
			take(&p, f, 2);
			a[i].size = f[0] < MZ_N ? f[0] : 0;
			a[i].from.came = f[1];
			a[i].orig = take32(&p);
			take(&p, &a[i].w, 2);
			take(&p, &a[i].h, 2);
			take_text(&p, a[i].from.name, sizeof(a[i].from.name));
		}
		if (n > 4 && !p.bad && k <= MF_ATTS && !mf_open(b + p.n, (uint32_t)(n - p.n), &e)) {
			D.there = true;
			d_from_utf8(D.to, sizeof(D.to), (const uint8_t *)e.to, (int)strlen(e.to));
			d_from_utf8(D.subject, sizeof(D.subject), (const uint8_t *)e.subject, (int)strlen(e.subject));
			d_from_utf8(D.text, sizeof(D.text), (const uint8_t *)e.text, (int)strlen(e.text));
			D.approve = e.approve;
			for (int i = 0; i < e.natt && i < k; i++) {
				mail_att_t *x = &D.att[D.natt];
				*x = a[i];
				x->photo = e.att[i].photo;
				memcpy(x->name, e.att[i].name, sizeof(x->name));
				x->n = e.att[i].n;
				x->b = malloc(x->n ? x->n : 1);
				if (!x->b)
					continue;
				memcpy(x->b, e.att[i].b, x->n);
				D.natt++;
			}
			free((void *)e.text);
			drafted();
		}
		free(b);
		break;
	}
	draft_kept = D.serial;
}

static uint32_t open_id;		// the one that is to be opened
static mail_view_t *fresh, *view;	// fresh: from the files' task to the screens'
static void view_free(mail_view_t *v)
{
	if (!v)
		return;
	for (int i = 0; i < MF_ATTS; i++)
		free(v->pic[i].px);
	free((void *)v->e.text);
	free(v->b);
	free(v);
}
static bool open_one(void)
{
	if (!open_due)
		return false;
	open_due = false;
	app_lock();
	const uint32_t id = open_id;
	app_unlock();
	mail_view_t *v = calloc(1, sizeof(*v));
	if (!v)
		return true;
	uint32_t n = 0;
	v->id = id;
	v->b = file_read(id, NULL, NULL, v->kept, &n);
	v->gone = !v->b || mf_open(v->b, n, &v->e) != NULL;
	for (int i = 0; !v->gone && i < v->e.natt; i++) {
		const mf_att_t *a = &v->e.att[i];
		int w, h;
		if (!a->photo) {
			size_t k = 0;
			free(mf_open_file(a->b, a->n, OPEN_MOST, &k));
			v->size[i] = (uint32_t)k;
		} else if (webp_head(a->b, a->n, &w, &h) && w > 0 && h > 0) {	// as wide as the page, or as high as is seemly
			int wide = MAIL_PIC_W, tall = h * wide / w;
			if (tall > 620) {
				tall = 620;
				wide = w * tall / h;
			}
			uint16_t *px = wide > 0 && tall > 0 ? malloc((size_t)wide * (size_t)tall * 2) : NULL;
			const pic_to_t to = { .w = (uint16_t)wide, .h = (uint16_t)tall, .px = px, .stride = (uint16_t)wide };
			if (px && webp_draw(a->b, a->n, &to, 1)) {
				v->pic[i].w = (uint16_t)wide;
				v->pic[i].h = (uint16_t)tall;
				v->pic[i].px = px;
			} else {
				free(px);
			}
		}
	}
	app_lock();
	mail_view_t *old = fresh;
	fresh = v;
	app_unlock();
	view_free(old);
	ui_dirty_from_task();
	return true;
}
void mail_open(uint32_t id)
{
	app_lock();
	open_id = id;
	mail_view_t *a = fresh;
	fresh = NULL;
	app_unlock();
	view_free(a);
	view_free(view);
	view = NULL;
	if (id) {
		open_due = true;
		photo_poke();
	}
}
const mail_view_t *mail_view(void)
{
	app_lock();
	mail_view_t *a = fresh;
	fresh = NULL;
	const uint32_t id = open_id;
	app_unlock();
	if (a) {
		view_free(view);
		view = a;
	}
	return view && view->id == id ? view : NULL;
}

static bool sweep(void)			// files of emails that have gone
{
	if (!sweep_due)
		return false;
	sweep_due = false;
	const char *r = hw_flash_root();
	char path[160];
	if (!r)
		return true;
	snprintf(path, sizeof(path), "%s/mail", r);
	DIR *d = opendir(path);
	for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
		char *end;
		const unsigned long id = strtoul(e->d_name, &end, 10);
		if (end == e->d_name || strcasecmp(end, ".m1"))
			continue;
		app_lock();
		const bool there_ = get((uint32_t)id) != NULL || id >= next_id;
		app_unlock();
		if (!there_ && path_of((uint32_t)id, path, sizeof(path)))
			remove(path);
	}
	if (d)
		closedir(d);
	return true;
}

static volatile uint32_t kept_serial;	// the list as it is in its file
static bool save(void)
{
	if (!save_due)
		return false;
	save_due = false;
	uint8_t *b = malloc(INDEX_MOST);
	app_lock();
	const int n = b ? pack_all(b, INDEX_MOST) : 0;
	const uint32_t s = serial;
	app_unlock();
	if (n && dm_keep_write(KEEP_FILE, b, n))
		kept_serial = s;
	free(b);
	return true;
}

static bool work(void) { return adopt() || keep_one() || load() || send_it() || do_job() || open_one() || save() || draft_save() || sweep(); }

// ---- Behind every screen ------------------------------------------------------------------------------------------------
void mail_begin(void)
{
	static const ml_io_t io = { .ms = io_ms, .rnd = io_rnd, .send = io_send, .drop = io_drop, .have = io_have, .came = io_came, .at_home = io_at_home,
				    .waits = io_waits, .result = io_result, .over = io_over, .moved = io_moved };
	static const dm_power_io_t pio = { .use = power_use, .keep = power_keep };
	dm_power_hold_t held;
	if (!hw_kv_get("dmmail", &cfg, sizeof(cfg)) || cfg.version != CFG_VERSION || cfg.role > MLR_RELAY || cfg.way > ML_70CM || cfg.through > MLT_ALWAYS) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.version = CFG_VERSION;
		cfg.level = MAIL_LEVEL_OWN;
		cfg.ssid = 7;
		cfg.relay_ssid = 2;
		cfg.hz = MAIL_HZ;
	}
	if (!hw_kv_get("dmpower", &held, sizeof(held)) || held.how > DMP_HERE)
		memset(&held, 0, sizeof(held));
	held.radio[sizeof(held.radio) - 1] = held.where[sizeof(held.where) - 1] = 0;
	ml_init(&M, &io);
	for (int old = 0; old < 2; old++) {
		int n = 0;
		uint8_t *b = dm_keep_read(KEEP_FILE, old, INDEX_MOST, &n);
		const bool ok = b && open_all(b, n);
		free(b);
		if (ok)
			break;
		nmm = nwaits = nheld = 0;
		memset(&M.ask, 0, sizeof(M.ask));
		memset(&M.last, 0, sizeof(M.last));
	}
	kept_serial = serial;
	draft_load();
	dm32_power_io(&pio, &held);
	power_want();
	photo_also(work);
	sweep_due = true;
	started = true;
}

void mail_behind(void)
{
	static uint32_t save_at;
	static bool save_wait;
	if (!started)
		return;
	if (job.done) {			// what the files' task has made for the one that is being written
		mail_att_t a = job.a;
		const bool same = job.draft == draft_id && D.there;
		if (a.b && same && (job.at >= 0 ? job.at < D.natt : D.natt < MF_ATTS)) {
			app_lock();
			if (job.at >= 0)
				free(D.att[job.at].b);
			D.att[job.at >= 0 ? job.at : D.natt++] = a;
			app_unlock();
			drafted();
		} else {
			free(a.b);
		}
		if (job.say[0] && same) {
			snprintf(said, sizeof(said), "%s", job.say);
			says = true;
		}
		job.done = false;
		job.due = false;
		moved = true;
	}
	if (sent) {				// it is in the outbox: there is none being written any more
		sent = false;
		draft_clear();
		said[0] = 0;
		says = true;
	}
	app_lock();
	const int n = news.n;
	char who[ML_WHO * 2], what[96];
	d_from_utf8(who, sizeof(who), (const uint8_t *)news.who, (int)strlen(news.who));
	d_from_utf8(what, sizeof(what), (const uint8_t *)news.subject, (int)strlen(news.subject));
	const bool over = !ml_busy(&M);
	if (over)
		news.n = 0;
	const bool files = ncame > 0 || (ask.on && !ask.loaded);
	const bool differs = serial != kept_serial;
	app_unlock();
	if (files || sweep_due)
		photo_poke();
	if (n && over) {			// said once the check-in is over: all of it together
		char t[80];
		if (n == 1)
			snprintf(t, sizeof(t), "Mail from %.40s", who);
		else
			snprintf(t, sizeof(t), "%d emails have come", n);
		ui_banner(IC_MAIL, t, n == 1 ? what[0] ? what : "No subject" : "From your home station", dm_mail_show);
		if (P4.buzz)
			hw_buzz(120);
	}
	dm_pkt_want();
	dm_data_want();
	if (moved) {
		moved = false;
		ui_dirty();
	}
	if (differs && !save_wait) {
		save_wait = true;
		save_at = hw_ms() + SETTLE_MS;
	}
	if (save_wait && (int32_t)(hw_ms() - save_at) >= 0) {
		save_wait = differs;
		save_at = hw_ms() + 20000u;		// (looked at again then: it may not have been possible)
		if (save_wait) {
			save_due = true;
			photo_poke();
		}
	}
	static uint32_t draft_try;
	if (D.serial != draft_kept && !mail_draft_busy() && hw_ms() - draft_ms > SETTLE_MS && (int32_t)(hw_ms() - draft_try) >= 0) {
		draft_try = hw_ms() + 20000u;
		draft_due = true;
		photo_poke();
	}
	if (D.serial == draft_kept)
		draft_try = hw_ms();
}
