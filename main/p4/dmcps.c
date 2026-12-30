// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the codeplugs that are kept here, and what is done with the radio's (dmcps.h). Each backup is a file of its own in
// the P4's own flash, cplug/<number>.cp: whose it is, when and why it was made, and the codeplug packed; what is being edited is one
// more, with what it was made of. Files are read and written by the task that writes the photos; the cable's does what is asked of it a
// block at a time (dm32_cps.c); this puts the two in order, and never has the radio written to before its own is in its file
#include "dmcps.h"
#include "pack.h"
#include "../inbox.h"
#include "photo.h"
#include "dmtrk.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOOK_AFTER_MS	6000u		// a radio that has been found has other things asked of it first
#define LOOK_MS		600000u		// ... and then it is looked at again so often
#define EDITS_ID	0u		// the number of the file with the edits
#define FILE_MOST	(2 * CP_SIZE + 4096u)
#define FLAT		0x120000u	// a codeplug as the editors on a computer have it: all of the radio's, and 0xFF where there is nothing
#define FLAT_LEAST	0xAF000u

static bool started;
static cps_now_t N;
static cps_job_t J;
static uint8_t *radio_, *base, *mine, *with_radio;	// the radio's as it was last read; what the edits were made in; and with them in it; the cable's
static char radio_uid[26];		// whose radio_ is, "" nobody's
static uint32_t radio_utc, looked_ms, found_ms;
static bool looked;			// since that radio was found
static bool radio_moved;		// it isn't known any more what it has: a write that wasn't followed to its end

static void changed(void)
{
	N.serial++;
	ui_dirty();
}
static bool room(void)			// for all of them: half a megabyte of the PSRAM, once it is wanted
{
	if (!with_radio) {
		uint8_t *all = web_or_give(4u * CP_SIZE);
		if (!all)
			return false;
		radio_ = all;
		base = all + CP_SIZE;
		mine = all + 2u * CP_SIZE;
		with_radio = all + 3u * CP_SIZE;
	}
	return true;
}

// ---- The list of backups: under the lock, as the files' task looks at it too ------------------------------------------------
static EXT_BSS cb_t cb[CB_MOST];	// the oldest first
static int ncb;
static uint32_t next_id = 1;
static volatile bool sweep_due;

int cb_count(void) { return ncb; }
bool cb_at(int i, cb_t *b)
{
	app_lock();
	const bool ok = i >= 0 && i < ncb;
	if (ok)
		*b = cb[ncb - 1 - i];
	app_unlock();
	return ok;
}
bool cb_get(uint32_t id, cb_t *b)
{
	for (int i = 0; cb_at(i, b); i++)
		if (b->id == id)
			return true;
	return false;
}
static void take_out(int i)
{
	memmove(&cb[i], &cb[i + 1], sizeof(cb[0]) * (size_t)(ncb - i - 1));
	ncb--;
	sweep_due = true;
}
void cb_delete(uint32_t id)
{
	app_lock();
	for (int i = 0; i < ncb; i++)
		if (cb[i].id == id) {
			take_out(i);
			break;
		}
	app_unlock();
	changed();
	photo_poke();
}
static void add(const cb_t *b)		// one more; of that radio's the oldest go, and of all of them (with the lock held)
{
	int of_it = 1, first = -1;
	for (int i = 0; i < ncb; i++)
		if (!strcmp(cb[i].uid, b->uid)) {
			of_it++;
			if (first < 0)
				first = i;
		}
	if (of_it > CB_KEEP)
		take_out(first);
	if (ncb == CB_MOST)
		take_out(0);
	cb[ncb++] = *b;
}

// ---- Files ------------------------------------------------------------------------------------------------------------------------
#define MAGIC "TPC1"
typedef struct {			// the beginning of each. What follows it: so many bytes that are packed, an image or two of them
	char magic[4];
	uint32_t utc, dmr_id, crc, n;
	uint16_t channels, zones;
	uint8_t reason, images, file, spare;
	char uid[26], name[9], firmware[20], end;
} head_t;

