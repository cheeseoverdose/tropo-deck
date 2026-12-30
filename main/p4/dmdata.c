// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: messages, photos and small files as data through the radio. As DMR data, to one other station's radio on a DMR
// channel (../dm32_dgram.c, dmrdata.c); and over the 70 cm link, to any station on its channel (../dm32_70cm.c, linkdata.c). Both have
// the same pages: a switch, how the radio is, and what has been said. Both are off until they are turned on here, and off again when
// the P4 is switched on. What went and came is kept, in the P4's own flash; photos that came are with the photos, files in inbox/
#include "dmapp.h"
#include "ddbox.h"
#include "dmrdata.h"
#include "linkdata.h"
#include "maillink.h"
#include "pack.h"
#include "photo.h"
#include "webp.h"
#include "../companion.h"
#include "../inbox.h"
#include "navigate/nav_nz.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static scr_t home[DDW_N], talk, test, heard, files, look;
#define PEOPLE	6
#define RECENT	4
static struct {
	uint16_t version;
	uint8_t place, spare;		// photos say when, where and by whom
	uint32_t peer;			// DMR: whom messages go to, by its radio's ID
	struct { uint32_t id; char name[16]; } who[PEOPLE];
	char to[12];			// the link: the callsign they go to
	char recent[RECENT][12];
} cfg;
#define CFG_VERSION 1
static void cfg_load(void)
{
	if (hw_kv_get("dmdata", &cfg, sizeof(cfg)) && cfg.version == CFG_VERSION)
		return;
	memset(&cfg, 0, sizeof(cfg));
	cfg.version = CFG_VERSION;
}
static void cfg_save(void) { hw_kv_set("dmdata", &cfg, sizeof(cfg)); }

typedef struct {
	const char *name;
	uint8_t icon;
	int text, file, widest;		// bytes of a message and of a file, dots across a photo, at the most
	uint16_t photo[3];		// bytes of a small, a medium and a large one
} way_t;
static const way_t W[DDW_N] = {
	{ "DMR data", IC_MESSAGE, DG_TEXT, DG_FILE, 800, { 4000, 8000, DG_FILE - 200 } },
	{ "70 cm link", IC_ANTENNA, LK_TEXT, LK_FILE, 640, { 2400, 5000, LK_FILE - 200 } },
};

// ---- The engines: called from the cable's task, or from the screens', with the lock held ------------------------------
static EXT_BSS dd_box_t box;
static EXT_BSS dg_t dmr;
static EXT_BSS lk_t lnk;
static bool started, on[DDW_N];

static uint32_t io_ms(void) { return hw_ms(); }
static uint32_t io_utc(void) { return app_time(); }
static uint32_t io_rnd(void) { return hw_rand(); }

static void dg_is(const dm_dg_t *d)
{
	app_lock();
	dg_radio(&dmr, d->call, d->own_id, d->tries, d->block);
	dmr.poll_now = false;
	dg_air(&dmr, d->air_ms);
	app_unlock();
	dm_mail_dmr(d);
}
static bool dg_some(void)
{
	app_lock();
	const bool r = dg_busy(&dmr) || dm_mail_waits(ML_DMR);
	app_unlock();
	return r;
}
static bool dg_soon(void) { return dmr.poll_now; }
static bool dg_give(dg_out_t *o)		// a mail check-in's frames before anything else, and nothing of ours while one goes on
{
	app_lock();
	const bool mail = dm_mail_waits(ML_DMR), holds = dm_mail_holds(ML_DMR);
	app_unlock();
	if (mail && dm32_power_wait())
		return false;			// (its power isn't on the radio yet)
	app_lock();
	const bool r = mail ? dm_mail_dgram(o, cfg.peer) : !holds && dg_next(&dmr, o);
	app_unlock();
	return r;
}
static void dg_took(const dg_ref_t *r, int n)
{
	app_lock();
	if (r->what == DGR_MAIL)
		dm_mail_took(NULL);
	else
		dg_handed(&dmr, r, n);
	app_unlock();
}
static void dg_no(const dg_ref_t *r, const char *why)
{
	app_lock();
	if (r->what == DGR_MAIL)
		dm_mail_took(why);
	else
		dg_refused(&dmr, r, why);
	app_unlock();
}
static void dg_end(const dg_ref_t *r, int how, int detail)
{
	app_lock();
	if (r->what == DGR_MAIL) {
		const char *why = how == DG_NOT_DELIVERED ? "the channel stayed busy" : dg_dropped(detail);
		dm_mail_ended(how == DG_DELIVERED, why ? why : "it let it go");
	} else {
		dg_ended(&dmr, r, how, detail);
	}
	app_unlock();
}
// A mail frame that came: only from the other station's radio, under our own callsign, and not while a message of ours is going
static void dg_mail(uint32_t src, const char *call, const uint8_t *f, int n)
{
	const size_t k = strcspn(call, "-");
	if (src == cfg.peer && src && strlen(dmr.call) == k && !memcmp(dmr.call, call, k) && (!dmr.a.on || dm_mail_holds(ML_DMR)))
		dm_mail_heard(ML_DMR, f, n);
}
static void dg_hear(uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *b, int n)
{
	app_lock();
	dg_receive(&dmr, src, sport, dport, b, n);
	app_unlock();
}
static void dg_gone(const char *why)
{
	app_lock();
	dg_over(&dmr, why);
	dm_mail_over(ML_DMR, why);
	app_unlock();
}
static void dg_time(void)
{
	app_lock();
	dg_tick(&dmr);
	app_unlock();
}

static void lk_is(const dm_lk_t *d)
{
	app_lock();
	lk_radio(&lnk, d->call, d->blocks);
	app_unlock();
	dm_mail_link(d);
}
static bool lk_some(void)
{
	app_lock();
	const bool r = lk_busy(&lnk) || dm_mail_waits(ML_70CM);
	app_unlock();
	return r;
}
static bool lk_comes(void)
{
	app_lock();
	const bool r = lk_coming(&lnk);
	app_unlock();
	return r;
}
static bool lk_give(lk_burst_t *b)		// as over DMR: mail's first
{
	app_lock();
	lnk.hold = dm_mail_holds(ML_70CM);
	if (!lnk.o.on)
		(void)dm_mail_post(&lnk);
	const bool mail = lnk.post.on || (lnk.o.on && lnk.o.mail);
	app_unlock();
	if (mail && dm32_power_wait())
		return false;
	app_lock();
	const bool r = lk_next(&lnk, b);
	app_unlock();
	return r;
}
static void lk_mail(const char *src, const uint8_t *f, int n)
{
	(void)src;
	if (!(lnk.o.on && !lnk.o.mail) || dm_mail_holds(ML_70CM))
		dm_mail_heard(ML_70CM, f, n);
}
void dm_data_unpost(void) { lk_unpost(&lnk); }
static void lk_took(void)
{
	app_lock();
	lk_taken(&lnk);
	app_unlock();
}
static void lk_no(const char *why)
{
	app_lock();
	lk_refused(&lnk, why);
	app_unlock();
}
static void lk_end(bool sent)
{
	app_lock();
	lk_ended(&lnk, sent);
	app_unlock();
}
static void lk_head(const lk_head_t *h)
{
	app_lock();
	lk_header(&lnk, h);
	app_unlock();
}
static void lk_piece(const lk_block_t *b)
{
	app_lock();
	lk_block(&lnk, b);
	app_unlock();
}
static void lk_gone(const char *why)
{
	app_lock();
	lk_over(&lnk, why);
	dm_mail_over(ML_70CM, why);
	app_unlock();
}
static void lk_time(void)
{
	app_lock();
	lk_tick(&lnk);
	app_unlock();
}

static void power(int way, bool to)
{
	on[way] = to;
	app_lock();
	if (way == DDW_DMR)
		dg_on(&dmr, to);
	else
		lk_on(&lnk, to);
	app_unlock();
	dm_data_want();
}
void dm_data_want(void)
{
	app_lock();
	const bool d = on[DDW_DMR] || dm_mail_wants(ML_DMR), l = on[DDW_LINK] || dm_mail_wants(ML_70CM);
	app_unlock();
	dm32_dg_on(d);
	dm32_lk_on(l);
}
const char *dm_data_cant_mail(int way)
{
	const char *why = NULL;
	dm_dg_t d;
	dm_lk_t l;
	dm32_dg(&d);
	dm32_lk(&l);
	if (way == DDW_DMR ? d.known && !d.built : l.known && !l.built)
		return way == DDW_DMR ? "This radio's firmware has no DMR data: update Tropo on it" : "This radio's firmware has no data on the 70 cm link: update Tropo on it";
	if (way == DDW_DMR && !cfg.peer)
		return "Say which radio your home station's is first: DMR data, The other station";
	app_lock();
	if (way == DDW_DMR ? dg_busy(&dmr) : lk_busy(&lnk))
		why = "A message or a file is going that way: check in when it is done";
	app_unlock();
	return why;
}

// ---- Files: read, packed, unpacked and kept by the task that writes the photos --------------------------------------
#define KEEP_FILE "dm32data"
#define READ_MOST (256 * 1024)		// a file that is packed for the air
#define OPEN_MOST (2 * 1024 * 1024)	// ... and one that comes out of a packed one
static volatile bool save_due, list_due, sweep_due;
#define LISTED 60
static EXT_BSS inbox_ent_t listed[LISTED];
static volatile int nlisted;		// -1: being read

