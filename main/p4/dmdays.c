// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the radio's track by the day (dmtrk.c keeps it): every day it went anywhere, each with a drawing of it, how
// far, how long and how high, on the map, as a GPX file, or deleted from here and from the radio
#include "dmapp.h"
#include "dmtrk.h"
#include "photo.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scr_t list, one;
static bool picking;			// days are being picked, to go together
static EXT_BSS uint32_t picked[TRK_DAYS_MAX];
static int npicked;
static uint32_t day;			// the one whose page is up
static dm_pt_t *pts;			// its points, once they have been read
static int npts;			// -1: they can't be
static bool to_map;			// ... they go to the map as soon as they are there

static const char *const week[7] = { "Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri" };	// (2000-01-01 was a Saturday)
static const char *const month[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
				       "November", "December" };

static uint32_t today(void)
{
	uint32_t now;
	return local_now(&now) ? now / 86400u : 0;
}

static void day_text(char *b, size_t n, uint32_t d, bool whole)	// "Sun 20 Dec"; "Sun 20 December", with its year when it isn't this one
{
	int y, m, dd, ty = 0, tm, td;
	trk_ymd(d, &y, &m, &dd);
	if (today())
		trk_ymd(today(), &ty, &tm, &td);
	if (!whole)
		snprintf(b, n, "%s %d %.3s", week[d % 7], dd, month[m - 1]);
	else if (y == ty)
		snprintf(b, n, "%s %d %s", week[d % 7], dd, month[m - 1]);
	else
		snprintf(b, n, "%s %d %.3s %d", week[d % 7], dd, month[m - 1], y);
}

static void clock_text(char *b, size_t n, uint32_t utc)
{
	const uint32_t t = utc + (uint32_t)(nav_nz_utc_q(utc) * 900);
	snprintf(b, n, "%02u:%02u", (unsigned)(t % 86400u / 3600u), (unsigned)(t / 60u % 60u));
}

static void often(scr_t *s)
{
	(void)s;
	static uint32_t t, seen;
	if (trk_serial() != seen || hw_ms() - t > 1000u) {
		seen = trk_serial();
		t = hw_ms();
		ui_dirty();
	}
}

// ---- What the GPS page says of it -----------------------------------------------------------------------------------
void dm_days_row(int id)
{
	const dm_nav_t *n = &dm_now()->nav;
	const bool here = dm_now()->state == DM_READY && n->known && n->built;
	char b[40], sub[80];
	dm_trk_t t;
	dm32_trk(&t);
	const int d = trk_days();
	if (!here && !d)
		return;
	snprintf(b, sizeof(b), "%d day%s", d, d == 1 ? "" : "s");
	if (t.copying && t.left > 60)
		snprintf(sub, sizeof(sub), "Copying: %u points to go", (unsigned)t.left);
	else if (here)
		snprintf(sub, sizeof(sub), "%s", !(n->flags & DMN_RECORDING) ? "Not recording" : n->flags & DMN_LOCK ? "Recording" :
			 "Recording: waiting for a good fix");
	else
		snprintf(sub, sizeof(sub), "As it was when the radio was last here");
	ui_row(id, 0, &(row_t){ .icon = IC_RECORD, .label = "Its track by the day", .value = d ? b : "", .sub = sub, .flags = R_NEXT });
}

// ---- Every day ----------------------------------------------------------------------------------------------------
enum { L_DAY = 1, L_ALL, L_DELETE, L_CANCEL };

static bool is_picked(uint32_t d)
{
	for (int i = 0; i < npicked; i++)
		if (picked[i] == d)
			return true;
	return false;
}

static void note_waiting(void)		// days deleted here that the radio still has
{
	const int n = trk_undeleted();
	if (!n)
		return;
	dm_trk_t t;
	char b[160];
	dm32_trk(&t);
	const bool here = dm_now()->state == DM_READY;
	snprintf(b, sizeof(b), "%d day%s deleted here %s still in the radio's own track. %s", n, n == 1 ? "" : "s", n == 1 ? "is" : "are",
		 !here ? "The P4 has that done when the radio is next on the cable." : t.forget == DMF_CANT ?
		 "Its firmware can't delete a part of it yet: update Tropo on the DM-32UV." : t.forget == DMF_FAILED ?
		 "The radio was asked and hasn't done it: it is asked again in a few minutes." : "The radio is deleting that now.");
	ui_note(b);
}