static bool path_of(uint32_t id, char *p, size_t n)
{
	const char *r = hw_flash_root();
	return r && snprintf(p, n, "%s/cplug/%lu.cp", r, (unsigned long)id) < (int)n;
}
static bool file_write(uint32_t id, const cb_t *b, const uint8_t *img, int images, bool from_file)	// first beside it, then in its place
{
	char path[128], tmp[132];
	size_t n = 0;
	head_t h = { .utc = b->utc, .dmr_id = b->dmr_id, .channels = b->channels, .zones = b->zones, .reason = b->reason, .images = (uint8_t)images, .file = from_file };
	if (!path_of(id, path, sizeof(path)))
		return false;
	snprintf(tmp, sizeof(tmp), "%s", path);
	*strrchr(tmp, '/') = 0;
	mkdir(tmp, 0775);
	snprintf(tmp, sizeof(tmp), "%.*s.new", (int)(strlen(path) - 3), path);
	uint8_t *z = pack_bytes(img, (size_t)images * CP_SIZE, NULL, 0, &n);
	if (!z)
		return false;
	memcpy(h.magic, MAGIC, 4);
	h.n = (uint32_t)n;
	h.crc = cp_crc(img, (uint32_t)images * CP_SIZE);
	memcpy(h.uid, b->uid, sizeof(h.uid));
	memcpy(h.name, b->name, sizeof(h.name));
	memcpy(h.firmware, b->firmware, sizeof(h.firmware));
	FILE *f = fopen(tmp, "wb");
	bool ok = f && fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(z, 1, n, f) == n;
	if (f)
		ok = fclose(f) == 0 && ok;
	free(z);
	if (!ok) {
		if (f)
			remove(tmp);
		return false;
	}
	remove(path);
	return rename(tmp, path) == 0;
}
static bool head_of(FILE *f, head_t *h)
{
	return fread(h, 1, sizeof(*h), f) == sizeof(*h) && !memcmp(h->magic, MAGIC, 4) && h->images >= 1 && h->images <= 2 && h->n && h->n < FILE_MOST && !h->uid[sizeof(h->uid) - 1] &&
	       !h->name[sizeof(h->name) - 1] && !h->firmware[sizeof(h->firmware) - 1];
}
static void to_cb(cb_t *b, uint32_t id, const head_t *h)
{
	memset(b, 0, sizeof(*b));
	b->id = id;
	b->utc = h->utc;
	b->dmr_id = h->dmr_id;
	b->channels = h->channels;
	b->zones = h->zones;
	b->reason = h->reason < CBR_N ? h->reason : 0;
	memcpy(b->uid, h->uid, sizeof(b->uid));
	memcpy(b->name, h->name, sizeof(b->name));
	memcpy(b->firmware, h->firmware, sizeof(b->firmware));
}
static uint8_t *file_read(uint32_t id, head_t *h)	// from malloc, h->images of them. NULL: it isn't there, or is damaged
{
	char path[128];
	FILE *f = path_of(id, path, sizeof(path)) ? fopen(path, "rb") : NULL;
	if (!f && path_of(id, path, sizeof(path))) {	// (switched off between the two steps of writing it)
		snprintf(path + strlen(path) - 3, 8, ".new");
		f = fopen(path, "rb");
	}
	uint8_t *z = NULL, *b = NULL;
	size_t n = 0;
	if (f && head_of(f, h) && (z = malloc(h->n)) != NULL && fread(z, 1, h->n, f) == h->n)
		b = pack_open(z, h->n, NULL, 0, h->images * CP_SIZE, &n);
	if (f)
		fclose(f);
	free(z);
	if (b && (n != h->images * CP_SIZE || cp_crc(b, (uint32_t)n) != h->crc)) {
		free(b);
		b = NULL;
	}
	return b;
}

// What the files' task is asked to do, and what it brings: one of each at a time, handed over by its flag
static struct { volatile bool due, done; bool ok; uint8_t *img; cb_t b; } st;	// a backup is to be kept
enum { LD_PAGE, LD_KEEP, LD_JOB };
static struct { volatile bool due, done; uint8_t whose; uint32_t id; char name[INBOX_NAME + 8]; uint8_t *img; head_t h; char why[100]; } ld;	// one is to be brought, from here or (name) inbox/
static struct { volatile bool due, done; uint8_t *img; cb_t b; bool file, gone; uint32_t serial; } wk;	// the edits are to be kept, or thrown away
static struct { volatile bool due, done; uint32_t id; uint8_t *img; char name[48]; char say[120]; } fo;	// a file is to be made in inbox/
static volatile bool listed;		// what is there has been looked through
static uint32_t work_kept, work_ms;	// the edits, as they are in their file; when they last changed
static uint32_t edits;			// moves with each