static const char *root(void) { return hw_sd_ok() ? hw_sd_root() : hw_flash_root(); }
static bool place_of(const char *file, char *p, size_t n)	// where "inbox/x" or "sent/x" is
{
	const char *r = !strncmp(file, "sent/", 5) ? hw_flash_root() : root();
	return r && file[0] && snprintf(p, n, "%s/%s", r, file) < (int)n;
}
static uint8_t *read_all(const char *path, int most, int *n)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	*n = 0;
	if (f && fseek(f, 0, SEEK_END) == 0) {
		const long k = ftell(f);
		if (k > 0 && k <= most && (b = malloc((size_t)k)) != NULL) {
			rewind(f);
			*n = (int)fread(b, 1, (size_t)k, f);
			if (*n != k) {
				free(b);
				b = NULL;
			}
		} else if (k > most) {
			*n = -1;
		}
	}
	if (f)
		fclose(f);
	return b;
}
static bool photo_at(const char *file, photo_id_t *id)	// "inbox/x.jpg", "photos/x.jpg", "sent/12.webp"
{
	const char *s = strchr(file, '/');
	if (!s || !photo_is(s))
		return false;
	id->came = !strncmp(file, "sent/", 5) ? PHOTO_WENT : !strncmp(file, "inbox/", 6) ? PHOTO_CAME : PHOTO_OURS;
	return snprintf(id->name, sizeof(id->name), "%s", s + 1) < (int)sizeof(id->name);
}

static void give(int way, uint32_t id, char k, const char *name, const uint8_t *b, int n, const char *why)
{
	app_lock();
	dd_msg_t *m = dd_get(&box, id);
	if (m && why && !dd_over(m))
		dd_fail(&box, m, why);
	if (way == DDW_DMR)
		dg_file(&dmr, id, k, b, n);
	else
		lk_file(&lnk, id, name, b, n);
	app_unlock();
}

static bool make_ready(int way)		// the file that an engine asks for, as it goes on the air
{
	static EXT_BSS dd_msg_t m;
	char path[160], name[DD_NAME + 1], why[DD_WHY] = "";
	photo_id_t pic;
	app_lock();
	const uint32_t id = way == DDW_DMR ? dg_wants(&dmr) : lk_wants(&lnk);
	const dd_msg_t *in = id ? dd_get(&box, id) : NULL;
	if (in)
		m = *in;
	app_unlock();
	if (!id)
		return false;
	if (!in) {
		give(way, id, 'B', "", NULL, 0, NULL);
		return true;
	}
	int n = 0;
	uint8_t *b = NULL;
	char k = 'B';
	snprintf(name, sizeof(name), "%s", m.text);
	if (m.kind == DDK_PHOTO && m.most && photo_at(m.file, &pic)) {	// a photo that has to be made small enough first
		size_t size = 0;
		int w = 0, h = 0;
		b = photo_fit(&pic, m.most, W[way].widest, cfg.place, &size, &w, &h, name, sizeof(name));
		n = (int)size;
		k = 'P';
		if (b) {			// it is kept as it goes: to be seen here too, and sent again
			char file[24];
			const char *r = hw_flash_root();
			snprintf(file, sizeof(file), "sent/%lu.webp", (unsigned long)id);
			if (r) {
				snprintf(path, sizeof(path), "%s/sent", r);
				mkdir(path, 0775);
			}
			FILE *f = place_of(file, path, sizeof(path)) ? fopen(path, "wb") : NULL;
			bool ok = f && fwrite(b, 1, size, f) == size;
			if (f)
				ok = fclose(f) == 0 && ok;
			if (f && !ok)
				remove(path);
			app_lock();
			dd_msg_t *x = dd_get(&box, id);
			if (x) {
				x->most = ok ? 0 : x->most;
				if (ok)
					snprintf(x->file, sizeof(x->file), "%s", file);
				snprintf(x->text, sizeof(x->text), "%s", name);
				x->w = (uint16_t)w;
				x->h = (uint16_t)h;
				dd_moved(&box);
			}
			app_unlock();
		} else {
			snprintf(why, sizeof(why), "That photo couldn't be made small enough");
		}
	} else if (place_of(m.file, path, sizeof(path))) {
		b = read_all(path, READ_MOST, &n);
		if (b && m.kind == DDK_PHOTO) {
			k = 'P';
		} else if (b && way == DDW_DMR) {
			size_t size;
			uint8_t *p = pack_bytes(b, (size_t)n, NULL, 0, &size);
			if (p) {
				free(b);
				b = p;
				n = (int)size;
				k = 'Z';
			}
		}
		if (n < 0 || n > W[way].file)
			snprintf(why, sizeof(why), "It is too big%s: %d KB is the most", way == DDW_DMR ? ", packed as well" : "", W[way].file / 1024);
	}
	give(way, id, k, name, b, why[0] ? 0 : n, why[0] ? why : NULL);
	free(b);
	ui_dirty_from_task();
	return true;
}

// One that has come: checked already, or here. It is unpacked, and kept in inbox/
static const char *keep(const char *name, const uint8_t *b, size_t n, char *file, size_t max)
{
	char safe[INBOX_NAME + 1], path[160];
	const char *r = root();
	inbox_safe_name(name, safe);
	if (!r || !inbox_keep(r, safe, b, (uint32_t)n, path, sizeof(path)))
		return "It came, and there was no room to keep it";
	snprintf(file, max, "inbox/%s", strrchr(path, '/') + 1);
	return NULL;
}
static bool put_away(int way)
{
	app_lock();
	const int i = way == DDW_DMR ? dg_came(&dmr) : lk_came(&lnk);
	app_unlock();
	if (i < 0)
		return false;
	const char *why = NULL;
	char name[DD_NAME + 8] = "", file[DD_NAME + 16] = "";
	const uint8_t *b;
	uint8_t *own = NULL;
	size_t n = 0;
	int w = 0, h = 0, kind = DDK_FILE;
	if (way == DDW_DMR) {			// (what is whole stays as it is until it has been said to be kept)
		const dg_in_t *in = &dmr.in[i];
		b = in->b;
		n = in->size;
		snprintf(name, sizeof(name), "%s", in->name);
		if (in->k == 'Z') {
			b = own = pack_open(in->b, in->size, NULL, 0, OPEN_MOST, &n);
			if (!own)
				why = "It came damaged: it can't be unpacked";
		} else if (in->k == 'P') {
			const char *dot = strrchr(name, '.');
			if (!dot || strcasecmp(dot, ".webp"))
				strncat(name, ".webp", sizeof(name) - strlen(name) - 1);
		}
	} else {
		char safe[INBOX_NAME + 1];
		uint32_t size = 0;
		if (!inbox_file_parse(lnk.in[i].b, lnk.in[i].total, safe, &b, &size))
			why = "It came damaged: its check doesn't match";
		snprintf(name, sizeof(name), "%s", why ? "" : safe);
		n = size;
	}
	if (!why && photo_is(name) && (webp_head(b, n, &w, &h) || (n > 4 && b[0] == 0xFF && b[1] == 0xD8)))
		kind = DDK_PHOTO;
	if (!why)
		why = keep(name, b, n, file, sizeof(file));
	app_lock();
	if (way == DDW_DMR) {
		dd_msg_t *m = dd_get(&box, dmr.in[i].row);
		if (m)
			m->kind = (uint8_t)kind;
		dg_kept(&dmr, i, file, (uint32_t)n, w, h, why);
	} else {
		lk_kept(&lnk, i, name, file, (uint32_t)n, kind, w, h, why);
	}
	app_unlock();
	free(own);
	if (kind == DDK_PHOTO)
		photo_look();
	ui_dirty_from_task();
	return true;
}

static bool sweep(void)			// photos made for messages that have gone since
{
	if (!sweep_due)
		return false;
	sweep_due = false;
	const char *r = hw_flash_root();
	char path[160];
	if (!r)
		return true;
	snprintf(path, sizeof(path), "%s/sent", r);
	DIR *d = opendir(path);
	for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
		char file[DD_NAME + 16];
		if (e->d_name[0] == '.' || snprintf(file, sizeof(file), "sent/%s", e->d_name) >= (int)sizeof(file))
			continue;
		app_lock();
		const bool named = dd_named(&box, file);
		app_unlock();
		if (!named && place_of(file, path, sizeof(path)))
			remove(path);
	}
	if (d)
		closedir(d);
	return true;
}

static volatile uint32_t kept;		// what is in the file: a sum over what matters in the box as it was then
static uint32_t sum(void)		// ... which how far one has got doesn't
{
	uint32_t h = 2166136261u + (uint32_t)box.n;
	for (int i = 0; i < box.n; i++) {
		const dd_msg_t *m = &box.m[i];
		const uint32_t v[3] = { m->id, (uint32_t)m->state | (uint32_t)m->rcpt << 8 | (uint32_t)m->read << 16, (uint32_t)m->file[0] << 8 | (uint32_t)(m->most != 0) };
		for (int k = 0; k < 3; k++)
			h = (h ^ v[k]) * 16777619u;
	}
	return h;
}
static bool save(void)
{
	if (!save_due)
		return false;
	save_due = false;
	uint8_t *b = malloc(DD_BYTES);
	app_lock();
	const int n = b ? dd_pack(&box, b, DD_BYTES) : 0;
	const uint32_t s = sum();
	app_unlock();
	if (n && dm_keep_write(KEEP_FILE, b, n))
		kept = s;
	free(b);
	return true;
}