static void list_draw(scr_t *s)
{
	(void)s;
	char b[96], c[48], sub[80];
	dm_trk_t t;
	uint32_t points;
	float dist;
	dm32_trk(&t);
	trk_all(&points, &dist);
	const int st = trk_state(), n = trk_days();
	const bool here = dm_now()->state == DM_READY;
	// how it stands
	const bool bar = t.copying && t.left > 60;
	const int y = ui_y(), h = bar ? 134 : 104;
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	fmt_dist(c, sizeof(c), (uint32_t)dist);
	if (n)
		snprintf(b, sizeof(b), "%d day%s, %s", n, n == 1 ? "" : "s", c);
	else
		snprintf(b, sizeof(b), "%s", st == TRKS_READING ? "Looking through its days" : "No days yet");
	d_text_fit(&f34b, UI_SIDE + 22, y + 14, UI_W - 44, b, th.fg);
	const bool failed = st == TRKS_FAILED;
	snprintf(b, sizeof(b), "%s", failed ? "It can't be written down: is there room?" : st != TRKS_NONE ? "" : here ? "Waiting for the card" :
		 "Copied once a DM-32UV is on the cable");
	if (!b[0] && bar)
		snprintf(b, sizeof(b), "Copying: %u points to go", (unsigned)t.left);
	else if (!b[0] && here)
		snprintf(b, sizeof(b), "All of it is here, %s", hw_sd_ok() ? "on the card" : "in the P4 itself");
	else if (!b[0])
		snprintf(b, sizeof(b), "As it was when the radio was last here");
	d_text_fit(&f24, UI_SIDE + 22, y + 60, UI_W - 44, b, failed ? th.warn : th.dim);
	if (bar)
		ui_bar(UI_SIDE + 22, y + 100, UI_W - 44, 16, (int)((uint64_t)t.points * 100u / (t.points + t.left)), th.acc);
	ui_space(h + 12);
	note_waiting();
	if (!n) {
		ui_note("The DM-32UV keeps a track of where it goes while its GPS has a good fix. The P4 copies it whenever the radio is on the "
			"cable with this app open, or with the USB port left on, and shows each day of it here.");
		return;
	}
	int was = -1;
	for (int i = 0; i < n; i++) {
		trk_day_t d;
		if (!trk_day(i, &d))
			break;
		int yy, m, dd;
		trk_ymd(d.day, &yy, &m, &dd);
		if (yy * 12 + m != was) {
			if (was >= 0)
				ui_card_end();
			was = yy * 12 + m;
			snprintf(b, sizeof(b), "%s %d", month[m - 1], yy);
			ui_head(b);
			ui_card();
		}
		const uint16_t fl = (uint16_t)(picking ? (is_picked(d.day) ? R_CHECK : 0) : R_NEXT);
		if (!ui_visible(ui_y(), 118)) {	// (there may be hundreds: only those on the screen are worked out)
			ui_row(L_DAY, (int)d.day, &(row_t){ .label = "", .sub = ".", .flags = fl });
			continue;
		}
		if (d.day == today())
			snprintf(b, sizeof(b), "Today");
		else
			day_text(b, sizeof(b), d.day, false);
		fmt_dist(c, sizeof(c), (uint32_t)d.dist);
		char t0[8], t1[8];
		clock_text(t0, sizeof(t0), d.t0);
		clock_text(t1, sizeof(t1), d.t1);
		if (d.up >= 10)
			snprintf(sub, sizeof(sub), "%s to %s, %.0f m up", t0, t1, (double)d.up);
		else
			snprintf(sub, sizeof(sub), "%s to %s", t0, t1);
		ui_row(L_DAY, (int)d.day, &(row_t){ .label = b, .value = c, .sub = sub, .flags = fl });
	}
	ui_card_end();
	if (!picking) {
		ui_space(12);
		ui_row(L_ALL, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Every day in one GPX file", .sub = "In inbox/, for a maps program" });
	}
}

static void list_mode(bool on)
{
	picking = on;
	npicked = 0;
	list.foot_h = on ? 112 : 0;
	list.title = on ? "Pick days to delete" : "Its track by the day";
	list.act[0] = on || !trk_days() ? IC_NONE : IC_TRASH;
	ui_dirty();
}

static void list_foot(scr_t *s, int y)
{
	(void)s;
	char b[32];
	snprintf(b, sizeof(b), "Delete %d", npicked);
	const int w = (UI_W - 12) / 2;
	ui_button(L_CANCEL, 0, UI_SIDE, y + 14, w, 84, IC_NONE, "Cancel", B_PLAIN, false);
	ui_button(L_DELETE, 0, UI_SIDE + w + 12, y + 14, w, 84, IC_TRASH, npicked ? b : "Delete", B_WARN, !npicked);
}

static void too_many(void) { ui_toast("The radio still has to delete the ones from before: try again once it has"); }

static void delete_picked(void *c)
{
	(void)c;
	if (!trk_delete(picked, npicked))
		too_many();
	list_mode(false);
}

static void list_tap(scr_t *s, int id, int arg)
{
	(void)s;
	char b[160];
	switch (id) {
	case L_DAY:
		if (!picking) {
			dm_day_open((uint32_t)arg);
			break;
		}
		for (int i = 0; i < npicked; i++)
			if (picked[i] == (uint32_t)arg) {
				picked[i] = picked[--npicked];
				return;
			}
		if (npicked < TRK_DAYS_MAX)
			picked[npicked++] = (uint32_t)arg;
		break;
	case UI_ACT0: list_mode(true); break;
	case L_CANCEL: list_mode(false); break;
	case L_DELETE:
		snprintf(b, sizeof(b), "Delete %d day%s of the DM-32's track? %s from the P4, and from the radio's own track too.", npicked,
			 npicked == 1 ? "" : "s", npicked == 1 ? "It goes" : "They go");
		ui_confirm(b, "Delete", true, delete_picked, NULL);
		break;
	case L_ALL:
		if (trk_gpx_state(NULL, 0) != TRKG_WRITING)
			trk_gpx(TRK_ALL);
		ui_toast("Writing the file");
		break;
	default: break;
	}
}
static bool list_back(scr_t *s)
{
	(void)s;
	const bool was = picking;
	if (was)
		list_mode(false);
	return was;
}
static void list_show(scr_t *s) { (void)s; list_mode(false); dm32_watch(DMW_GPS); }
static void list_tick(scr_t *s)
{
	if (!picking && (s->act[0] == IC_TRASH) != (trk_days() > 0))
		list_mode(false);
	often(s);
}

void dm_days_open(void)
{
	list = (scr_t){ .title = "Its track by the day", .draw = list_draw, .tap = list_tap, .back = list_back, .show = list_show, .tick = list_tick,
			.foot = list_foot };
	ui_push(&list);
}

// ---- One day --------------------------------------------------------------------------------------------------------
enum { D_MAP = 1, D_GPX, D_BEFORE, D_AFTER };

static void let_go(void)
{
	free(pts);
	pts = NULL;
	npts = 0;
	to_map = false;
}

static void sketch(const trk_day_t *d, int x, int y, int w, int h)	// the line of it, north up, all of it in the frame
{
	const float k = cosf(((float)d->lat0 / 2 + (float)d->lat1 / 2) * 1.74532925e-9f);
	const float dx = (float)(d->lon1 - d->lon0) * k, dy = (float)(d->lat1 - d->lat0);
	const float by = fminf((float)(w - 60) / fmaxf(dx, 2000), (float)(h - 60) / fmaxf(dy, 2000));
	const float ox = (float)x + ((float)w - dx * by) / 2, oy = (float)y + ((float)h + dy * by) / 2;
	float px = 0, py = 0;
	int low[2] = { 0 };			// how much of it is where the scale could go: at the left of the foot, at the right
	for (int i = 0; i < npts; i++) {
		const float qx = ox + (float)(pts[i].lon - d->lon0) * k * by, qy = oy - (float)(pts[i].lat - d->lat0) * by;
		if (qy > (float)(y + h - 66))
			low[qx > (float)(x + w / 2)]++;
		if (i && !pts[i].seg) {
			if ((qx - px) * (qx - px) + (qy - py) * (qy - py) < 6 && i < npts - 1 && !pts[i + 1].seg)
				continue;
			d_line(px, py, qx, qy, 4, th_night ? th.fg : th.acc);
		}
		px = qx;
		py = qy;
	}
	for (int e = 0; e < 2 && npts; e++) {
		const dm_pt_t *p = &pts[e ? npts - 1 : 0];
		const float qx = ox + (float)(p->lon - d->lon0) * k * by, qy = oy - (float)(p->lat - d->lat0) * by;
		d_disc(qx, qy, 9, th.card);
		d_disc(qx, qy, 7, e ? th.warn : th.ok);
	}
	// how long a piece of the frame is
	const float m = 0.0111319491f / by;	// meters to a dot
	static const uint16_t round[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000 };
	int r = 0;
	while (r < 11 && (float)round[r + 1] / m < (float)w * 0.4f)
		r++;
	const int len = (int)((float)round[r] / m);
	char b[16];
	fmt_dist(b, sizeof(b), round[r]);
	if (low[0] <= low[1]) {
		d_fill(x + 20, y + h - 18, len, 3, th.dim);
		d_text(&f24, x + 20, y + h - 52, b, th.dim);
	} else {
		d_fill(x + w - 20 - len, y + h - 18, len, 3, th.dim);
		d_text_r(&f24, x + w - 20, y + h - 52, b, th.dim);
	}
}

static void one_draw(scr_t *s)
{
	(void)s;
	char b[96], c[48], t0[8], t1[8];
	trk_day_t d;
	if (!trk_day(trk_find(day), &d)) {
		ui_space(20);
		ui_para("There is nothing of this day here any more.");
		return;
	}
	const int y = ui_y(), h = 290;
	d_round(UI_SIDE, y, UI_W, h, 20, th.card);
	if (npts > 0)
		sketch(&d, UI_SIDE, y, UI_W, h);
	else
		d_text_c(&f24, UI_MID, y + h / 2 - 14, npts < 0 ? "Its file can't be read" : "Reading it", npts < 0 ? th.warn : th.dim);
	ui_space(h + 12);
	static const char *const two[2] = { "On the map", "GPX file" };
	static const uint8_t two_i[2] = { IC_MAP, IC_DOWNLOAD };
	ui_buttons(D_MAP, two, two_i, 2, 0);
	ui_card();
	fmt_dist(b, sizeof(b), (uint32_t)d.dist);
	ui_row(0, 0, &(row_t){ .label = "Distance", .value = b, .flags = R_STILL });
	clock_text(t0, sizeof(t0), d.t0);
	clock_text(t1, sizeof(t1), d.t1);
	dm_dur_text(c, sizeof(c), d.t1 - d.t0);
	snprintf(b, sizeof(b), "%s to %s, %s", t0, t1, c);
	ui_row(0, 1, &(row_t){ .label = "Time", .value = b, .flags = R_STILL });
	if (d.low != INT16_MIN) {
		snprintf(b, sizeof(b), "%.0f m up, %.0f m down", (double)d.up, (double)d.down);
		ui_row(0, 2, &(row_t){ .label = "Climbed", .value = b, .flags = R_STILL });
		snprintf(b, sizeof(b), "%d m to %d m", d.low, d.high);
		ui_row(0, 3, &(row_t){ .label = "Height", .value = b, .flags = R_STILL });
	}
	snprintf(b, sizeof(b), d.segs > 1 ? "%u in %u pieces" : "%u", (unsigned)d.n, (unsigned)d.segs);
	ui_row(0, 4, &(row_t){ .label = "Points", .value = b, .flags = R_STILL });
	ui_card_end();
	ui_space(12);
	const int k = trk_find(day), w = (UI_W - 12) / 2, by = ui_y();
	trk_day_t o;
	const bool before = trk_day(k + 1, &o);
	day_text(b, sizeof(b), o.day, false);
	ui_button(D_BEFORE, 0, UI_SIDE, by, w, 84, IC_NONE, before ? b : "None before", B_PLAIN, !before);
	const bool after = k > 0 && trk_day(k - 1, &o);
	day_text(b, sizeof(b), o.day, false);
	ui_button(D_AFTER, 0, UI_SIDE + w + 12, by, w, 84, IC_NONE, after ? b : "None after", B_PLAIN, !after);
	ui_space(84 + 12);
}

static void turn_to(uint32_t d)
{
	static char title[40];
	let_go();
	day = d;
	day_text(title, sizeof(title), d, true);
	one.title = title;
	one.scroll = 0;
	trk_read(d);
	ui_dirty();
}

static void show_on_map(void)
{
	char when[24];
	day_text(when, sizeof(when), day, false);
	dm_pt_t *p = malloc(sizeof(*p) * (size_t)npts);
	if (!p) {
		ui_toast("There isn't the memory for it now");
		return;
	}
	memcpy(p, pts, sizeof(*p) * (size_t)npts);
	scr_map_day(p, npts, "The DM-32's track", when);
}

static void delete_one(void *c)
{
	(void)c;
	if (!trk_delete(&day, 1))
		too_many();
	else
		ui_pop();
}

static void one_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	char b[160], t[40];
	trk_day_t d;
	switch (id) {
	case D_MAP:
		if (npts > 0)
			show_on_map();
		else if (npts < 0)
			ui_toast("Its file can't be read");
		else
			to_map = true;
		break;
	case D_GPX:
		if (trk_gpx_state(NULL, 0) != TRKG_WRITING)
			trk_gpx(day);
		break;
	case D_BEFORE:
		if (trk_day(trk_find(day) + 1, &d))
			turn_to(d.day);
		break;
	case D_AFTER:
		if (trk_find(day) > 0 && trk_day(trk_find(day) - 1, &d))
			turn_to(d.day);
		break;
	case UI_ACT0:
		day_text(t, sizeof(t), day, true);
		snprintf(b, sizeof(b), "Delete %s? Its track goes from the P4, and from the radio's own track too.", t);
		ui_confirm(b, "Delete", true, delete_one, NULL);
		break;
	default: break;
	}
}