static bool fetch(int whose, uint32_t id, const char *name)	// false: another is being brought
{
	if (ld.due || ld.done)
		return false;
	ld.whose = (uint8_t)whose;
	ld.id = id;
	snprintf(ld.name, sizeof(ld.name), "%s", name ? name : "");
	ld.due = true;
	photo_poke();
	return true;
}
static void fetched(void)		// it has been used
{
	free(ld.img);
	ld.img = NULL;
	ld.done = ld.due = false;
}

static bool look_through(void)		// once, first of all
{
	char path[128];
	if (listed)
		return false;
	const char *r = hw_flash_root();
	if (r) {
		snprintf(path, sizeof(path), "%s/cplug", r);
		DIR *d = opendir(path);
		for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
			char *end;
			const uint32_t id = (uint32_t)strtoul(e->d_name, &end, 10);
			if (end == e->d_name || strcasecmp(end, ".cp") || id == EDITS_ID || !path_of(id, path, sizeof(path)))
				continue;
			FILE *f = fopen(path, "rb");
			head_t h;
			cb_t b;
			if (f && head_of(f, &h)) {
				to_cb(&b, id, &h);
				app_lock();
				int i = ncb < CB_MOST ? ncb++ : -1;
				for (; i > 0 && cb[i - 1].id > id; i--)
					cb[i] = cb[i - 1];
				if (i >= 0)
					cb[i] = b;
				app_unlock();
			}
			if (f)
				fclose(f);
			if (id >= next_id)
				next_id = id + 1;
		}
		if (d)
			closedir(d);
	}
	listed = true;
	ui_dirty_from_task();
	return true;
}
static bool keep(void)
{
	if (!st.due || st.done)
		return false;
	app_lock();
	st.b.id = next_id++;
	app_unlock();
	st.ok = file_write(st.b.id, &st.b, st.img, 1, false);
	free(st.img);
	st.img = NULL;
	if (st.ok) {
		app_lock();
		add(&st.b);
		app_unlock();
	}
	st.done = true;
	ui_dirty_from_task();
	return true;
}
static bool bring(void)
{
	if (!ld.due || ld.done)
		return false;
	ld.why[0] = 0;
	ld.img = NULL;
	if (!ld.name[0]) {
		ld.img = file_read(ld.id, &ld.h);
		if (!ld.img && ld.id != EDITS_ID)
			snprintf(ld.why, sizeof(ld.why), "That backup can't be read any more");
	} else {
		char path[160];
		const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
		FILE *f = r && snprintf(path, sizeof(path), "%s/inbox/%s", r, ld.name) < (int)sizeof(path) ? fopen(path, "rb") : NULL;
		long n = f && fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
		uint8_t *img = n >= (long)FLAT_LEAST && n <= (long)(2 * FLAT) ? web_or_give(CP_SIZE) : NULL;
		bool ok = img != NULL;
		for (int i = 0; ok && i < CP_BLOCKS; i++)
			ok = fseek(f, (long)cp_addr(i), SEEK_SET) == 0 && fread(img + (uint32_t)i * CP_BLOCK, 1, CP_BLOCK, f) == CP_BLOCK;
		if (f)
			fclose(f);
		cp_radio_t r_;
		if (ok)
			cp_radio(img, &r_);
		if (!ok || !r_.channels) {
			snprintf(ld.why, sizeof(ld.why), !f ? "That file can't be read" : "That isn't a codeplug of a DM-32UV with Tropo");
			free(img);
			img = NULL;
		}
		memset(&ld.h, 0, sizeof(ld.h));
		ld.h.images = 1;
		ld.img = img;
	}
	ld.done = true;
	ui_dirty_from_task();
	return true;
}
static bool keep_edits(void)
{
	if (!wk.due || wk.done)
		return false;
	char path[128];
	if (wk.gone) {
		if (path_of(EDITS_ID, path, sizeof(path))) {
			remove(path);
			snprintf(path + strlen(path) - 3, 8, ".new");
			remove(path);
		}
	} else if (!file_write(EDITS_ID, &wk.b, wk.img, 2, wk.file)) {
		wk.serial = work_kept;		// (tried again)
	}
	free(wk.img);
	wk.img = NULL;
	wk.done = true;
	return true;
}
static bool to_file(void)
{
	if (!fo.due || fo.done)
		return false;
	head_t h;
	uint8_t *img = fo.img ? fo.img : file_read(fo.id, &h);
	const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	uint8_t *flat = img ? web_or_give(FLAT) : NULL;
	char path[160] = "";
	bool ok = false;
	if (flat && r) {
		memset(flat, 0xFF, FLAT);
		for (int i = 0; i < CP_BLOCKS; i++)
			memcpy(flat + cp_addr(i), img + (uint32_t)i * CP_BLOCK, CP_BLOCK);
		ok = inbox_keep(r, fo.name, flat, FLAT, path, sizeof(path));
	}
	free(flat);
	free(img);
	fo.img = NULL;
	if (ok)
		snprintf(fo.say, sizeof(fo.say), "It is inbox/%.60s now", strrchr(path, '/') + 1);
	else
		snprintf(fo.say, sizeof(fo.say), !img ? "That backup can't be read any more" : "It couldn't be written: is there room for 1.1 MB?");
	fo.done = true;
	ui_dirty_from_task();
	return true;
}
static bool sweep(void)			// files of backups that have gone
{
	if (!sweep_due)
		return false;
	sweep_due = false;
	const char *r = hw_flash_root();
	char path[128];
	if (!r)
		return true;
	snprintf(path, sizeof(path), "%s/cplug", r);
	DIR *d = opendir(path);
	for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
		char *end;
		const uint32_t id = (uint32_t)strtoul(e->d_name, &end, 10);
		if (end == e->d_name || (strcasecmp(end, ".cp") && strcasecmp(end, ".new")) || id == EDITS_ID)
			continue;
		bool there = false;
		app_lock();
		for (int i = 0; i < ncb; i++)
			there |= cb[i].id == id && !strcasecmp(end, ".cp");
		app_unlock();
		if (!there && snprintf(path, sizeof(path), "%s/cplug/%.20s", r, e->d_name) < (int)sizeof(path))
			remove(path);
	}
	if (d)
		closedir(d);
	return true;
}
static bool work(void) { return look_through() || keep() || bring() || keep_edits() || to_file() || sweep(); }