static bool list_files(void)		// what is in inbox/ and isn't a photo
{
	if (!list_due)
		return false;
	list_due = false;
	const char *r = root();
	int all = r ? inbox_list(r, listed, LISTED) : 0, n = 0;
	for (int i = 0; i < all; i++)
		if (!photo_is(listed[i].name))
			listed[n++] = listed[i];
	nlisted = n;
	ui_dirty_from_task();
	return true;
}

static bool work(void)
{
	return make_ready(DDW_DMR) || make_ready(DDW_LINK) || put_away(DDW_DMR) || put_away(DDW_LINK) || list_files() || save() || sweep();
}

// ---- What is said of one --------------------------------------------------------------------------------------------
static uint32_t local(uint32_t utc) { return utc ? utc + (uint32_t)(nav_nz_utc_q(utc) * 900) : 0; }
static void time_text(char *b, size_t n, uint32_t utc)	// "14:05", or with its day
{
	char t[24] = "";
	if (utc)
		fmt_when(t, sizeof(t), local(utc));
	snprintf(b, n, "%s", !strncmp(t, "Today ", 6) ? t + 6 : t);
}
static void kb_text(char *b, size_t n, uint32_t bytes)
{
	if (bytes < 1000)
		snprintf(b, n, "%lu B", (unsigned long)bytes);
	else if (bytes < 9950)
		snprintf(b, n, "%.1f KB", (double)bytes / 1024.0);
	else
		snprintf(b, n, "%lu KB", (unsigned long)((bytes + 512) / 1024));
}
static void air_text(char *b, size_t n, uint32_t ms)
{
	const unsigned s = (unsigned)((ms + 500u) / 1000u);
	if (s < 60)
		snprintf(b, n, "%u s", s);
	else
		snprintf(b, n, "%u min %02u s", s / 60, s % 60);
}
static uint32_t takes(int way, uint32_t bytes)	// about how long that much takes, with nothing lost
{
	return way == DDW_DMR ? dg_air_ms(&dmr, (int)bytes) : lk_takes_ms((int)bytes);
}

static const char *named(uint32_t id)	// what a DMR station is called here
{
	for (int i = 0; i < PEOPLE; i++)
		if (cfg.who[i].id == id && id && cfg.who[i].name[0])
			return cfg.who[i].name;
	return NULL;
}
static void who_text(char *b, size_t n, const dd_msg_t *m)	// whom it is to or from
{
	if (m->way == DDW_LINK) {
		snprintf(b, n, "%s", !strcmp(m->call, LK_ALL) ? "everyone" : m->call);
		return;
	}
	const char *t = named(m->peer);
	if (!t && m->call[0])
		t = m->call;
	if (t)
		snprintf(b, n, "%s", t);
	else
		snprintf(b, n, "%lu", (unsigned long)m->peer);
}
static void peer_text(int way, char *b, size_t n)	// whom what is written goes to now
{
	const char *t = way == DDW_LINK ? (!strcmp(cfg.to, LK_ALL) ? "Everyone" : cfg.to) : named(cfg.peer);
	if (t)
		snprintf(b, n, "%s", t);
	else if (cfg.peer)
		snprintf(b, n, "%lu", (unsigned long)cfg.peer);
	else
		b[0] = 0;
}

static void state_text(const dd_msg_t *m, char *b, size_t n)
{
	const bool file = m->kind != DDK_TEXT;
	const uint32_t pct = m->total ? (uint32_t)((uint64_t)m->done * 100u / m->total) : 0;
	switch (m->state) {
	case DDS_QUEUED: snprintf(b, n, "%s", m->kind == DDK_PHOTO && m->most ? "being made small enough" : "waiting to go"); break;
	case DDS_SENDING: case DDS_COMING:
		if (!file)
			snprintf(b, n, "sending");
		else if (m->way == DDW_DMR)
			snprintf(b, n, "%s, %lu of %lu pieces", m->state == DDS_COMING ? "coming" : "going", (unsigned long)m->done, (unsigned long)m->total);
		else
			snprintf(b, n, "%s, %lu%%", m->state == DDS_COMING ? "coming" : "going", (unsigned long)pct);
		break;
	case DDS_THERE: snprintf(b, n, "the radio there has it"); break;
	case DDS_RECEIVED: snprintf(b, n, "received"); break;
	case DDS_SENT: snprintf(b, n, "sent"); break;
	case DDS_FAILED: snprintf(b, n, "%s", m->out ? "not delivered" : "it didn't all come"); break;
	default: b[0] = 0; break;
	}
}

static void talk_dmr(void);
static void talk_link(void);
// ---- One way's page -------------------------------------------------------------------------------------------------
enum { K_ON = 1, K_TALK, K_TO, K_TEST, K_HEARD, K_HZ, K_PLACE };
static int way_of(const scr_t *s) { return s == &home[DDW_LINK] ? DDW_LINK : DDW_DMR; }
static void talk_open(int way);
static void to_ask(int way);

static void dmr_card(void)
{
	dm_dg_t d;
	char f[24], t[64], b[180];
	dm32_dg(&d);
	dm_mhz_text(f, sizeof(f), d.tx_hz);
	if (!d.known) {
		dm_notice(IC_CLOCK, "Asking the radio", NULL, false);
	} else if (!d.built) {
		dm_notice(IC_WARN, "This radio's firmware has no DMR data", "Update Tropo on the DM-32UV.", true);
	} else if (!on[DDW_DMR]) {
		dm_notice(IC_MESSAGE, "DMR data is off", "On, the radio carries messages, photos and small files between your station and another as DMR's own data, on the "
			  "DMR channel it is on. The other radio acknowledges each piece.", false);
	} else if (!d.on) {
		dm_notice(IC_CLOCK, "Turning it on", NULL, false);
	} else if (!d.can) {
		dm_notice(IC_WARN, "Nothing can be sent on this channel", dm32_dg_why(d.deny ? d.deny : 99), true);
	} else if (!d.call[0] || !d.own_id) {
		dm_notice(IC_WARN, !d.call[0] ? "The radio has no callsign" : "The radio has no DMR ID", !d.call[0] ? "Set it in its Tools > APRS: it goes with every piece." :
			  "It needs its own to send data, and to be sent any.", true);
	} else {
		const bool rests = d.budget_ms < 3000;
		snprintf(t, sizeof(t), "%s  " T_DOT "  %s", f, rests ? "resting" : d.queued ? "sending" : "ready");
		if (rests)
			snprintf(b, sizeof(b), "It has sent for as long as it may for now. A second on the air is back every four, and then it goes on by itself.");
		else
			snprintf(b, sizeof(b), "As %s, DMR ID %lu. %lu pieces heard, %lu delivered.", d.call, (unsigned long)d.own_id, (unsigned long)d.heard,
				 (unsigned long)d.delivered);
		dm_notice(IC_MESSAGE, t, b, false);
	}
}
static void link_card(void)
{
	dm_lk_t d;
	char f[24], t[64], b[180];
	dm32_lk(&d);
	dm_mhz_text(f, sizeof(f), d.hz);
	if (!d.known) {
		dm_notice(IC_CLOCK, "Asking the radio", NULL, false);
	} else if (!d.built) {
		dm_notice(IC_WARN, "This radio's firmware can't carry data on the link", "Update Tropo on the DM-32UV.", true);
	} else if (!on[DDW_LINK]) {
		dm_notice(IC_ANTENNA, "The link is off", "On, the radio carries messages, photos and small files to other stations on the 70 cm link: Tropo Pi with its radio, a "
			  "T-Deck, a T-Beam, a P4's own radio. Each block is acknowledged. This radio has the link's slow level alone, some 60 bytes a second.", false);
	} else if (!d.on) {
		dm_notice(IC_CLOCK, "Turning it on", NULL, false);
	} else if (!d.call[0]) {
		dm_notice(IC_WARN, "The radio has no callsign", "Set it in its Tools > APRS: it goes with every burst.", true);
	} else if (!d.on_channel) {
		snprintf(b, sizeof(b), "Put it on %s, FM, 25 kHz wide. Until then nothing goes, and nothing is heard.", f);
		dm_notice(IC_WARN, "The radio isn't on the link's channel", b, true);
	} else {
		snprintf(t, sizeof(t), "%s  " T_DOT "  %s", f, d.queued ? "sending" : "ready");
		snprintf(b, sizeof(b), "As %s. %lu bursts heard, %lu sent, %lu acknowledged for others.", d.call, (unsigned long)d.headers, (unsigned long)d.sent, (unsigned long)d.acks);
		dm_notice(IC_ANTENNA, t, b, false);
	}
}