static void one_tick(scr_t *s)
{
	if (!npts) {
		int n;
		dm_pt_t *p = trk_take(day, &n);
		if (n) {
			pts = p;
			npts = n;
			ui_dirty();
		}
		if (to_map && npts > 0) {
			to_map = false;
			show_on_map();
		}
	}
	often(s);
}
static void one_close(scr_t *s) { (void)s; let_go(); }
static void one_show(scr_t *s) { (void)s; dm32_watch(DMW_GPS); if (!npts) trk_read(day); }

void dm_day_open(uint32_t d)
{
	one = (scr_t){ .draw = one_draw, .tap = one_tap, .tick = one_tick, .show = one_show, .close = one_close, .act = { IC_TRASH } };
	turn_to(d);
	ui_push(&one);
}

// ---- Behind every screen ----------------------------------------------------------------------------------------------
// Where it is kept: on the card. Without one in the P4 itself, but a card that has just gone may be back in a moment, and all of
// the track isn't copied a second time for that
#define CARD_BACK_MS 60000u
void dm_days_poll(const char *uid)
{
	static uint32_t card_ms;
	static bool card;
	char name[40];
	sd_info_t i;
	hw_sd_info(&i, false);
	const char *root;
	if (hw_sd_ok()) {
		card = true;
		card_ms = hw_ms();
		root = hw_sd_root();
	} else {
		card = card && hw_ms() - card_ms < CARD_BACK_MS;
		root = card ? NULL : hw_flash_root();
	}
	trk_which(uid, root, i.gen);
	switch (trk_gpx_state(name, sizeof(name))) {
	case TRKG_WRITTEN:
		trk_gpx_seen();
		ui_toast("%s is in inbox/%s", name, hw_sd_ok() ? " on the card" : "");
		break;
	case TRKG_FAILED:
		trk_gpx_seen();
		ui_toast("The file couldn't be written: is there room?");
		break;
	default: break;
	}
}

void dm_days_start(const char *uid)
{
	photo_also(trk_work);
	trk_start(photo_poke, uid);
}