// ---- The one that is shown ----------------------------------------------------------------------------------------------------------
const cps_now_t *cps_now(void) { return &N; }
const uint8_t *cps_img(void) { return N.there ? mine : NULL; }
static bool same_radio(const char *uid) { return radio_uid[0] && !strcmp(radio_uid, uid); }
static void count(void)
{
	cp_radio(mine, &N.r);
	cp_diffs(base, mine, &N.d);
	N.other = N.d.all && same_radio(N.uid) && !cp_same_edits(radio_, base);
	changed();
}
static void show(const uint8_t *img, const char *uid, uint32_t utc)	// that one, with nothing edited in it
{
	memcpy(base, img, CP_SIZE);
	memcpy(mine, img, CP_SIZE);
	memmove(N.uid, uid, sizeof(N.uid));
	N.utc = utc;
	N.there = true;
	N.file = false;
	count();
}
uint8_t *cps_edit(void) { return N.there ? mine : NULL; }
void cps_edited(void)
{
	if (!N.there)
		return;
	count();
	edits++;
	work_ms = hw_ms();
	cps_said();				// (how the last write went isn't about these)
}
void cps_discard(void)
{
	if (!N.there)
		return;
	cps_said();
	if (same_radio(N.uid) && !radio_moved)
		show(radio_, radio_uid, radio_utc);
	else
		show(base, N.uid, N.utc);
	edits++;
	work_ms = hw_ms();
}
static bool page;			// one is up, or has been: what isn't here yet is brought
void cps_open(void)
{
	page = true;
	photo_poke();
}