static void home_draw(scr_t *s)
{
	const int way = way_of(s);
	char b[64], to[24];
	ui_card();
	ui_row(K_ON, 0, &(row_t){ .icon = IC_POWER, .label = way == DDW_DMR ? "DMR data" : "The 70 cm link", .flags = (uint16_t)(R_SWITCH | (on[way] ? R_ON : 0)) });
	ui_card_end();
	if (dm_trouble(false)) {
		if (way == DDW_DMR)
			dmr_card();
		else
			link_card();
	}
	app_lock();
	const int fresh = dd_unread(&box, way), going = dd_waiting(&box, way);
	app_unlock();
	b[0] = 0;
	if (fresh)
		snprintf(b, sizeof(b), "%d new", fresh);
	else if (going)
		snprintf(b, sizeof(b), "%d going", going);
	ui_card();
	ui_row(K_TALK, 0, &(row_t){ .icon = W[way].icon, .label = "Messages", .sub = "And photos and files", .value = b,
				    .flags = (uint16_t)(R_NEXT | (fresh ? R_BADGE | R_STRONG : 0)) });
	peer_text(way, to, sizeof(to));
	if (way == DDW_DMR && cfg.peer && named(cfg.peer))
		snprintf(b, sizeof(b), "DMR ID %lu", (unsigned long)cfg.peer);
	else
		snprintf(b, sizeof(b), "%s", way == DDW_DMR ? "By its radio's DMR ID" : "By its callsign, or everyone");
	ui_row(K_TO, 0, &(row_t){ .icon = IC_STATIONS, .label = way == DDW_DMR ? "The other station" : "To", .sub = b, .value = to[0] ? to : "Not set", .flags = R_NEXT });
	if (way == DDW_DMR) {
		ui_row(K_TEST, 0, &(row_t){ .icon = IC_REFRESH, .label = "Test the link", .flags = R_NEXT });
	} else {
		app_lock();
		const int n = lnk.npeers;
		app_unlock();
		snprintf(b, sizeof(b), "%d", n);
		ui_row(K_HEARD, 0, &(row_t){ .icon = IC_RADIO, .label = "Stations heard", .value = n ? b : "", .flags = R_NEXT });
		dm_lk_t d;
		dm32_lk(&d);
		dm_mhz_text(b, sizeof(b), d.hz);
		ui_row(K_HZ, 0, &(row_t){ .icon = IC_ANTENNA, .label = "Channel", .value = d.built && d.hz ? b : "", .flags = (uint16_t)(R_NEXT | (d.built ? 0 : R_OFF)) });
	}
	ui_card_end();
	ui_card();
	ui_row(K_PLACE, 0, &(row_t){ .icon = IC_LOCATE, .label = "Time and place", .sub = "On the photos you send", .flags =
				     (uint16_t)(R_SWITCH | (cfg.place ? R_ON : 0)) });
	ui_card_end();
	ui_note(way == DDW_DMR ? "Nothing is encrypted: anyone with a DMR receiver can read it. One message or file is on the air for 2.5 minutes at the most. It is off again "
				 "when the P4 is switched on, and while the USB port is off." :
				 "Nothing is encrypted: anyone can read it. One message or file is on the air for 2.5 minutes at the most. It is off again when the P4 is "
				 "switched on, and while the USB port is off.");
}

static void hz_typed(const char *t, void *c)
{
	(void)c;
	char *end;
	const double mhz = strtod(t, &end);
	const uint32_t hz = (uint32_t)(mhz * 1e4 + 0.5) * 100u;
	if (!t[0])
		return;
	if (*end || hz < LK_HZ_MIN || hz > LK_HZ_MAX)
		ui_toast("The 70 cm band is 430 to 440 MHz");
	else
		dm32_lk_hz(hz);
}
static const uint32_t SPOT[] = { LK_HZ, 432575000u, 432550000u };
static void hz_done(int i, void *c)
{
	(void)c;
	if (i < 3)
		dm32_lk_hz(SPOT[i]);
	else
		ui_edit_text("The link's channel", "In MHz, like 432.650", "", 8, ED_PLAIN, "Set", hz_typed, NULL);
}
static void hz_ask(void)
{
	dm_lk_t d;
	dm32_lk(&d);
	mitem_t it[4] = { { IC_ANTENNA, "432.650 MHz", "Packet and data: the usual one", 0 }, { IC_ANTENNA, "432.575 MHz", "APRS and simplex data", 0 },
			  { IC_ANTENNA, "432.550 MHz", "Narrow digital modes", 0 }, { IC_EDIT, "Another", NULL, MI_LINE } };
	for (int i = 0; i < 3; i++)
		it[i].flags = d.hz == SPOT[i] ? MI_ON : 0;
	ui_menu("The link's channel", "New Zealand's band plan has these for data on 70 cm. Every radio on the link has to have the same one. This sets it in the DM-32UV; its "
		"own channel is still set on the radio.", it, 4, hz_done, NULL);
}

static void home_tap(scr_t *s, int id, int arg)
{
	const int way = way_of(s);
	(void)arg;
	switch (id) {
	case K_ON: power(way, !on[way]); break;
	case K_TALK: talk_open(way); break;
	case K_TO: to_ask(way); break;
	case K_TEST: ui_push(&test); break;
	case K_HEARD: ui_push(&heard); break;
	case K_HZ: hz_ask(); break;
	case K_PLACE:
		cfg.place = !cfg.place;
		cfg_save();
		break;
	default: break;
	}
}
static void home_show(scr_t *s) { dm32_watch(way_of(s) == DDW_DMR ? DMW_DG : DMW_LK); }
static void slow_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 500u) {
		t = hw_ms();
		ui_dirty();
	}
}

// ---- Whom it is for -------------------------------------------------------------------------------------------------
static int asked;			// for which way
static uint32_t new_id;
static void name_done(const char *t, void *c)
{
	(void)c;
	int at = 0;
	while (at < PEOPLE - 1 && cfg.who[at].id && cfg.who[at].id != new_id)
		at++;
	memmove(&cfg.who[1], &cfg.who[0], sizeof(cfg.who[0]) * (size_t)at);	// (the last one first; the seventh pushes out the oldest)
	cfg.who[0].id = new_id;
	snprintf(cfg.who[0].name, sizeof(cfg.who[0].name), "%s", t);
	cfg.peer = new_id;
	cfg_save();
}
static void id_done(const char *t, void *c)
{
	(void)c;
	char *end;
	const unsigned long v = strtoul(t, &end, 10);
	const char *was;
	if (!t[0])
		return;
	if (*end || v < 1 || v > 16776415ul) {
		ui_toast("A radio's DMR ID is a number, like 5300123");
		return;
	}
	if (v == dmr.own_id) {
		ui_toast("That is this radio's own");
		return;
	}
	new_id = (uint32_t)v;
	was = named(new_id);
	ui_edit_text("What to call it", "Home, or its callsign", was ? was : "", 15, ED_TEXT, "OK", name_done, NULL);
}
static void to_link(const char *call)
{
	int at = 0;
	if (strcmp(call, LK_ALL)) {
		while (at < RECENT - 1 && strcmp(cfg.recent[at], call))
			at++;
		memmove(cfg.recent[1], cfg.recent[0], sizeof(cfg.recent[0]) * (size_t)at);
		snprintf(cfg.recent[0], sizeof(cfg.recent[0]), "%s", call);
	}
	snprintf(cfg.to, sizeof(cfg.to), "%s", call);
	cfg_save();
}
static void call_done(const char *t, void *c)
{
	(void)c;
	char call[11], typed[TL_CALL_LEN];
	if (!t[0])
		return;
	if (!companion_call(t, typed) || !lk_norm(call, typed))
		ui_toast("That isn't a callsign");
	else if (!strcmp(call, lnk.call))
		ui_toast("%s is this station's own radio", call);
	else
		to_link(call);
}

static char choice[MENU_MAX][24];
static uint32_t choice_id[MENU_MAX];
static int nchoice;
static void to_done(int i, void *c)
{
	(void)c;
	if (i < nchoice && asked == DDW_LINK) {
		to_link(choice[i]);
	} else if (i < nchoice) {
		cfg.peer = choice_id[i];
		cfg_save();
	} else if (asked == DDW_LINK) {
		ui_edit_text("Its callsign", "Like ZL1ABC-7", "", 9, ED_CALL, "OK", call_done, NULL);
	} else {
		ui_edit_text("Its radio's DMR ID", "A number, like 5300123", "", 8, ED_PLAIN, "Next", id_done, NULL);
	}
}
static void to_ask(int way)
{
	static char sub[MENU_MAX][40];
	mitem_t it[MENU_MAX];
	int n = 0;
	asked = way;
	nchoice = 0;
	if (way == DDW_DMR) {
		for (int i = 0; i < PEOPLE; i++) {
			if (!cfg.who[i].id)
				continue;
			choice_id[n] = cfg.who[i].id;
			snprintf(choice[n], sizeof(choice[0]), "%s", cfg.who[i].name[0] ? cfg.who[i].name : "No name");
			n++;
		}
		app_lock();
		for (int i = 0; i < dmr.ncalls && n < MENU_MAX - 1; i++) {	// ... and those that have been heard
			bool there = false;
			for (int k = 0; k < n; k++)
				there |= choice_id[k] == dmr.calls[i].id;
			if (there)
				continue;
			choice_id[n] = dmr.calls[i].id;
			snprintf(choice[n++], sizeof(choice[0]), "%s", dmr.calls[i].call);
		}
		app_unlock();
		if (!n) {
			to_done(0, NULL);
			return;
		}
		for (int i = 0; i < n; i++) {
			snprintf(sub[i], sizeof(sub[0]), "DMR ID %lu", (unsigned long)choice_id[i]);
			it[i] = (mitem_t){ IC_STATIONS, choice[i], sub[i], choice_id[i] == cfg.peer ? MI_ON : 0 };
		}
	} else {
		snprintf(choice[n], sizeof(choice[0]), LK_ALL);
		it[n++] = (mitem_t){ IC_WORLD, "Everyone", "Text only: nobody confirms it", !strcmp(cfg.to, LK_ALL) ? MI_ON : 0 };
		app_lock();
		for (int i = 0; i < lnk.npeers && n < 12; i++) {
			snprintf(choice[n], sizeof(choice[0]), "%s", lnk.peer[i].call);
			snprintf(sub[n], sizeof(sub[0]), "Heard %u min ago", (unsigned)((hw_ms() - lnk.peer[i].ms) / 60000u));
			it[n] = (mitem_t){ IC_STATIONS, choice[n], sub[n], !strcmp(cfg.to, choice[n]) ? MI_ON : 0 };
			n++;
		}
		app_unlock();
		for (int i = 0; i < RECENT && cfg.recent[i][0] && n < MENU_MAX - 1; i++) {
			bool there = false;
			for (int k = 0; k < n; k++)
				there |= !strcmp(choice[k], cfg.recent[i]);
			if (there)
				continue;
			snprintf(choice[n], sizeof(choice[0]), "%s", cfg.recent[i]);
			it[n] = (mitem_t){ IC_CLOCK, choice[n], NULL, !strcmp(cfg.to, choice[n]) ? MI_ON : 0 };
			n++;
		}
	}
	nchoice = n;
	it[n++] = (mitem_t){ IC_EDIT, "Another", NULL, MI_LINE };
	ui_menu(way == DDW_DMR ? "The other station" : "Who is it for?", NULL, it, n, to_done, NULL);
}