// ---- With the radio -------------------------------------------------------------------------------------------------------------------
enum { S_NONE, S_READ, S_KEEP, S_LOAD, S_WRITE, S_AFTER };
static struct {
	uint8_t what, step;		// CJ_*
	bool anyway;
	int again;
	uint32_t id;
} go;

const cps_job_t *cps_job(void) { return &J; }
void cps_said(void)
{
	if (!J.going && (J.what || J.say[0])) {
		J.what = CJ_NONE;
		J.say[0] = 0;
		J.ask = false;
		changed();
	}
}
const char *cps_can(void)
{
	const dm_view_t *v = dm_now();
	return v->state != DM_READY ? "There is no DM-32 on the cable" : dm_topo_busy() ? "The radio's contour map is being loaded: once that is done" : !dm32_cps_can() ? "The radio's firmware can't give its codeplug this way: update Tropo on it" : NULL;
}
static void step(int s, const char *what)
{
	go.step = (uint8_t)s;
	J.step = what;
	J.done = J.of = 0;
	changed();
}
static void over(bool ok, const char *say)
{
	const bool quiet = go.what == CJ_LOOK;
	go.what = go.step = 0;
	looked_ms = hw_ms();
	looked = true;
	J.going = false;
	if (!quiet) {
		J.ok = ok;
		snprintf(J.say, sizeof(J.say), "%s", say);
	}
	changed();
}
static void read_(void)
{
	const dm_view_t *v = dm_now();
	const bool known = same_radio(v->uid[0] ? v->uid : "radio");
	if (known)
		memcpy(with_radio, radio_, CP_SIZE);
	const char *why = dm32_cps_read(with_radio, known);
	if (why)
		over(false, why);
	else
		step(S_READ, "Reading the radio's");
}
static const char *begin(int what, uint32_t id, bool anyway)
{
	const char *why = cps_can();
	if (why)
		return why;
	if (!room())
		return "The P4 has no memory for it just now. Try again in a moment";
	if (go.what && go.what != CJ_LOOK)
		return "The codeplug is being read or written already";
	const bool looks = go.what == CJ_LOOK;	// (it is just being looked at: that is the first part of all of these)
	const char *const now = J.step;
	memset(&J, 0, sizeof(J));
	J.step = now;
	J.what = (uint8_t)what;
	J.going = true;
	go.what = (uint8_t)what;
	go.id = id;
	go.anyway = anyway;
	go.again = 0;
	if (looks)
		changed();
	else
		read_();
	return NULL;
}
const char *cps_read(void) { return begin(CJ_READ, 0, false); }
const char *cps_before_firmware(void) { return begin(CJ_FIRMWARE, 0, false); }
const char *cps_write(bool anyway)
{
	const dm_view_t *v = dm_now();
	if (!N.there || !N.d.all)
		return "Nothing has been changed";
	if (v->state == DM_READY && strcmp(N.uid, v->uid[0] ? v->uid : "radio"))
		return "Those changes are to another radio's codeplug: put that one on the cable, or discard them";
	return begin(CJ_EDITS, 0, anyway);
}
const char *cps_restore(uint32_t id)
{
	const dm_view_t *v = dm_now();
	cb_t b;
	if (!cb_get(id, &b))
		return "That backup has gone";
	if (v->state == DM_READY && strcmp(b.uid, v->uid[0] ? v->uid : "radio"))
		return "That backup is another radio's";
	return begin(CJ_BACKUP, id, false);
}
void cps_stop(void)
{
	if (go.what && (go.step == S_READ || go.step == S_WRITE))
		dm32_cps_stop();
}

// The radio's as it is here now is to be a backup, unless the newest there is of it is the same. K_BUSY: it is being looked at, or written
enum { K_SAME, K_BUSY, K_NO_ROOM };
static uint32_t newest_id, newest_sum;	// that one, as far as it is known: what it has in it
static int keep_radio(int reason)
{
	const dm_view_t *v = dm_now();
	const uint32_t sum = cp_sum(radio_);
	cb_t b;
	uint32_t newest = 0;
	for (int i = 0; !newest && cb_at(i, &b); i++)
		if (!strcmp(b.uid, radio_uid))
			newest = b.id;
	if (newest && newest != newest_id) {	// (the P4 has been switched on since, or it is another radio's: it is read first)
		if (!ld.done || ld.whose != LD_KEEP) {
			(void)fetch(LD_KEEP, newest, NULL);
			return K_BUSY;
		}
		newest_id = ld.id;
		newest_sum = ld.img ? cp_sum(ld.img) : ~sum;
		fetched();
		return K_BUSY;
	}
	if (newest && sum == newest_sum)
		return K_SAME;
	if (st.due || st.done)
		return K_BUSY;
	uint8_t *copy = web_or_give(CP_SIZE);
	if (!copy)
		return K_NO_ROOM;
	memcpy(copy, radio_, CP_SIZE);
	cp_radio_t r;
	cp_radio(copy, &r);
	memset(&st.b, 0, sizeof(st.b));
	st.b.utc = radio_utc;
	st.b.reason = (uint8_t)reason;
	st.b.dmr_id = r.id;
	st.b.channels = (uint16_t)r.channels;
	st.b.zones = (uint16_t)r.zones;
	memcpy(st.b.uid, radio_uid, sizeof(st.b.uid));
	memcpy(st.b.name, r.name, sizeof(st.b.name));
	snprintf(st.b.firmware, sizeof(st.b.firmware), "%.19s", v->release[0] ? v->release : v->firmware);
	st.img = copy;
	st.due = true;
	photo_poke();
	return K_BUSY;
}

static void took_in(void)		// what the cable has read is the radio's
{
	dm_cps_t c;
	dm32_cps(&c);
	memcpy(radio_, with_radio, CP_SIZE);
	memcpy(radio_uid, c.uid, sizeof(radio_uid));
	radio_utc = app_time();
	radio_moved = false;
	if (N.there && !N.uid[0]) {		// (a file's, that was opened before there was a radio: it is for this one)
		memcpy(base, radio_, CP_SIZE);
		memcpy(mine + CP_SETTINGS * CP_BLOCK, base + CP_SETTINGS * CP_BLOCK, CP_BLOCK);
		memcpy(N.uid, radio_uid, sizeof(N.uid));
		N.utc = radio_utc;
		cps_edited();
	} else if (!N.there || !N.d.all) {
		show(radio_, radio_uid, radio_utc);
	} else {
		count();
	}
}
static void write_(const uint8_t *from, const uint8_t *img)	// that one goes into the radio (from NULL: whole)
{
	uint8_t *want = web_or_give(CP_SIZE);
	const char *why = "The P4 has no memory for it at the moment";
	if (want) {
		cp_want(want, radio_, from, img);
		memcpy(with_radio, want, CP_SIZE);
		free(want);
		why = dm32_cps_write(with_radio, radio_);
	}
	if (why)
		over(false, why);
	else
		step(S_WRITE, "Writing to the radio");
}
static void run(void)			// the next step, once the one before it is over
{
	dm_cps_t c;
	static bool asked;			// a backup: its file has been asked for
	switch (go.step) {
	case S_READ:
	case S_WRITE:
		dm32_cps(&c);
		if (c.state <= CPJ_GOES) {
			if (c.done != J.done || c.of != J.of) {
				J.done = c.done;
				J.of = c.of;
				changed();
			}
			return;
		}
		if (c.state == CPJ_FAILED) {
			radio_moved |= c.in;
			if (c.changed && go.again++ < 3) {	// (somebody was at its keys between the two)
				read_();
				return;
			}
			over(false, c.why);
			return;
		}
		if (go.step == S_READ) {
			took_in();
			step(S_KEEP, "Keeping a backup of it");
			return;
		}
		memcpy(radio_, with_radio, CP_SIZE);	// it has it
		radio_utc = app_time();
		show(radio_, radio_uid, radio_utc);
		edits++;
		work_ms = hw_ms();
		step(S_AFTER, "Keeping a backup of it");
		return;
	case S_KEEP:
	case S_AFTER:
		{
			bool ok = true;		// it is in its file, or it couldn't be put there
			if (st.done) {
				ok = st.ok;
				if (ok) {
					newest_id = st.b.id;
					newest_sum = cp_sum(radio_);
				}
				st.done = st.due = false;
				changed();
			} else {
				const int k = keep_radio(go.step == S_AFTER ? CBR_AFTER : go.what == CJ_FIRMWARE ? CBR_FIRMWARE : go.what >= CJ_EDITS ? CBR_BEFORE : go.what == CJ_READ ? CBR_ASKED : CBR_FOUND);
				if (k == K_BUSY)
					return;
				ok = k == K_SAME;
			}
			if (!ok && go.step == S_KEEP && go.what >= CJ_EDITS) {
				over(false, "Nothing was written to the radio: its own codeplug couldn't be kept here first. Is the P4's memory full?");
				return;
			}
			if (!ok) {
				over(go.step == S_AFTER, go.step == S_AFTER ? "The radio has it. It couldn't be kept here as a backup" : "It was read, and couldn't be kept here");
				return;
			}
		}
		if (go.step == S_AFTER) {
			over(true, "The radio has it now");
		} else if (go.what == CJ_LOOK || go.what == CJ_READ || go.what == CJ_FIRMWARE) {
			over(true, "It is as it is in the radio, and kept");
		} else if (go.what == CJ_EDITS) {
			if (!N.d.all) {
				over(true, "The radio has all of that already");
				return;
			}
			if (N.other && !go.anyway) {
				J.ask = true;
				over(false, "The radio's codeplug has changed since you began. Nothing was written.");
				return;
			}
			write_(base, mine);
		} else {
			asked = false;
			step(S_LOAD, "Fetching the backup");
		}
		return;
	case S_LOAD:
		if (!asked) {
			asked = fetch(LD_JOB, go.id, NULL);
			return;
		}
		if (!ld.done)
			return;
		if (ld.img)
			write_(NULL, ld.img);
		else
			over(false, ld.why);
		fetched();
		return;
	default: return;
	}
}