// ---- What has been said ---------------------------------------------------------------------------------------------
enum { T_WRITE = 1, T_PHOTO, T_FILE, T_MSG };
#define FOOT 96
static int tw;				// which way's it is
static uint32_t seen_serial, newest;

static const char *cant(int way)	// why nothing can be written now, or NULL
{
	if (!on[way])
		return way == DDW_DMR ? "Turn DMR data on first" : "Turn the link on first";
	if (way == DDW_DMR ? !cfg.peer : !cfg.to[0])
		return way == DDW_DMR ? "Say which station first" : "Say who it is for first";
	return NULL;
}
static dd_msg_t *add(int way, int kind)	// (locked)
{
	dd_msg_t *m = dd_add(&box, way, true, kind, DDS_QUEUED, app_time(), hw_ms());
	if (!m)
		return NULL;
	m->told = true;
	if (way == DDW_DMR) {
		m->peer = cfg.peer;
		const char *c = dg_who(&dmr, cfg.peer);
		snprintf(m->call, sizeof(m->call), "%s", c ? c : "");
	} else {
		snprintf(m->call, sizeof(m->call), "%s", cfg.to);
	}
	return m;
}

static void to_end(void)
{
	talk.scroll = 1e6f;
	talk.content = 0;
}

static void written(const char *t, void *c)
{
	static EXT_BSS char u[2 * DD_TEXT + 4];
	(void)c;
	const char *why = cant(tw);
	if (!t[0])
		return;
	const int n = (int)d_to_utf8(u, sizeof(u), t);
	if (!why && n > W[tw].text)
		why = "That is too long for one message";
	if (why) {
		ui_toast("%s", why);
		return;
	}
	app_lock();
	dd_msg_t *m = add(tw, DDK_TEXT);
	if (m) {
		memcpy(m->text, u, (size_t)n + 1);
		m->bytes = (uint32_t)n;
	}
	app_unlock();
	if (!m)
		ui_toast("Too many are waiting to go");
	to_end();
}
static void write_one(const char *begun)
{
	char title[40], to[24];
	const char *why = cant(tw);
	if (why && on[tw]) {
		to_ask(tw);
		return;
	}
	if (why) {
		ui_toast("%s", why);
		return;
	}
	peer_text(tw, to, sizeof(to));
	snprintf(title, sizeof(title), "To %s", to);
	ui_edit_text(title, NULL, begun, W[tw].text, ED_TEXT, "Send", written, NULL);
}

// A photo: which, and then how much of it
static photo_id_t pic;
static bool from_photo;			// from the photo's own page
static void size_done(int i, void *c)
{
	(void)c;
	const char *why = cant(tw);
	if (why) {
		ui_toast("%s", why);
		return;
	}
	app_lock();
	dd_msg_t *m = add(tw, DDK_PHOTO);
	if (m) {
		m->most = W[tw].photo[i];
		snprintf(m->text, sizeof(m->text), "%s", pic.name);
		snprintf(m->file, sizeof(m->file), "%s/%s", pic.came ? "inbox" : "photos", pic.name);
	}
	app_unlock();
	if (!m)
		ui_toast("Too many are waiting to go");
	if (from_photo)
		dm_show(tw == DDW_DMR ? talk_dmr : talk_link);
	else
		ui_pop_to(&talk);
	to_end();
}
static void size_ask(const photo_id_t *id)
{
	static char sub[3][48];
	static const char *const name[3] = { "Small", "Medium", "Large" };
	mitem_t it[3];
	pic = *id;
	for (int i = 0; i < 3; i++) {
		char a[24];
		air_text(a, sizeof(a), takes(tw, W[tw].photo[i]));
		snprintf(sub[i], sizeof(sub[0]), "%u KB, about %s", (unsigned)(W[tw].photo[i] + 512) / 1024, a);
		it[i] = (mitem_t){ IC_PHOTO, name[i], sub[i], 0 };
	}
	ui_menu("How big?", "It is made as sharp as so many bytes let it be. The times are for when nothing is lost.", it, 3, size_done, NULL);
}
static void photo_picked(const photo_id_t *id)
{
	from_photo = false;
	size_ask(id);
}
const char *dm_data_way(int way, char *to, size_t n)
{
	char who[24];
	peer_text(way, who, sizeof(who));
	snprintf(to, n, who[0] ? "To %s" : "Say to whom first", who);
	return on[way] ? W[way].name : NULL;
}
void scr_dmdata_send(int way, const photo_id_t *id)
{
	tw = way;
	from_photo = true;
	if (cant(way) || (way == DDW_LINK && !strcmp(cfg.to, LK_ALL)))
		to_ask(way);
	else
		size_ask(id);
}
static void photo_ask(void)
{
	const char *why = cant(tw);
	if (!why && tw == DDW_LINK && !strcmp(cfg.to, LK_ALL))
		why = "A photo goes to one station: say which";
	if (why)
		ui_toast("%s", why);
	else
		scr_photos_pick("Which photo?", photo_picked);
}

static void put_photo(void *ctx, const uint16_t *px, int w, int h)
{
	const int *r = ctx;
	d_image(r[0] + (r[2] - w) / 2, r[1] + (r[3] - h) / 2, w, h, px, w);
	if (th_night)
		d_redden(r[0] + (r[2] - w) / 2, r[1] + (r[3] - h) / 2, w, h, RED_PHOTO);
}

// The line under a message: whom it is from, or to (over DMR there is but one), when, and what has become of it
static void line_text(const dd_msg_t *m, bool time, char *b, size_t n)
{
	char who[28] = "", when[24] = "", how[64];
	if (!m->out || m->way == DDW_LINK) {
		char w[24];
		who_text(w, sizeof(w), m);
		snprintf(who, sizeof(who), "%s%s", m->out ? "to " : "", w);
	}
	if (time)
		time_text(when, sizeof(when), m->utc);
	state_text(m, how, sizeof(how));
	snprintf(b, n, "%s%s%s%s%s", who, who[0] && when[0] ? "  " T_DOT "  " : "", when, (who[0] || when[0]) && how[0] ? "  " T_DOT "  " : "", how);
}

static void bubble(const dd_msg_t *m)
{
	static EXT_BSS char t[DD_TEXT + 8];
	const bool in = !m->out, bad = m->state == DDS_FAILED, pic_ = m->kind == DDK_PHOTO;
	char st[128], kb[16];
	photo_id_t id;
	line_text(m, true, st, sizeof(st));
	d_from_utf8(t, sizeof(t), (const uint8_t *)m->text, (int)strlen(m->text));
	int bw, h, th_ = 0, w = 0;
	const bool photo = pic_ && photo_at(m->file, &id) && (m->out || m->state == DDS_CAME);
	const int pw = 400, ph = 225, sw = d_textw(&f24, st);
	if (photo) {
		bw = pw + 24;
		h = ph + f24.line + 30;
	} else if (m->kind == DDK_TEXT) {
		const int max = 380, tw_ = d_textw(&f28, t);
		w = tw_ < max ? tw_ : max;
		th_ = d_wrap(&f28, 0, 0, w, t, 0, 0, false, false);
		bw = (w > sw ? w : sw) + 40;
		h = th_ + f24.line + 26;
	} else {				// a file, or a photo that isn't all here
		kb_text(kb, sizeof(kb), m->orig ? m->orig : m->bytes);
		w = m->orig || m->bytes ? d_textw(&f24, kb) + 14 : 0;
		bw = d_textw(&f28, t) + 84 + w;
		bw = (bw > sw + 40 ? bw : sw + 40) + 2;
		h = 58 + f24.line + 24;
	}
	bw = bw > UI_W - 30 ? UI_W - 30 : bw;
	if (sw > bw - 36)			// (how far it is matters more than when it was)
		line_text(m, false, st, sizeof(st));
	const int x = in ? UI_SIDE : UI_SIDE + UI_W - bw, y = ui_y();
	if (ui_visible(y, h)) {
		const bool down = ui_down(T_MSG, (int)m->id);
		const uint16_t bg = down ? th.press : bad ? d_mix(th.card, th.warn, 5) : in ? th.card : th.acc, fg = in || bad ? th.fg : th.accfg;
		const uint16_t dim = bad ? th.warn : in ? th.dim : d_mix(th.acc, th.accfg, 25);
		d_round(x, y, bw, h, 22, bg);
		if (photo) {
			int r[4] = { x + 12, y + 12, pw, ph };
			const int got = photo_thumb(&id, pw, ph, true, put_photo, r);
			if (got != PIC_HERE) {
				d_fill(r[0], r[1], pw, ph, th.panel);
				d_icon(IC_PHOTO, 64, r[0] + pw / 2 - 32, r[1] + ph / 2 - 48, th.dim);
				if (got == PIC_NONE)
					d_text_c(&f24, r[0] + pw / 2, r[1] + ph / 2 + 22, "It isn't here any more", th.dim);
			}
			ui_corners(r[0], r[1], pw, ph, 14, bg);
			d_text_fit(&f24, x + 20, y + 16 + ph, bw - 36, st, dim);
		} else if (m->kind == DDK_TEXT) {
			d_wrap(&f28, x + 20, y + 10, w, t, fg, 0, false, true);
			d_text_fit(&f24, x + 20, y + 14 + th_, bw - 30, st, dim);
		} else {
			d_icon(pic_ ? IC_PHOTO : IC_LIST, 40, x + 14, y + 12, fg);
			d_text_fit(&f28, x + 64, y + 14, bw - 84 - w, t, fg);
			if (w)
				d_text(&f24, x + bw - 6 - w, y + 18, kb, dim);
			d_text_fit(&f24, x + 20, y + 62, bw - 36, st, dim);
		}
		ui_zone(T_MSG, (int)m->id, x, y, bw, h, 0);	// (by its own number: its place on the screen isn't its for long)
	}
	ui_space(h + 10);
}

static void talk_draw(scr_t *s)
{
	(void)s;
	static EXT_BSS dd_msg_t m;
	int n = 0;
	for (int i = 0;; i++) {			// a copy of each: the cable's task isn't kept waiting while they are drawn
		app_lock();
		while (i < box.n && box.m[i].way != tw)
			i++;
		const bool more = i < box.n;
		if (more)
			m = box.m[i];
		app_unlock();
		if (!more)
			break;
		n++;
		bubble(&m);
	}
	if (!n) {
		ui_space(30);
		ui_para(on[tw] ? "Nothing yet." : tw == DDW_DMR ? "Nothing yet. DMR data is off: turn it on, on the page before this one." : "Nothing yet. The link is off: turn it on, on the page before this one.");
	}
}
static void talk_foot(scr_t *s, int y)
{
	(void)s;
	const int x = UI_SIDE, w = UI_W - 2 * 82;
	char b[48], to[24];
	peer_text(tw, to, sizeof(to));
	if (to[0])
		snprintf(b, sizeof(b), "Write to %s", !strcmp(to, "Everyone") ? "everyone" : to);
	else
		snprintf(b, sizeof(b), "Say who it is for");
	d_round(x, y + 14, w, 68, 34, ui_down(T_WRITE, 0) ? th.press : th.card);
	d_frame(x, y + 14, w, 68, 34, 2, th.line);
	d_text_fit(&f28, x + 28, y + 30, w - 50, b, th.dim);
	ui_zone(T_WRITE, 0, x, y, w, FOOT, 0);
	static const uint8_t ic[2] = { IC_PHOTO, IC_LIST };
	static const int ids[2] = { T_PHOTO, T_FILE };
	for (int i = 0; i < 2; i++) {
		const int bx = x + w + 12 + i * 82;
		d_disc((float)bx + 36, (float)y + 48, 34, ui_down(ids[i], 0) ? th.press : th.card);
		d_icon(ic[i], 48, bx + 12, y + 24, th_night ? th.fg : th.acc);
		ui_zone(ids[i], 0, bx - 4, y, 82, FOOT, 0);
	}
}

// One of them, tapped: what is known of it, and what can be done
static uint32_t open_id;
enum { M_LOOK, M_ANSWER, M_AGAIN, M_STOP, M_DELETE };
static uint8_t acts[8];
static void really_delete(void *c)
{
	(void)c;
	app_lock();
	dd_delete(&box, open_id);
	app_unlock();
	sweep_due = true;
	photo_poke();
}
static void send_again(void)
{
	static EXT_BSS dd_msg_t was;
	app_lock();
	const dd_msg_t *old = dd_get(&box, open_id);
	const bool there = old && old->out && dd_over(old);
	if (there)
		was = *old;
	app_unlock();
	if (!there)
		return;
	if (!on[was.way]) {
		ui_toast("%s", was.way == DDW_DMR ? "Turn DMR data on first" : "Turn the link on first");
		return;
	}
	app_lock();
	dd_delete(&box, was.id);
	dd_msg_t *m = dd_add(&box, was.way, true, was.kind, DDS_QUEUED, app_time(), hw_ms());
	if (m) {				// (its file is this one's now)
		m->told = true;
		m->peer = was.peer;
		m->most = was.most;
		m->bytes = was.bytes;
		m->orig = was.orig;
		m->w = was.w;
		m->h = was.h;
		memcpy(m->call, was.call, sizeof(m->call));
		memcpy(m->text, was.text, sizeof(m->text));
		memcpy(m->file, was.file, sizeof(m->file));
	}
	app_unlock();
	to_end();
}
static void look_open(const photo_id_t *id);
static void msg_done(int i, void *c)
{
	(void)c;
	photo_id_t id;
	char file[sizeof(((dd_msg_t *)0)->file)] = "", call[12] = "";
	app_lock();
	const dd_msg_t *m = dd_get(&box, open_id);
	if (m) {
		memcpy(file, m->file, sizeof(file));
		memcpy(call, m->call, sizeof(call));
	}
	const uint32_t peer = m ? m->peer : 0;
	app_unlock();
	if (!m)
		return;
	switch (acts[i]) {
	case M_LOOK:
		if (!photo_at(file, &id))
			break;
		if (id.came == PHOTO_WENT)
			look_open(&id);
		else
			scr_photo_open(&id);
		break;
	case M_ANSWER:
		if (tw == DDW_LINK) {
			to_link(call);
		} else {
			cfg.peer = peer;
			cfg_save();
		}
		write_one("");
		break;
	case M_AGAIN: send_again(); break;
	case M_STOP:
		app_lock();
		if (tw == DDW_DMR)
			dg_stop(&dmr, open_id);
		else
			lk_stop(&lnk, open_id);
		app_unlock();
		break;
	case M_DELETE: ui_confirm("Delete it from this list? A photo or a file that came stays where it is.", "Delete", true, really_delete, NULL); break;
	default: break;
	}
}
static void msg_open(uint32_t id)
{
	static EXT_BSS dd_msg_t m;
	static char note[400];
	char who[24], title[64], a[24], kb[16], when[24];
	mitem_t it[6];
	int n = 0;
	size_t k = 0;
	photo_id_t pid;
	app_lock();
	const dd_msg_t *in = dd_get(&box, id);
	if (in)
		m = *in;
	app_unlock();
	if (!in)
		return;
	open_id = id;
	who_text(who, sizeof(who), &m);
	snprintf(title, sizeof(title), "%s %s", m.out ? "To" : "From", who);
	note[0] = 0;
#define SAY(...) do { if (k < sizeof(note)) k += (size_t)snprintf(note + k, sizeof(note) - k, __VA_ARGS__); } while (0)
	time_text(when, sizeof(when), m.utc);
	if (when[0])
		SAY("%s. ", when);
	if (m.kind != DDK_TEXT) {
		char name[DD_NAME + 8];
		d_from_utf8(name, sizeof(name), (const uint8_t *)m.text, (int)strlen(m.text));
		kb_text(kb, sizeof(kb), m.orig ? m.orig : m.bytes);
		SAY("%s", name);
		if (m.orig || m.bytes)
			SAY(", %s", kb);
		if (m.w)
			SAY(", %u x %u", m.w, m.h);
		SAY(". ");
	}
	if (m.out && m.air_ms) {
		air_text(a, sizeof(a), m.air_ms);
		SAY("On the air for %s. ", a);
	}
	switch (m.state) {
	case DDS_QUEUED: SAY("It waits for its turn, and for the radio to be ready."); break;
	case DDS_THERE:
		SAY("%s", m.rcpt == DDR_NONE ? "The radio there acknowledged all of it. No answer came from the station itself: it may be off, not have its DMR data on, or be of "
					       "another callsign." : "The radio there acknowledged all of it. The station's own answer is to come.");
		break;
	case DDS_RECEIVED: SAY("%s", m.way == DDW_DMR ? "The other station says it has all of it." : "The radio there acknowledged every block."); break;
	case DDS_SENT: SAY("It went to everyone: nobody acknowledges that."); break;
	case DDS_FAILED: SAY("%s.", m.why); break;
	case DDS_CAME:
		if (m.file[0] && m.kind != DDK_PHOTO)
			SAY("It is in %s%s.", m.file, hw_sd_ok() ? " on the card" : "");
		break;
	default: break;
	}
#undef SAY
	if (m.kind == DDK_PHOTO && photo_at(m.file, &pid) && (m.out || m.state == DDS_CAME)) {
		acts[n] = M_LOOK;
		it[n++] = (mitem_t){ IC_PHOTO, "Look at it", NULL, 0 };
	}
	if (!m.out) {
		acts[n] = M_ANSWER;
		it[n++] = (mitem_t){ IC_REPLY, "Answer", NULL, 0 };
	}
	if (m.out && (m.state == DDS_FAILED || (m.state == DDS_THERE && m.rcpt == DDR_NONE) || m.state == DDS_SENT)) {
		acts[n] = M_AGAIN;
		it[n++] = (mitem_t){ IC_SEND, "Send it again", NULL, 0 };
	}
	if (!dd_over(&m)) {
		acts[n] = M_STOP;
		it[n++] = (mitem_t){ IC_STOP, "Stop", NULL, MI_WARN };
	} else {
		acts[n] = M_DELETE;
		it[n++] = (mitem_t){ IC_TRASH, "Delete", NULL, MI_WARN };
	}
	ui_menu(title, note, it, n, msg_done, NULL);
}