// ---- Files, from the pages --------------------------------------------------------------------------------------------------------------
static uint32_t want_backup;		// one of these is to be shown, once it is here
static bool want_edits = true, want_newest = true, want_file;
void cps_to_file(uint32_t id)
{
	cb_t b;
	uint32_t utc = N.utc;
	char name[9];
	if (fo.due || (!id && !N.there))
		return;
	snprintf(name, sizeof(name), "%s", N.r.name);
	if (id && cb_get(id, &b)) {
		utc = b.utc;
		snprintf(name, sizeof(name), "%s", b.name);
	}
	for (char *p = name; *p; p++)
		if (!((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '-'))
			*p = '-';
	char when[16] = "";
	if (utc) {
		int y, m, d;
		const uint32_t t = utc + (uint32_t)(nav_nz_utc_q(utc) * 900);
		trk_ymd(t / 86400u, &y, &m, &d);
		snprintf(when, sizeof(when), "-%04d%02d%02d-%02u%02u", y % 10000, m % 100, d % 100, (unsigned)(t / 3600u % 24u), (unsigned)(t / 60u % 60u));
	}
	snprintf(fo.name, sizeof(fo.name), "%s%s.bin", name[0] ? name : "DM-32", when);
	fo.id = id;
	fo.img = NULL;
	if (!id) {
		fo.img = web_or_give(CP_SIZE);
		if (!fo.img)
			return;
		memcpy(fo.img, mine, CP_SIZE);
	}
	fo.due = true;
	photo_poke();
}
void cps_from_file(const char *name)
{
	if (room() && fetch(LD_PAGE, 0, name))
		want_file = true;
}
void cps_from_backup(uint32_t id)
{
	want_backup = id;
	photo_poke();
}

// ---- Behind the pages --------------------------------------------------------------------------------------------------------------------
void cps_begin(void)
{
	photo_also(work);
	started = true;
}
static void came(void)			// one that was asked for, to be shown
{
	const bool its_file = want_file && ld.name[0];
	if (!ld.done || ld.whose != LD_PAGE)
		return;
	if (ld.img && room()) {
		if (ld.h.images == 2) {		// what was edited, with what it was made of
			memcpy(base, ld.img, CP_SIZE);
			memcpy(mine, ld.img + CP_SIZE, CP_SIZE);
			memcpy(N.uid, ld.h.uid, sizeof(N.uid));
			N.utc = ld.h.utc;
			N.file = ld.h.file == 1;
			N.there = true;
			count();
			work_kept = edits;
		} else if (its_file || (want_backup && ld.id == want_backup && N.there)) {	// it takes the place of what is there, as edits
			if (!N.there) {
				cp_empty(base);
				N.uid[0] = 0;
				N.utc = 0;
			}
			cp_want(mine, base, NULL, ld.img);
			memcpy(mine + CP_SETTINGS * CP_BLOCK, base + CP_SETTINGS * CP_BLOCK, CP_BLOCK);	// (its settings stay its own)
			N.there = true;
			N.file = its_file;
			cps_edited();
			if (!N.d.all) {
				N.file = false;
				ui_toast("There is nothing in it that isn't here already");
			}
		} else {
			show(ld.img, ld.h.uid, ld.h.utc);
		}
	} else if (ld.why[0]) {
		ui_toast("%s", ld.why);
	}
	want_file = false;
	if (ld.id == want_backup)
		want_backup = 0;
	fetched();
	changed();
}
void cps_poll(void)
{
	const dm_view_t *v = dm_now();
	if (!started)
		return;
	if (!listed) {
		photo_poke();
		return;
	}
	came();
	if (ld.done && ((ld.whose == LD_KEEP && go.step != S_KEEP && go.step != S_AFTER) || (ld.whose == LD_JOB && go.step != S_LOAD)))
		fetched();			// (the job that wanted it is over: the cable was pulled out)
	cb_t b;
	if (ld.due || ld.done) {
		;
	} else if (want_edits) {		// first of all what was being edited, if anything was
		if (room() && fetch(LD_PAGE, EDITS_ID, NULL))
			want_edits = false;
	} else if (want_backup) {
		(void)fetch(LD_PAGE, want_backup, NULL);
	} else if (page && want_newest) {	// ... or the newest there is
		want_newest = false;
		if (!N.there && cb_at(0, &b))
			(void)fetch(LD_PAGE, b.id, NULL);
	}
	if (fo.done) {
		ui_toast("%s", fo.say);
		fo.done = fo.due = false;
	}
	// the radio's is looked at a moment after it has been found, and now and then after that
	if (v->state != DM_READY) {
		looked = false;
		found_ms = hw_ms();
		if (N.live) {
			N.live = false;
			changed();
		}
	} else {
		const bool live = same_radio(v->uid[0] ? v->uid : "radio") && same_radio(N.uid) && looked && !N.file;
		if (live != N.live) {
			N.live = live;
			changed();
		}
		if (!go.what && !ld.due && !ld.done && !want_edits && (looked ? hw_ms() - looked_ms > LOOK_MS : hw_ms() - found_ms > LOOK_AFTER_MS) && dm32_cps_can() && !dm_topo_busy() && room()) {
			go.what = CJ_LOOK;
			go.again = 0;
			read_();
		}
	}
	if (go.what)
		run();
	// the edits are written down once they have been still for a moment
	if (wk.done) {
		if (wk.serial != work_kept)
			work_kept = wk.serial;
		wk.done = wk.due = false;
	}
	static uint32_t tried;
	if (N.there && edits != work_kept && !wk.due && hw_ms() - work_ms > 1500u && hw_ms() - tried > 3000u) {
		tried = hw_ms();
		wk.gone = !N.d.all;
		wk.img = wk.gone ? NULL : web_or_give(2u * CP_SIZE);
		if (!wk.gone && !wk.img)
			return;
		if (wk.img) {
			memcpy(wk.img, base, CP_SIZE);
			memcpy(wk.img + CP_SIZE, mine, CP_SIZE);
		}
		memset(&wk.b, 0, sizeof(wk.b));
		wk.b.utc = N.utc;
		memcpy(wk.b.uid, N.uid, sizeof(wk.b.uid));
		memcpy(wk.b.name, N.r.name, sizeof(wk.b.name));
		wk.file = N.file;
		wk.serial = edits;
		wk.due = true;
		photo_poke();
	}
	if (st.due || ld.due || wk.due || fo.due || sweep_due)
		photo_poke();
}