static void clear_all(void *c)
{
	(void)c;
	app_lock();
	dd_clear(&box, tw);
	app_unlock();
	sweep_due = true;
	photo_poke();
}
static void talk_menu_done(int i, void *c)
{
	(void)c;
	if (i == 0)
		to_ask(tw);
	else
		ui_confirm("Clear all of these? Photos and files that came stay where they are.", "Clear", true, clear_all, NULL);
}
static void talk_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case T_WRITE: write_one(""); break;
	case T_PHOTO: photo_ask(); break;
	case T_FILE: {
		const char *why = cant(tw);
		if (!why && tw == DDW_LINK && !strcmp(cfg.to, LK_ALL))
			why = "A file goes to one station: say which";
		if (why) {
			ui_toast("%s", why);
			break;
		}
		dm_files_pick("Which file?", NULL, NULL, 0, NULL);
		break;
	}
	case T_MSG: msg_open((uint32_t)arg); break;
	case UI_ACT0: {
		app_lock();
		bool some = false;
		for (int i = 0; i < box.n; i++)
			some |= box.m[i].way == tw && dd_over(&box.m[i]);
		app_unlock();
		const mitem_t it[2] = { { IC_STATIONS, "Who it is for", NULL, 0 }, { IC_TRASH, "Clear them all", NULL, (uint8_t)(MI_WARN | (some ? 0 : MI_OFF)) } };
		ui_menu("Messages", NULL, it, 2, talk_menu_done, NULL);
		break;
	}
	default: break;
	}
}
static bool talk_key(scr_t *s, const hw_key_t *k)
{
	(void)s;
	const char *t = ui_types(k);
	if (!t || k->key == ' ')
		return false;
	write_one(t);
	return true;
}
static void talk_tick(scr_t *s)
{
	static uint32_t photos;
	app_lock();
	const uint32_t serial = box.serial;
	uint32_t last = 0;
	for (int i = 0; i < box.n; i++)
		if (box.m[i].way == tw)
			last = box.m[i].id;
	if (ui_shown(s) && !ui_asleep())
		dd_read(&box, tw);
	app_unlock();
	if (last != newest) {			// another one: down to it
		newest = last;
		s->scroll = 1e6f;
		s->content = 0;
		ui_dirty();
	}
	if (serial != seen_serial || photo_serial() != photos) {
		seen_serial = serial;
		photos = photo_serial();
		ui_dirty();
	}
}
static void talk_show(scr_t *s)
{
	(void)s;
	dm32_watch(tw == DDW_DMR ? DMW_DG : DMW_LK);
}
static void talk_open(int way)
{
	static scr_t *const both = &talk;
	tw = way;
	newest = 0;
	both->title = W[way].name;
	if (ui_top() != both)
		ui_push(both);
	to_end();
	ui_mark(T_WRITE, 0);
}
static void talk_dmr(void) { talk_open(DDW_DMR); }
static void talk_link(void) { talk_open(DDW_LINK); }

// ---- A photo of ours, as the other station has it ---------------------------------------------------------------------
static photo_id_t looked;
static void look_draw(scr_t *s)
{
	(void)s;
	int x, y, w, h;
	ui_body(&x, &y, &w, &h);
	int r[4] = { x, y, w, h };
	photo_view(&looked, w, h, 0);
	const int got = photo_view_draw(put_photo, r);
	if (got != PIC_HERE)
		d_text_c(&f28, x + w / 2, y + h / 2 - 16, got == PIC_NONE ? "It isn't here any more" : "", th.dim);
}
static void look_tick(scr_t *s)
{
	(void)s;
	static uint32_t photos;
	if (photo_serial() != photos) {
		photos = photo_serial();
		ui_dirty();
	}
}
static void look_close(scr_t *s)
{
	(void)s;
	photo_view(NULL, 0, 0, 0);
}
static void look_open(const photo_id_t *id)
{
	looked = *id;
	ui_push(&look);
}

// ---- A file to send ---------------------------------------------------------------------------------------------------
static void (*picked)(const char *name);	// it is for something else than a message: whoever asked has it
static const char *picked_note, *picked_ends;
static uint32_t picked_most;
void dm_files_pick(const char *title, const char *note, const char *ends, uint32_t most, void (*cb)(const char *name))
{
	picked = cb;
	picked_ends = ends;
	picked_most = most ? most : READ_MOST;
	picked_note = note;
	files.title = title;
	nlisted = -1;
	list_due = true;
	photo_poke();
	ui_push(&files);
}
static bool ends_so(const char *name)
{
	const size_t n = strlen(name), k = picked_ends ? strlen(picked_ends) : 0;
	return n >= k && !strcasecmp(name + n - k, picked_ends ? picked_ends : "");
}
static void files_draw(scr_t *s)
{
	(void)s;
	char kb[16];
	const int n = nlisted;
	if (n < 0) {
		ui_para("Reading inbox/ ..");
		return;
	}
	if (picked && picked_ends) {
		snprintf(kb, sizeof(kb), "%s", picked_ends);
		int k = 0;
		for (int i = 0; i < n; i++)
			k += ends_so(listed[i].name);
		if (!k) {
			char t[80];
			snprintf(t, sizeof(t), "There is no %s file in inbox/.", kb);
			ui_para(t);
			ui_note(picked_note);
			return;
		}
	}
	if (!n)
		ui_para("There are no files in inbox/. What other stations send is there, and what the P4 writes: a day of the DM-32UV's track as a GPX file, a "
			"packet terminal's text. A card's inbox folder can have others put in it.");
	else
		ui_card();
	for (int i = 0; i < n; i++) {
		if (picked && !ends_so(listed[i].name))
			continue;
		kb_text(kb, sizeof(kb), listed[i].size);
		// what is packed may get much smaller: only one that never could be small enough is left out
		const bool big = listed[i].size > (picked ? picked_most : tw == DDW_DMR ? (uint32_t)READ_MOST : (uint32_t)W[tw].file) || !listed[i].size;
		ui_row(1, i, &(row_t){ .icon = IC_LIST, .label = listed[i].name, .value = kb, .flags = (uint16_t)(big ? R_OFF : R_NEXT) });
	}
	if (n)
		ui_card_end();
	ui_note(picked ? picked_note : tw == DDW_DMR ? "16 KB is the most, once it is packed: a GPX file or a text packs to a fraction of its size. That is about 2 minutes on the air." :
				"10 KB is the most: that is about 2 minutes on the air.");
}
static int file_at;
static void file_yes(void *c)
{
	(void)c;
	const char *why = cant(tw);
	if (why) {
		ui_toast("%s", why);
		return;
	}
	app_lock();
	dd_msg_t *m = add(tw, DDK_FILE);
	if (m) {
		snprintf(m->text, sizeof(m->text), "%.*s", DD_NAME, listed[file_at].name);
		snprintf(m->file, sizeof(m->file), "inbox/%s", listed[file_at].name);
		m->orig = listed[file_at].size;
	}
	app_unlock();
	if (!m)
		ui_toast("Too many are waiting to go");
	ui_pop_to(&talk);
	to_end();
}
static void files_tap(scr_t *s, int id, int arg)
{
	(void)s;
	char b[160], to[24];
	if (id != 1 || arg >= nlisted)
		return;
	if (picked) {
		picked(listed[arg].name);
		return;
	}
	file_at = arg;
	peer_text(tw, to, sizeof(to));
	snprintf(b, sizeof(b), "Send %.80s to %s?", listed[arg].name, to);
	ui_confirm(b, "Send", false, file_yes, NULL);
}

// ---- Trying the link, over DMR ---------------------------------------------------------------------------------------
enum { Y_SHORT = 1, Y_SPEED, Y_STOP };
static void test_draw(scr_t *s)
{
	(void)s;
	char to[24], a[24], b[24], t[80], v[200] = "";
	app_lock();
	const dg_test_t x = dmr.test;
	app_unlock();
	const bool going = x.state >= DGT_QUEUED && x.state <= DGT_WAITING;
	peer_text(DDW_DMR, to, sizeof(to));
	if (!dm_trouble(false))
		return;
	dmr_card();
	if (x.state != DGT_NONE) {
		const char *head = x.state == DGT_QUEUED ? "Waiting for the radio" : x.state == DGT_RUNNING ? "Sending" : x.state == DGT_WAITING ? "The other radio has it" :
				   x.state == DGT_FAILED ? "It didn't get through" : x.speed ? "The speed" : "The link works";
		size_t k = 0;
		t[0] = 0;
#define SAY(...) do { if (k < sizeof(v)) k += (size_t)snprintf(v + k, sizeof(v) - k, __VA_ARGS__); } while (0)
		if (x.state == DGT_RUNNING && x.speed) {
			SAY("%u of %u pieces acknowledged.", x.acked, x.pieces);
		} else if (x.state == DGT_FAILED) {
			SAY("%s.", x.why);
		} else if (x.state == DGT_DONE || x.state == DGT_WAITING) {
			snprintf(a, sizeof(a), "%.1f s", (double)x.ack_ms / 1000.0);
			if (x.speed)
				SAY("%u bytes in %s: %lu bytes a second. ", x.bytes, a, (unsigned long)(x.ack_ms ? (uint64_t)x.bytes * 1000u / x.ack_ms : 0));
			else
				SAY("The other radio acknowledged it in %s. ", a);
			if (x.air_ms) {
				air_text(b, sizeof(b), x.air_ms);
				SAY("%s on the air. ", b);
			}
			if (x.rcpt >= 0 && x.speed)
				SAY("The station there got %d of %u pieces.", x.rcpt, x.pieces);
			else if (x.rcpt >= 0)
				SAY("Its station answered %.1f s later.", (double)x.rcpt_ms / 1000.0);
			else if (x.state == DGT_DONE)
				SAY("The station there didn't answer: it may be off, or of another callsign.");
		}
#undef SAY
		dm_notice(x.state == DGT_FAILED ? IC_WARN : going ? IC_CLOCK : IC_CHECK, head, v[0] ? v : NULL, x.state == DGT_FAILED);
	}
	ui_card();
	ui_row(Y_SHORT, 0, &(row_t){ .icon = IC_REFRESH, .label = "Is it there?", .sub = "One short piece", .flags = (uint16_t)(R_NEXT | (going ? R_OFF : 0)) });
	ui_row(Y_SPEED, 0, &(row_t){ .icon = IC_CLOCK, .label = "How fast is it?", .sub = "5.5 KB, some 45 s on the air", .flags = (uint16_t)(R_NEXT | (going ? R_OFF : 0)) });
	ui_card_end();
	if (going) {
		static const char *const w[1] = { "Stop" };
		static const uint8_t ic[1] = { IC_STOP };
		ui_buttons(Y_STOP, w, ic, 1, -1);
	}
	snprintf(t, sizeof(t), "To %s. A Tropo Pi or a P4 there, with its DMR data on, answers for itself too.", to[0] ? to : "nobody yet");
	ui_note(t);
}
static void test_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == Y_STOP) {
		app_lock();
		dg_try_stop(&dmr);
		app_unlock();
		return;
	}
	if (id != Y_SHORT && id != Y_SPEED)
		return;
	if (on[DDW_DMR] && !cfg.peer) {
		to_ask(DDW_DMR);
		return;
	}
	app_lock();
	const char *why = dg_try(&dmr, id == Y_SPEED, cfg.peer);
	app_unlock();
	if (why)
		ui_toast("%s", why);
}

// ---- Who is on the link ----------------------------------------------------------------------------------------------
static void heard_draw(scr_t *s)
{
	(void)s;
	static lk_peer_t p[LK_PEERS];
	static int n;
	char a[24], b[64];
	if (ui_piece() != 1) {
		app_lock();
		n = lnk.npeers;
		memcpy(p, lnk.peer, sizeof(p));
		app_unlock();
	}
	if (!n) {
		ui_para(on[DDW_LINK] ? "Nobody yet. Whoever sends anything on the link's channel shows here." : "The link is off.");
		return;
	}
	ui_card();
	for (int i = 0; i < n; i++) {
		const uint32_t s_ = (hw_ms() - p[i].ms) / 1000u;
		if (s_ < 60)
			snprintf(a, sizeof(a), "Now");
		else
			snprintf(a, sizeof(a), s_ < 5400 ? "%u min ago" : "%u h ago", s_ < 5400 ? (unsigned)(s_ / 60) : (unsigned)(s_ / 3600));
		snprintf(b, sizeof(b), "Up to %s", lk_level(p[i].top));
		ui_row(1, i, &(row_t){ .icon = IC_STATIONS, .label = p[i].call, .sub = b, .value = a, .flags = R_NEXT });
	}
	ui_card_end();
	ui_note("How fast each could go with a radio as fast as its own. To this one everything goes at the slow level. A tap writes to one.");
}
static void heard_tap(scr_t *s, int id, int arg)
{
	(void)s;
	char call[12] = "";
	app_lock();
	if (id == 1 && arg < lnk.npeers)
		memcpy(call, lnk.peer[arg].call, sizeof(lnk.peer[arg].call));
	app_unlock();
	if (!call[0])
		return;
	to_link(call);
	talk_open(DDW_LINK);
}

// ---- Behind every screen ---------------------------------------------------------------------------------------------
void dm_data_start(void)
{
	static const dg_io_t gio = { io_ms, io_utc, dg_mail };
	static const lk_io_t lio = { io_ms, io_utc, io_rnd, lk_mail, dm_mail_posted };
	static const dm_dg_io_t dio = { .radio = dg_is, .busy = dg_some, .soon = dg_soon, .next = dg_give, .handed = dg_took, .refused = dg_no, .ended = dg_end,
					.heard = dg_hear, .over = dg_gone, .tick = dg_time };
	static const dm_lk_io_t kio = { .radio = lk_is, .busy = lk_some, .coming = lk_comes, .next = lk_give, .taken = lk_took, .refused = lk_no, .ended = lk_end,
					.header = lk_head, .block = lk_piece, .over = lk_gone, .tick = lk_time };
	if (started)
		return;
	started = true;
	cfg_load();
	for (int old = 0; old < 2; old++) {
		int n = 0;
		uint8_t *b = dm_keep_read(KEEP_FILE, old, DD_BYTES, &n);
		const bool ok = b && dd_unpack(&box, b, n, "The P4 was switched off");
		free(b);
		if (ok)
			break;
	}
	kept = sum();
	dg_init(&dmr, &gio, &box, hw_rand());
	lk_init(&lnk, &lio, &box);
	dm32_dg_io(&dio);
	dm32_lk_io(&kio);
	photo_also(work);
	sweep_due = true;
}

void dm_data_poll(void)
{
	static uint32_t serial, save_at;
	static bool save_wait;
	if (!started)
		return;
	app_lock();
	const bool files_ = dg_wants(&dmr) || lk_wants(&lnk) || dg_came(&dmr) >= 0 || lk_came(&lnk) >= 0, moved = box.serial != serial || dmr.moved || lnk.moved;
	const bool changed = moved && sum() != kept;
	serial = box.serial;
	dmr.moved = lnk.moved = false;
	char who[24] = "", what[80] = "";
	int way = -1;
	for (int i = 0; i < box.n && moved; i++) {	// what has come and nobody has been told of
		dd_msg_t *m = &box.m[i];
		if (m->out || m->told || m->state != DDS_CAME)
			continue;
		m->told = true;
		if (m->read || (ui_shown(&talk) && tw == m->way && !ui_asleep()))
			continue;
		way = m->way;
		who_text(who, sizeof(who), m);
		if (m->kind == DDK_TEXT)
			d_from_utf8(what, sizeof(what), (const uint8_t *)m->text, (int)strlen(m->text));
		else
			snprintf(what, sizeof(what), "%s: %.50s", m->kind == DDK_PHOTO ? "A photo" : "A file", m->text);
	}
	app_unlock();
	if (files_ || sweep_due)
		photo_poke();
	if (way >= 0) {
		for (char *p = what; *p; p++)
			*p = *p == '\n' ? ' ' : *p;
		ui_banner(IC_MESSAGE, who, what, way == DDW_DMR ? dm_data_dmr : dm_data_link);
		if (P4.buzz)
			hw_buzz(120);
	}
	if (moved)
		ui_dirty();
	if (changed && !save_wait) {		// written down a moment after it changes
		save_wait = true;
		save_at = hw_ms() + 1500u;
	}
	if (save_wait && (int32_t)(hw_ms() - save_at) >= 0) {
		app_lock();
		save_wait = sum() != kept;
		app_unlock();
		save_at = hw_ms() + 20000u;	// (looked at again then: it may not have been possible)
		if (save_wait) {
			save_due = true;
			photo_poke();
		}
	}
}

void dm_data_dmr(void) { dm_show(talk_dmr); }
void dm_data_link(void) { dm_show(talk_link); }
int dm_data_new(void)
{
	app_lock();
	const int n = started ? dd_unread(&box, DDW_DMR) + dd_unread(&box, DDW_LINK) : 0;
	app_unlock();
	return n;
}
void dm_data_row(int id, int way)
{
	char b[24] = "";
	app_lock();
	const int n = dd_unread(&box, way);
	app_unlock();
	if (n)
		snprintf(b, sizeof(b), "%d new", n);
	else if (on[way])
		snprintf(b, sizeof(b), "On");
	ui_row(id, way, &(row_t){ .icon = W[way].icon, .label = W[way].name, .value = b, .flags = (uint16_t)(R_NEXT | (n ? R_BADGE | R_STRONG : 0)) });
}
void dm_data_open(int way) { ui_push(&home[way]); }

static scr_t home[DDW_N] = {
	{ .title = "DMR data", .draw = home_draw, .tap = home_tap, .tick = slow_tick, .show = home_show },
	{ .title = "70 cm link", .draw = home_draw, .tap = home_tap, .tick = slow_tick, .show = home_show },
};
static scr_t talk = { .title = "", .draw = talk_draw, .tap = talk_tap, .tick = talk_tick, .show = talk_show, .key = talk_key, .foot_h = FOOT, .foot = talk_foot,
		      .act = { IC_MORE } };
static scr_t test = { .title = "Test the link", .draw = test_draw, .tap = test_tap, .tick = slow_tick, .show = home_show };
static scr_t heard = { .title = "On the link", .draw = heard_draw, .tap = heard_tap, .tick = slow_tick };
static scr_t files = { .title = "Which file?", .draw = files_draw, .tap = files_tap };
static scr_t look = { .title = "As it went", .draw = look_draw, .tick = look_tick, .close = look_close, .flags = SCR_PLAIN };
