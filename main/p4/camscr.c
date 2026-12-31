// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The camera and its photos on the T-Display P4: taking one, all of them, one of them, and sending it to a station
#include "p4app.h"
#include "../chat.h"
#include "deep.h"
#include "tcache.h"
#include "../companion.h"
#include "../cw.h"
#include "../voice.h"
#include "navigate/nav_geo.h"
#include "navigate/nav_nz.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- What these screens keep between times --------------------------------------------------------------------------
static struct {
	uint16_t version;
	uint8_t timer;			// seconds from the shutter to the photo: 0, 3, 10
	uint8_t no_place;		// photos go without saying when, where and by whom
	char to[TL_CALL_LEN];		// whom the last one went to
} pc;
static bool pc_read;
static void pc_load(void)
{
	if (!pc_read && !(hw_kv_get("photo", &pc, sizeof(pc)) && pc.version == 1)) {
		memset(&pc, 0, sizeof(pc));
		pc.version = 1;
	}
	pc_read = true;
}
static void pc_save(void) { hw_kv_set("photo", &pc, sizeof(pc)); }

// ---- What they share -------------------------------------------------------------------------------------------------
typedef struct { int x, y, w, h; } box_t;
static void put(void *ctx, const uint16_t *px, int w, int h)	// in the middle of its box
{
	const box_t *b = ctx;
	int x = b->x + (b->w - w) / 2, y = b->y + (b->h - h) / 2;
	d_image(x, y, w, h, px, w);
	if (th_night)
		d_redden(x, y, w, h, RED_PHOTO);
}

static void again_when_changed(void)	// a photo or a small copy of one has come: drawn again
{
	static uint32_t seen;
	if (photo_serial() != seen) {
		seen = photo_serial();
		ui_dirty();
	}
}

static void size_text(char *b, size_t n, uint32_t bytes)
{
	if (bytes < 1000)
		snprintf(b, n, "%lu B", (unsigned long)bytes);
	else if (bytes < 9950)
		snprintf(b, n, "%lu.%lu KB", (unsigned long)((bytes + 50) / 1000u), (unsigned long)((bytes + 50) % 1000u / 100u));
	else
		snprintf(b, n, "%lu KB", (unsigned long)((bytes + 500) / 1000u));
}

// ---- The camera ------------------------------------------------------------------------------------------------------
static scr_t cam, grid, one, wide, snd;
static char cam_for[TL_CALL_LEN], cam_title[40];
static uint32_t cam_seen, shot_ms, count_ms;	// shot_ms: when the last photo was taken; count_ms: when the timer's is
static uint32_t want_ms;		// one was asked for before one could be taken: since when. It is taken as soon as it can
#define WANT_MS 8000u			// ... within so long
static int shot_was;			// what photo_taken said last
static photo_id_t last;
static bool have_last;
enum { C_SHOOT = 1, C_TIMER, C_LAST, C_SEND, C_ALL, C_AGAIN, C_BACK };
#define CAM_IDLE_MS UI_LINGER_MS	// nobody has touched it for so long: it goes off, whatever the screen's own time is

static bool cam_rests(void) { return ui_idle_ms() > CAM_IDLE_MS; }

// How the radio is held says which way up the photo is: gravity in the screen's own axes, its top and its left. What a
// photo shows is as others see it, so what is up to the left of the screen is up to the right of the photo
static uint8_t held(void)
{
	hw_motion_t m;
	if (!hw_motion(&m))
		return 0;
	if (m.a[1] > 0.75f)
		return 3;
	if (m.a[1] < -0.75f)
		return 1;
	return m.a[0] < -0.75f ? 2 : 0;
}

// What became of it, for somebody who can't see the screen: the radio may be turned to what is in the photo. A click and a
// short buzz: it is taken, and the radio may be moved. A low note and a long buzz: it isn't
static void tell(bool taken)
{
	hw_buzz(taken ? 60 : 400);
	if (!S.beep_msg || voice_busy())
		return;
	if (taken) {
		hw_beep(2100, 22);
		hw_beep(1500, 34);
	} else {
		hw_beep(420, 260);
	}
}

static void shoot(void)
{
	nav_view_t v;
	shot_t s = { .t = app_time(), .alt = PIC_ALT_NONE, .turn = held() };
	char why[80];
	if (here(&v)) {
		s.pos = true;
		s.lat = v.pos.lat;
		s.lon = v.pos.lon;
		if (v.pos.alt_m != NAV_ALT_NONE)
			s.alt = v.pos.alt_m;
	}
	count_ms = 0;
	const uint32_t now = hw_ms();
	const int st = hw_cam_state(why, sizeof(why));
	if (st == CAM_RUNNING && photo_take(&s)) {
		want_ms = 0;
		shot_ms = ms_mark(now);
		tell(true);
		ui_dirty();
	} else if (st == CAM_FAILED || (want_ms && now - want_ms > WANT_MS)) {
		want_ms = 0;
		ui_toast("%s", st == CAM_FAILED ? why : st == CAM_RUNNING ? "The last one is still being saved" : "The camera hasn't started");
		tell(false);
	} else if (!want_ms) {		// it starts, or the last one is being saved: this one after that
		want_ms = ms_mark(now);
		ui_toast(st == CAM_RUNNING ? "Once the last one is saved" : "Once the camera has started");
	}
}

static void shutter(void)
{
	if (count_ms) {
		count_ms = 0;		// pressed again while it counts: never mind
		ui_dirty();
	} else if (pc.timer) {
		count_ms = ms_mark(hw_ms() + pc.timer * 1000u);
		ui_dirty();
	} else {
		shoot();
	}
}

// The page's colors: dark round the picture, day and night
static struct { uint16_t back, ink, faint, plate; } dark;

static void cam_line(box_t at, int y, const char *s)
{
	if (d_textw(&f28, s) <= at.w - 20)
		d_text_c(&f28, at.x + at.w / 2, y, s, dark.ink);
	else
		d_wrap(&f28, at.x + 10, y, at.w - 20, s, dark.ink, 2, true, true);
}

// What it sees, as a mirror does. Its box is the picture's: held sideways that is higher than it is wide
static void cam_view(box_t at, int st, const char *why)
{
	const bool side = ui_wide();
	const uint32_t now = hw_ms();
	const int mid = at.x + at.w / 2;
	char b[8];
	int along, down;
	d_clip(at.x, at.y, at.w, at.h);
	if (shot_ms && now - shot_ms < 90u) {
		d_fill(at.x, at.y, at.w, at.h, th_night ? th.acc : RGB(255, 255, 255));
	} else if (st == CAM_RUNNING && hw_cam_view(d_lies(at.x, at.y, at.w, at.h, &along, &down), LCD_W, side)) {
		if (th_night)
			d_redden(at.x, at.y, side ? at.w : CAM_VIEW_W, at.h, RED_PHOTO);
	} else {
		const int y = side ? at.y + 60 : at.y, w = side ? at.w - 20 : 220;
		d_fill(at.x, at.y, at.w, at.h, dark.plate);
		d_icon(IC_CAMERA, 64, mid - 32, y + 80, dark.faint);
		if (cam_rests()) {
			cam_line(at, y + 156, "The camera is resting");
			ui_button(C_AGAIN, 0, mid - w / 2, y + (side ? 240 : 208), w, 76, IC_NONE, "Go on", B_MAIN, false);
		} else if (st == CAM_FAILED) {
			d_wrap(&f28, at.x + (side ? 10 : 30), y + 150, at.w - (side ? 20 : 60), why, dark.ink, side ? 4 : 2, true, true);
			ui_button(C_AGAIN, 0, mid - w / 2, y + (side ? 310 : 226), w, 76, IC_NONE, "Try again", B_MAIN, false);
		} else if (st != CAM_RUNNING) {
			cam_line(at, y + 156, "Starting the camera");
		}
	}
	if (count_ms) {
		int left = (int)((int32_t)(count_ms - now) + 999) / 1000;
		snprintf(b, sizeof(b), "%d", left < 1 ? 1 : left);
		d_disc((float)mid, (float)at.y + (float)(at.h / 2), 100, d_mix(dark.back, dark.plate, 16));
		d_text_c(&f128b, mid, at.y + at.h / 2 - f128b.ascent + f128b.cap / 2, b, dark.ink);
	}
}

// Which of the four buttons on the radio's side takes the photo, when it is turned away and only fingers can find it: the P4's
// BOOT, third from the top at the left. By LilyGO's drawings of the case it is beside this row of the glass (give or take 15):
// a tab at the edge there, pointing to it
#define BUTTON_ROW 262
static void cam_points(void)
{
	static const char word[] = "Photo";
	int x = 0, y = BUTTON_ROW;
	d_from_glass(&x, &y);
	const uint16_t c = dark.ink, back = dark.back;
	const float fx = (float)x, fy = (float)y;
	const int w = d_textw(&f24, word);
	if (!ui_wide()) {
		d_round(x - 20, y - 27, 20 + 34 + w + 16, 54, 20, back);
		d_tri(fx + 8, fy, fx + 26, fy - 13, fx + 26, fy + 13, c);
		d_text(&f24, x + 34, y - f24.ascent + f24.cap / 2, word, c);
	} else if (y == 0) {
		d_round(x - w / 2 - 16, UI_STATUS - 20, w + 32, 20 + 66, 20, back);
		d_tri(fx, UI_STATUS + 6.0f, fx - 13, UI_STATUS + 24.0f, fx + 13, UI_STATUS + 24.0f, c);
		d_text(&f24, x - w / 2, UI_STATUS + 30, word, c);
	} else {
		d_round(x - w / 2 - 16, D_H - 66, w + 32, 20 + 66, 20, back);
		d_tri(fx, (float)D_H - 6, fx - 13, (float)D_H - 24, fx + 13, (float)D_H - 24, c);
		d_text(&f24, x - w / 2, D_H - 62, word, c);
	}
}

// What goes in the photo: where and when. x: its icon's left edge, w: from there to its text's end
static void cam_says(int x, int y, int w)
{
	nav_view_t v;
	bool fix = here(&v);
	char b[96], g[48], t[24];
	app_fmt_time(app_time(), t, sizeof(t));
	d_icon(IC_LOCATE, 32, x, y + 3, fix ? dark.ink : dark.faint);
	if (fix) {
		fmt_grid(g, sizeof(g), v.pos.lat, v.pos.lon);
		snprintf(b, sizeof(b), "%s  " T_DOT "  %s", g, t);
		d_text_fit(&f24, x + 42, y + 2, w - 42, b, dark.ink);
	} else {
		d_text_fit(&f24, x + 42, y + 2, w - 42, G.present ? "No GPS fix: it won't say where it was taken" :
			   "No GPS found: it won't say where it was taken", dark.faint);
	}
}

// The last one, w wide
#define LAST_H 168
static void cam_last(int x, int y, int w, int shot, const char *why)
{
	const int ch = LAST_H;
	char b[96];
	if (shot != SHOT_SAVING && !have_last && shot != SHOT_FAILED)
		return;
	d_round(x, y, w, ch, 20, dark.plate);
	box_t bx = { x + 12, y + 12, 256, ch - 24 };
	int tx = x + 12 + 256 + 18, tw = w - (tx - x) - 14;
	if (shot == SHOT_SAVING) {
		d_round(bx.x, bx.y, bx.w, bx.h, 12, dark.back);
		d_text(&f28, tx, y + 24, "Saving it", dark.ink);
	} else if (shot == SHOT_FAILED) {
		d_wrap(&f28, x + 22, y + 22, w - 44, why, th_night ? th.warn : RGB(255, 150, 130), 3, false, true);
	} else {
		photo_t p;
		int k = photo_find(&last);
		if (photo_thumb(&last, bx.w, bx.h, true, put, &bx) != PIC_HERE)
			d_round(bx.x, bx.y, bx.w, bx.h, 12, dark.back);
		ui_corners(bx.x, bx.y, bx.w, bx.h, 12, dark.plate);
		ui_zone(C_LAST, 0, x, y, tx - x, ch, 0);
		if (k >= 0 && photo_get(k, &p)) {
			fmt_when(b, sizeof(b), p.when);
			d_text_fit(&f28, tx, y + 14, tw, p.when ? b : "No date", dark.ink);
			size_text(b, sizeof(b), p.size);
			d_text_fit(&f24, tx, y + 48, tw, b, dark.faint);
		}
		ui_button(C_SEND, 0, tx, y + ch - 12 - 72, tw, 72, IC_SEND, "Send", B_MAIN, false);
	}
}

// The shutter, r its ring's outside, about (cx, cy); and a smaller button beside it
static void cam_shutter(int cx, int cy, int r, bool can)
{
	bool down = ui_down(C_SHOOT, 0);
	d_ring((float)cx, (float)cy, (float)r, 7, can ? dark.ink : dark.faint);
	d_disc((float)cx, (float)cy, (float)(down ? r - 22 : r - 14), count_ms ? RGB(214, 60, 40) : can ? dark.ink : dark.plate);
	if (count_ms)
		d_round(cx - 24, cy - 24, 48, 48, 8, RGB(255, 255, 255));
	else
		d_icon(IC_CAMERA, 64, cx - 32, cy - 32, dark.back);
	ui_zone(C_SHOOT, 0, cx - r - 4, cy - r - 4, 2 * r + 8, 2 * r + 8, 0);
}
static void cam_small(int id, int cx, int cy, int icon, uint16_t c, const char *name)
{
	d_disc((float)cx, (float)cy, 46, ui_down(id, 0) ? th.press : dark.plate);
	d_icon(icon, 48, cx - 24, cy - 24, c);
	d_text_c(&f24, cx, cy + 54, name, dark.faint);
	ui_zone(id, 0, cx - 70, cy - 60, 140, ui_wide() ? 146 : 150, 0);
}

static void cam_draw(scr_t *s)
{
	char why[80], shot_why[80], timer[16];
	dark.back = th_night ? th.bg : RGB(14, 18, 20);
	dark.ink = th_night ? th.fg : RGB(236, 240, 236);
	dark.faint = th_night ? th.dim : RGB(156, 168, 162);
	dark.plate = th_night ? th.card : RGB(38, 46, 48);
	int x, y, w, h, st = hw_cam_state(why, sizeof(why)), shot = photo_taken(NULL, shot_why, sizeof(shot_why));
	const bool can = st == CAM_RUNNING && shot != SHOT_SAVING;
	const uint16_t clock = pc.timer ? (th_night ? th.fg : RGB(255, 206, 80)) : dark.ink;
	snprintf(timer, sizeof(timer), "%u s", pc.timer);
	if (!pc.timer)
		snprintf(timer, sizeof(timer), "Timer off");
	ui_body(&x, &y, &w, &h);
	d_fill(x, y, w, h, dark.back);
	if (ui_wide()) {
		// the picture beside the camera itself, which is behind the hole at that end; the rest beside that, with the way back over it
		const box_t at = { d_way == D_RIGHT ? D_W - UI_HOLE_END - CAM_SIDE_H : UI_HOLE_END, y + 2, CAM_SIDE_H, CAM_SIDE_W };
		x = d_way == D_RIGHT ? 0 : at.x + at.w;
		cam_view(at, st, why);
		d_clip(0, y, D_W, h);
		if (st == CAM_RUNNING)
			cam_points();
		ui_icon_button(C_BACK, x + 20, y + 14, 72, IC_BACK, false);
		d_text_fit(&f34b, x + 112, y + 28, 410, s->title, dark.ink);
		cam_says(x + 26, y + 120, 490);
		cam_last(x + 24, y + 186, 500, shot, shot_why);
		x += 681;
		cam_small(C_ALL, x, y + 64, IC_PHOTO, dark.ink, "Photos");
		cam_shutter(x, y + 242, 84, can);
		cam_small(C_TIMER, x, y + 386, IC_CLOCK, clock, timer);
		return;
	}
	cam_view((box_t){ 0, y, LCD_W, CAM_VIEW_H }, st, why);
	d_clip(0, y, LCD_W, h);
	if (st == CAM_RUNNING)
		cam_points();
	y += CAM_VIEW_H + 16;
	cam_says(26, y, LCD_W - 50);
	y += 52;
	cam_last(UI_SIDE, y, UI_W, shot, shot_why);
	y += LAST_H;
	// the shutter, with the timer at its left and all the photos at its right
	int cy = (y + LCD_H) / 2 + 4;
	cam_shutter(LCD_W / 2, cy, 96, can);
	cam_small(C_TIMER, 96, cy, IC_CLOCK, clock, timer);
	cam_small(C_ALL, LCD_W - 96, cy, IC_PHOTO, dark.ink, "Photos");
}

static void cam_ready(scr_t *s)		// sideways it has no bar of its own: the picture is as high as there is room for
{
	// (and it may be turned away and waited with: the screen stays on for as long as the camera does, but for the saver's sake)
	s->flags = (uint8_t)(SCR_PLAIN | SCR_NOTABS | SCR_ARROWS | (ui_wide() ? SCR_FULL : 0) | (saver_on() ? 0 : SCR_LINGERS));
}
static bool cam_key(scr_t *s, const hw_key_t *k)	// the space bar, Enter unless something is marked, or the key with the microphone
{
	(void)s;
	if (k->key != ' ' && k->key != KB_REC && (k->key != K_ENTER || ui_marked()))
		return false;
	if (k->down && !k->again)
		shutter();
	return true;
}

static void cam_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case C_SHOOT: shutter(); break;
	case C_TIMER:
		pc.timer = pc.timer == 0 ? 3 : pc.timer == 3 ? 10 : 0;
		pc_save();
		break;
	case C_LAST: scr_photo_open(&last); break;
	case C_SEND: scr_photo_send(&last, cam_for[0] ? cam_for : NULL); break;
	case C_ALL: scr_photos_open(cam_for[0] ? cam_for : NULL); break;
	case C_AGAIN: hw_cam(false); break;	// (photos_poll starts it again)
	case C_BACK: ui_pop(); break;
	default: break;
	}
}

static bool cam_button(scr_t *s)
{
	(void)s;
	shutter();
	return true;
}

static void cam_tick(scr_t *s)
{
	(void)s;
	uint32_t now = hw_ms();
	static int st_was = -1;
	int st = hw_cam_state(NULL, 0);
	if (st != st_was || hw_cam_serial() != cam_seen) {
		st_was = st;
		cam_seen = hw_cam_serial();
		ui_dirty();
	}
	p4_heading_want();		// the motion sensor, for which way up it is held
	if (count_ms) {
		static int32_t beat;
		int32_t left = (int32_t)(count_ms - now) / 1000;
		if (left != beat) {
			beat = left;
			hw_buzz(15);
			if (S.beep_msg && !voice_busy())
				hw_beep(900, 25);
			ui_dirty();
		}
		if ((int32_t)(now - count_ms) >= 0)
			shoot();
	}
	if (want_ms)
		shoot();
	if (shot_ms && now - shot_ms >= 90u && now - shot_ms < 200u)
		ui_dirty();
	photo_id_t id;
	int shot = photo_taken(&id, NULL, 0);
	if (shot != shot_was) {
		bool mine = shot_was == SHOT_SAVING && shot == SHOT_SAVED;
		if (shot_was == SHOT_SAVING && shot == SHOT_FAILED)
			tell(false);	// it was taken, and couldn't be kept
		shot_was = shot;
		ui_dirty();
		if (mine) {
			last = id;
			have_last = true;
			if (cam_for[0]) {	// it was taken for somebody
				char to[TL_CALL_LEN];
				snprintf(to, sizeof(to), "%s", cam_for);
				scr_photo_send(&last, to);
				return;
			}
		}
	}
	if (have_last && photo_find(&last) < 0 && !photo_listing())	// deleted since
		have_last = false;
	again_when_changed();
}

static void cam_show(scr_t *s)
{
	(void)s;
	photo_id_t id;
	photo_look();
	shot_was = photo_taken(&id, NULL, 0);
	count_ms = want_ms = 0;
	if (shot_was == SHOT_SAVED) {	// the page was left while it was being saved
		last = id;
		have_last = true;
	}
}

static void cam_close(scr_t *s)
{
	(void)s;
	cam_for[0] = 0;
	count_ms = want_ms = 0;
}

void scr_camera_open(const char *to)
{
	pc_load();
	snprintf(cam_for, sizeof(cam_for), "%s", to ? to : "");
	if (to)
		snprintf(cam_title, sizeof(cam_title), "Photo for %s", to);
	cam = (scr_t){ .title = to ? cam_title : "Camera", .ready = cam_ready, .draw = cam_draw, .tap = cam_tap, .tick = cam_tick, .show = cam_show,
		       .close = cam_close, .button = cam_button, .key = cam_key, .flags = SCR_PLAIN | SCR_NOTABS | SCR_ARROWS };
	ui_push(&cam);
}

// ---- All of them -----------------------------------------------------------------------------------------------------
enum { G_PHOTO = 1, G_TAKE };
#define CELLS 60
static photo_id_t cell[CELLS];		// those on the screen as they were drawn: the list moves when one comes
static char grid_for[TL_CALL_LEN], grid_title[40];
static void (*grid_pick)(const photo_id_t *id);	// ... or one of them is wanted for this

static void day_name(char *b, size_t n, uint32_t day, uint32_t today)
{
	static const char *const dow[7] = { "Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri" };	// 2000-01-01 was a Saturday
	char d[24];
	if (!day) {
		snprintf(b, n, "No date");
	} else if (today && day == today) {
		snprintf(b, n, "Today");
	} else if (today && day + 1 == today) {
		snprintf(b, n, "Yesterday");
	} else {
		fmt_when(d, sizeof(d), day * 86400u);
		d[strlen(d) > 6 ? strlen(d) - 6 : 0] = 0;	// (without the hour)
		snprintf(b, n, "%s %s", dow[day % 7], d);
	}
}

static void grid_draw(scr_t *s)
{
	(void)s;
	static int ncell;
	int n = photo_count(), cw = ui_wide() ? 154 : 170, h = ui_wide() ? 116 : 128, gap = 6, x0 = UI_MID - (3 * cw + 2 * gap) / 2, col = 0;
	if (ui_piece() != 1)
		ncell = 0;
	uint32_t last_day = 0xFFFFFFFFu, today = 0;
	if (local_now(&today))
		today /= 86400u;
	if (!n) {
		ui_space(30);
		ui_para(photo_listing() ? "Reading the card" : "No photos yet. Those you take are here, and those other stations send.");
		if (!photo_listing()) {
			static const char *const one_[1] = { "Take one" };
			static const uint8_t ic[1] = { IC_CAMERA };
			ui_buttons(G_TAKE, one_, ic, 1, 0);
		}
		return;
	}
	for (int i = 0; i < n; i++) {
		photo_t p;
		if (!photo_get(i, &p))
			break;
		uint32_t day = p.when / 86400u;
		if (day != last_day) {
			char b[40];
			if (col)
				ui_space(h + gap);
			col = 0;
			last_day = day;
			day_name(b, sizeof(b), day, today);
			ui_head(b);
		}
		int x = x0 + col * (cw + gap), y = ui_y();
		if (ui_visible(y, h) && ncell < CELLS) {
			box_t bx = { x, y, cw, h };
			int st = photo_thumb(&p.id, cw, h, true, put, &bx);
			if (st != PIC_HERE) {
				d_fill(x, y, cw, h, th.card);
				d_icon(st == PIC_NONE ? IC_WARN : IC_PHOTO, 48, x + (cw - 48) / 2, y + (h - 48) / 2, th.dim);
			}
			if (p.id.came) {	// whose: as its file says, or as the sender named it
				char w[12];
				snprintf(w, sizeof(w), "%s", p.i.who[0] ? p.i.who : "Received");
				d_plate(&f24, x + 5, y + h - 20, w, RGB(20, 20, 20), RGB(255, 238, 206));
			}
			if (ui_down(G_PHOTO, ncell))
				d_tint(x, y, cw, h, th.acc, 10);
			cell[ncell] = p.id;
			ui_zone(G_PHOTO, ncell++, x, y, cw, h, 0);
		}
		if (++col == 3) {
			col = 0;
			ui_space(h + gap);
		}
	}
	if (col)
		ui_space(h + gap);
	if (n == PHOTOS_MAX)
		ui_note("The newest 1000. Older ones are on the card, in photos/ and inbox/.");
	else if (!hw_sd_ok())
		ui_note("There is no microSD card: photos are kept in the radio itself, 30 at most.");
}

static void grid_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == UI_ACT0 || id == G_TAKE) {
		scr_camera_open(grid_for[0] ? grid_for : NULL);
	} else if (id == G_PHOTO && arg < CELLS) {
		if (grid_pick)
			grid_pick(&cell[arg]);
		else if (grid_for[0])
			scr_photo_send(&cell[arg], grid_for);
		else
			scr_photo_open(&cell[arg]);
	}
}

static void grid_tick(scr_t *s)
{
	(void)s;
	again_when_changed();
}

static void grid_show(scr_t *s) { (void)s; photo_look(); }

void scr_photos_pick(const char *title, void (*cb)(const photo_id_t *id))
{
	scr_photos_open(NULL);
	snprintf(grid_title, sizeof(grid_title), "%s", title);
	grid.title = grid_title;
	grid_pick = cb;
}

void scr_photos_open(const char *to)
{
	grid_pick = NULL;
	snprintf(grid_for, sizeof(grid_for), "%s", to ? to : "");
	if (to)
		snprintf(grid_title, sizeof(grid_title), "Photo for %s", to);
	grid = (scr_t){ .title = to ? grid_title : "Photos", .draw = grid_draw, .tap = grid_tap, .tick = grid_tick,
			.show = grid_show, .act = { IC_CAMERA } };
	ui_push(&grid);
}

// ---- One of them -----------------------------------------------------------------------------------------------------
static photo_id_t pic;
static char one_title[32];
static int down_x, down_y;
static bool held_down;
enum { O_SEND = 1, O_TV, O_MAP, O_GO };
#define PIC_H 540
static box_t shown;			// where the picture is on the screen

static void one_draw(scr_t *s)
{
	(void)s;
	photo_t p;
	nav_view_t v;
	bool fix = here(&v), there = photo_get(photo_find(&pic), &p);
	char b[96], c[64], d[32];
	int y = UI_BODY_Y;
	(void)fix;
	// (held sideways it is at the left, clear of the camera's hole, and what there is to say of it at the right)
	const bool side = ui_wide();
	const box_t bx = side ? (box_t){ d_way == D_LEFT ? UI_HOLE_END + 6 : 14, y, 560, D_H - y } : (box_t){ 0, y, LCD_W, PIC_H };
	const int mid = bx.x + bx.w / 2;
	shown = bx;
	d_fill(bx.x, y, bx.w, bx.h, th_night ? th.bg : RGB(14, 18, 20));
	photo_view(&pic, bx.w, bx.h, 0);
	int st = photo_view_draw(put, &shown);
	if (st != PIC_HERE) {
		d_icon(st == PIC_NONE ? IC_WARN : IC_PHOTO, 64, mid - 32, y + bx.h / 2 - 60, RGB(150, 160, 156));
		if (st == PIC_NONE)
			d_text_c(&f28, mid, y + bx.h / 2 + 20, "This one can't be shown", RGB(210, 216, 212));
	}
	y += side ? 20 : PIC_H + 14;
	if (!there)
		return;
	if (side) {
		d_shift(bx.x + bx.w + 20 - UI_SIDE);
		d_clip(UI_SIDE, UI_BODY_Y, UI_W, D_H - UI_BODY_Y);
	}
	// when and by whom, where, and how big
	fmt_when(d, sizeof(d), p.when);
	if (p.id.came)			// (slow scan TV doesn't say whose it is, but in the picture itself)
		snprintf(b, sizeof(b), "%s%s", !strcmp(p.i.who, "SSTV") ? "Heard as " : p.i.who[0] ? "From " : "Received", p.i.who);
	else
		snprintf(b, sizeof(b), "Taken here");
	d_text_fit(&f28, UI_SIDE, y, UI_W, p.when ? d : "No date", th.fg);
	d_text_r(&f28, UI_SIDE + UI_W, y, b, th.dim);
	y += f28.line + 4;
	if (p.i.pos) {
		fmt_grid(b, sizeof(b), p.i.lat, p.i.lon);
		fmt_away(c, sizeof(c), &v, p.i.lat, p.i.lon);
		d_text_fit(&f24, UI_SIDE, y, UI_W, b, th.fg);
		d_text_r(&f24, UI_SIDE + UI_W, y, c, th.dim);
	} else {
		d_text_fit(&f24, UI_SIDE, y, UI_W, "It doesn't say where it was taken", th.dim);
	}
	y += f24.line + 4;
	size_text(c, sizeof(c), p.size);
	snprintf(b, sizeof(b), "%u x %u  " T_DOT "  %s  " T_DOT "  %s", p.i.w, p.i.h, c, p.id.name);
	d_text_fit(&f24, UI_SIDE, y, UI_W, b, th.dim);
	y += f24.line + (side ? 40 : 14);
	int w = (UI_W - 12) / 2;
	ui_button(O_SEND, 0, UI_SIDE, y, w, 84, IC_SEND, "Send", B_MAIN, !p.ok);
	ui_button(O_TV, 0, UI_SIDE + w + 12, y, w, 84, IC_TV, "SSTV", B_PLAIN, !p.ok);
	y += 84 + 12;
	ui_button(O_MAP, 0, UI_SIDE, y, w, 84, IC_MAP, "On the map", B_PLAIN, !p.i.pos);
	ui_button(O_GO, 0, UI_SIDE + w + 12, y, w, 84, IC_GOTO, "Go to", B_PLAIN, !p.i.pos);
}

static void one_named(void)
{
	photo_t p;
	bool there = photo_get(photo_find(&pic), &p);
	int i = photo_find(&pic);
	if (there)
		snprintf(one_title, sizeof(one_title), "Photo %d of %d", i + 1, photo_count());
	else
		snprintf(one_title, sizeof(one_title), "Photo");
}

static void step(int by)
{
	photo_t p;
	int i = photo_find(&pic);
	if (i >= 0 && photo_get(i + by, &p)) {
		pic = p.id;
		one_named();
		ui_dirty();
	}
}

static void one_delete(void *c)
{
	(void)c;
	photo_t p;
	int i = photo_find(&pic);
	bool next = photo_get(i + 1, &p) || photo_get(i - 1, &p);
	if (!photo_delete(&pic))
		ui_toast("It couldn't be deleted");
	else
		ui_toast("Deleted");
	if (next) {
		pic = p.id;
		one_named();
	} else {
		ui_pop();
	}
}

// As slow scan TV: by the P4's own radio, or by the DM-32UV when one answers on the cable
static photo_id_t tv_pic;
static void tv_by(int i, void *c)
{
	(void)c;
	if (i)
		scr_dmtv_send(&tv_pic);
	else
		scr_sstv_open(&tv_pic);
}
static void photo_as_tv(const photo_id_t *id)
{
	static const mitem_t it[2] = { { IC_STATIONS, "The P4's own radio", "70 cm, for receivers on upper sideband", 0 },
				       { IC_HANDHELD, "The DM-32", "FM, on the channel it is on", 0 } };
	if (!dm32_app_ready()) {
		scr_sstv_open(id);
		return;
	}
	tv_pic = *id;
	ui_menu("Slow scan TV", "Which radio is to send it?", it, 2, tv_by, NULL);
}

// ... and to send it as a file: with a DM-32UV's data on, that is a way too, and on a Wi-Fi Tropo Chat is
static uint8_t send_way[3 + DM_WAYS];
static void send_by(int i, void *c)
{
	(void)c;
	if (send_way[i] == 0)
		scr_photo_send(&tv_pic, NULL);
	else if (send_way[i] == 2 + DM_WAYS)
		chat_with(&tv_pic);
	else if (send_way[i] > DM_WAYS)
		dm_mail_with(&tv_pic);
	else
		scr_dmdata_send(send_way[i] - 1, &tv_pic);
}
static void photo_as_file(const photo_id_t *id)
{
	static char to[1 + DM_WAYS][40];
	mitem_t it[3 + DM_WAYS];
	int n = 0;
	send_way[n] = 0;
	it[n++] = (mitem_t){ IC_STATIONS, "The P4's own radio", "To a station on its link", 0 };
	for (int w = 0; w < DM_WAYS && dm32_app_ready(); w++) {
		const char *name = dm_data_way(w, to[w], sizeof(to[w]));
		if (!name)
			continue;
		send_way[n] = (uint8_t)(1 + w);
		it[n++] = (mitem_t){ IC_HANDHELD, name, to[w], 0 };
	}
	if (dm32_shows() && dm_mail_photo(to[DM_WAYS], sizeof(to[0]))) {
		send_way[n] = 1 + DM_WAYS;
		it[n++] = (mitem_t){ IC_MAIL, "In an email", to[DM_WAYS], 0 };
	}
	if (chat_on()) {
		send_way[n] = 2 + DM_WAYS;
		it[n++] = (mitem_t){ IC_WIFI, "Tropo Chat", "To everyone on this Wi-Fi", 0 };
	}
	if (n == 1) {
		scr_photo_send(id, NULL);
		return;
	}
	tv_pic = *id;
	ui_menu("Send the photo", "Which way is it to go?", it, n, send_by, NULL);
}

static void one_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	photo_t p;
	if (!photo_get(photo_find(&pic), &p))
		return;
	switch (id) {
	case O_SEND: photo_as_file(&pic); break;
	case O_TV: photo_as_tv(&pic); break;
	case O_MAP: scr_map_photo(&pic); break;
	case O_GO:
		app_lock();
		navigate_goto_point(p.i.lat, p.i.lon, "PHOTO");
		app_unlock();
		scr_pointer_open();
		break;
	case UI_ACT0:
		if (photo_turns(&pic))
			photo_turn(&pic);
		else
			ui_toast("A photo that came like this one can't be turned");
		break;
	case UI_ACT1:
		ui_confirm(p.id.came ? "Delete this photo from the radio?" : "Delete this photo?", "Delete", true, one_delete, NULL);
		break;
	default: break;
	}
}

// On the picture: a tap makes it as big as the screen, a swipe goes to the next one
static bool one_touch(scr_t *s, int f, int ev, int x, int y, uint32_t ms)
{
	(void)ms;
	if (ev == TOUCH_DOWN) {
		if (f || x < 28 || x < shown.x || x >= shown.x + shown.w || y < shown.y || y >= shown.y + shown.h)
			return false;
		down_x = x;
		down_y = y;
		held_down = true;
		return true;
	}
	if (ev != TOUCH_UP || !held_down)
		return true;
	held_down = false;
	int dx = x - down_x, dy = y - down_y, far = s == &wide && abs(dy) > abs(dx) ? dy : dx;
	if (abs(far) > 70 && (s == &wide || abs(dx) > abs(dy))) {
		step(far < 0 ? 1 : -1);
	} else if (abs(dx) < 20 && abs(dy) < 20) {
		if (s == &wide)
			ui_pop();
		else
			ui_push(&wide);
	}
	return true;
}

// Left and right are the photos before and after it, Enter (or the space bar) makes it as big as the screen; up or down mark
// what can be done with it
static bool one_key(scr_t *s, const hw_key_t *k)
{
	const int c = k->key;
	if (ui_marked() || !(c == K_LEFT || c == K_RIGHT || c == K_ENTER || c == ' '))
		return false;
	if (!k->down)
		return true;
	if (c == K_LEFT || c == K_RIGHT)
		step(c == K_RIGHT ? 1 : -1);
	else if (!k->again && s == &wide)
		ui_pop();
	else if (!k->again)
		ui_push(&wide);
	return true;
}

static void one_tick(scr_t *s)
{
	(void)s;
	again_when_changed();
	static uint32_t t;
	if (hw_ms() - t > 1000u) {	// how far away it was moves
		t = hw_ms();
		one_named();
		ui_dirty();
	}
}

static void one_close(scr_t *s)
{
	(void)s;
	photo_view(NULL, 0, 0, 0);
}

static void wide_draw(scr_t *s)
{
	(void)s;
	photo_t p;
	bool lies = !ui_wide() && photo_get(photo_find(&pic), &p) && (p.i.turn & 1 ? p.i.h > p.i.w : p.i.w > p.i.h);
	ui_body(&shown.x, &shown.y, &shown.w, &shown.h);
	d_fill(shown.x, shown.y, shown.w, shown.h, 0);
	photo_view(&pic, shown.w, shown.h, lies ? 1 : 0);	// upright one that is wider than tall lies along the screen
	if (photo_view_draw(put, &shown) == PIC_NONE)
		d_icon(IC_WARN, 64, D_W / 2 - 32, D_H / 2 - 32, RGB(150, 160, 156));
}

void scr_photo_open(const photo_id_t *id)
{
	pic = *id;
	one_named();
	one = (scr_t){ .title = one_title, .draw = one_draw, .tap = one_tap, .touch = one_touch, .tick = one_tick,
		       .close = one_close, .key = one_key, .flags = SCR_PLAIN | SCR_NOTABS | SCR_ARROWS, .act = { IC_TURN, IC_TRASH } };
	wide = (scr_t){ .title = "Photo", .draw = wide_draw, .touch = one_touch, .tick = one_tick, .key = one_key,
			.flags = SCR_PLAIN | SCR_FULL | SCR_NOTABS | SCR_ARROWS };
	ui_push(&one);
}

// ---- Sending one -----------------------------------------------------------------------------------------------------
static photo_id_t out;
static char out_to[TL_CALL_LEN];
static int out_k, out_job;		// which size; the send, once it goes
static bool out_picked;			// ... the size, by hand
enum { S_TO = 1, S_SIZE, S_PLACE, S_GO, S_STOP };
#define SND_FOOT 112

static uint32_t air_of(uint32_t bytes)	// milliseconds, at the best the link could do to that station
{
	app_lock();
	uint32_t a = tl_link_least_air_ms(&LINK, out_to[0] ? out_to : "N0CALL", bytes + 6u + 28u);
	app_unlock();
	return a;
}

static void air_text(char *b, size_t n, uint32_t ms)
{
	unsigned s = (unsigned)((ms + 999u) / 1000u);
	if (s < 60)
		snprintf(b, n, "%u s", s);
	else
		snprintf(b, n, "%u min %u s", s / 60, s % 60);
}

// The biggest that goes in under a minute; failing that, the biggest that goes at all
static int best(const photo_pack_t *p, int n, uint32_t fits)
{
	int any = -1;
	for (int k = 0; k < n; k++) {
		if (!p[k].bytes || p[k].bytes > fits)
			continue;
		if (any < 0)
			any = k;
		if (air_of(p[k].bytes) < 60000u)
			return k;
	}
	return any < 0 ? n - 1 : any;
}

static bool heard_of(const char *call, bool *slow)
{
	bool ok = false;
	*slow = false;
	app_lock();
	const tl_peer_t *p = tl_link_peer(&LINK, call);
	if (p && p->heard_ms) {
		ok = true;
		*slow = p->top == TL_L_SHARED;
	}
	app_unlock();
	return ok;
}

static void snd_draw(scr_t *s)
{
	(void)s;
	static const char *const nm[PHOTO_PACKS] = { "Full", "Large", "Medium", "Small" };
	static const uint16_t side[PHOTO_PACKS] = { 1280, 800, 512, 320 };
	photo_pack_t p[PHOTO_PACKS];
	int n = photo_packs(&out, !pc.no_place, p), y = ui_y();
	uint32_t fits = out_to[0] ? companion_fits(out_to) : COMP_FILE_MAX;
	char b[96], c[48], t[32];
	photo_t ph;
	// which one, and to whom
	d_round(UI_SIDE, y, UI_W, 152, 20, th.card);
	box_t bx = { UI_SIDE + 12, y + 12, 170, 128 };
	if (photo_thumb(&out, bx.w, bx.h, true, put, &bx) != PIC_HERE)
		d_fill(bx.x, bx.y, bx.w, bx.h, th.panel);
	ui_corners(bx.x, bx.y, bx.w, bx.h, 12, th.card);
	int tx = bx.x + bx.w + 18, tw = UI_SIDE + UI_W - 16 - tx;
	bool down = ui_down(S_TO, 0);
	d_text(&f24, tx, y + 14, "To", th.dim);
	d_text_fit(&f34b, tx, y + 40, tw, out_to[0] ? out_to : "Choose", out_to[0] ? th.fg : th.warn);
	d_text(&f28, tx, y + 96, "Change", down ? th.dim : th_night ? th.fg : th.acc);
	ui_zone(S_TO, 0, tx - 10, y, UI_SIDE + UI_W - tx + 10, 152, 0);
	ui_space(152);
	bool slow, known = out_to[0] && heard_of(out_to, &slow);
	if (!known)
		slow = false;
	ui_head("Size");
	if (n < 0) {
		ui_note("This photo can't be unpacked, so it can't be sent.");
		return;
	}
	if (!out_picked && n > 0 && p[n - 1].bytes) {	// as each is packed
		bool all = true;
		for (int k = 0; k < n; k++)
			all &= p[k].bytes != 0;
		out_k = best(p, n, fits);
		out_picked = all;
	}
	ui_card();
	for (int k = 0; k < (n ? n : PHOTO_PACKS); k++) {
		row_t r = { .icon = IC_PHOTO, .label = b, .sub = c };
		if (!n) {
			snprintf(b, sizeof(b), "%s", nm[k]);
			snprintf(c, sizeof(c), "Packing it");
			r.flags = R_OFF;
		} else {
			int long_ = p[k].w > p[k].h ? p[k].w : p[k].h, q = 0;
			while (q < PHOTO_PACKS - 1 && long_ <= side[q + 1])
				q++;
			snprintf(b, sizeof(b), "%s: %u x %u", nm[q], p[k].w, p[k].h);
			if (!p[k].bytes) {
				snprintf(c, sizeof(c), "Packing it");
				r.flags = R_OFF;
			} else {
				size_text(t, sizeof(t), p[k].bytes);
				if (p[k].bytes > fits) {
					snprintf(c, sizeof(c), "%s: too much for %s", t, out_to);
					r.flags = R_OFF;
				} else {
					char a[24];
					air_text(a, sizeof(a), air_of(p[k].bytes));
					snprintf(c, sizeof(c), "%s, %s on the air", t, a);
					r.flags = k == out_k ? R_CHECK : 0;
				}
			}
		}
		ui_row(S_SIZE, k, &r);
	}
	ui_card_end();
	ui_space(10);
	photo_get(photo_find(&out), &ph);
	ui_row(S_PLACE, 0, &(row_t){ .icon = IC_LOCATE, .label = "Say when and where",
				     .sub = "Time, place and callsign", .flags =
				     (uint16_t)(R_SWITCH | (pc.no_place ? 0 : R_ON)) });
	if (!known && out_to[0])
		snprintf(b, sizeof(b), "%s hasn't been heard yet. The times are for a radio with the fast levels and a good signal.",
			 out_to);
	else if (slow)
		snprintf(b, sizeof(b), "%s has the slow level only, as a DM-32UV does: 14 KB at the most.", out_to);
	else
		snprintf(b, sizeof(b), "The times are for a good signal. Nothing is on the air for longer than " APP_AIR_MAX_TEXT ".");
	ui_note(b);
}

static void snd_foot(scr_t *s, int y)
{
	(void)s;
	char b[64];
	int pct = 0;
	bool going = false, bad = false;
	photo_pack_t p[PHOTO_PACKS];
	int n = photo_packs(&out, !pc.no_place, p);
	if (out_job && fmt_send(b, sizeof(b), out_job, out_to, &pct, &going, &bad)) {
		int w = going ? UI_W - 170 : UI_W - 210;
		ui_text(&f28, UI_SIDE, y + 16, w, b, bad ? th.warn : th.fg);
		ui_bar(UI_SIDE, y + 68, w, 18, pct, bad ? th.warn : th.acc);
		if (going)
			ui_button(S_STOP, 0, UI_SIDE + UI_W - 150, y + 14, 150, 84, IC_NONE, "Stop", B_WARN, false);
		else
			ui_button(S_GO, 0, UI_SIDE + UI_W - 190, y + 14, 190, 84, IC_NONE, "Send again", B_PLAIN, false);
		return;
	}
	bool ready = n > 0 && out_k < n && p[out_k].bytes && out_to[0] && p[out_k].bytes <= companion_fits(out_to);
	snprintf(b, sizeof(b), "%s", !out_to[0] ? "Choose who it is for" : !ready && n >= 0 ? "Send" : "Send it");
	ui_button(S_GO, 0, UI_SIDE, y + 14, UI_W, 84, IC_SEND, b, B_MAIN, !ready && out_to[0]);
}

static void out_chosen(const char *call)
{
	snprintf(out_to, sizeof(out_to), "%s", call);
	snprintf(pc.to, sizeof(pc.to), "%s", call);
	pc_save();
	out_picked = false;
	out_job = 0;
}

static void snd_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case S_TO: scr_choose_station("Who is it for?", out_to, out_chosen); break;
	case S_SIZE:
		out_k = arg;
		out_picked = true;
		out_job = 0;
		break;
	case S_PLACE:
		pc.no_place = !pc.no_place;
		pc_save();
		out_job = 0;
		break;
	case S_STOP: companion_cancel(out_job); break;
	case S_GO: {
		photo_pack_t p[PHOTO_PACKS];
		int job = 0;
		if (!out_to[0]) {
			scr_choose_station("Who is it for?", NULL, out_chosen);
			break;
		}
		int e = photo_send(out_k, out_to, &job);
		if (e != COMP_OK) {
			ui_toast("%s", companion_err(e));
			break;
		}
		out_job = job;
		char line[MSG_TEXT + 1], kb[16];
		int n = photo_packs(&out, !pc.no_place, p);
		size_text(kb, sizeof(kb), out_k < n ? p[out_k].bytes : 0);
		photo_line(line, sizeof(line), &out, kb);
		msg_note_out(out_to, line, job);
		break;
	}
	default: break;
	}
}

static void snd_tick(scr_t *s)
{
	(void)s;
	again_when_changed();
	static uint32_t t;
	if (hw_ms() - t > (out_job ? 300u : 1500u)) {
		t = hw_ms();
		ui_dirty();
	}
}

static void snd_close(scr_t *s)
{
	(void)s;
	photo_packs_done();
}

void scr_photo_send(const photo_id_t *id, const char *to)
{
	pc_load();
	out = *id;
	if (to || !out_to[0])
		snprintf(out_to, sizeof(out_to), "%s", to ? to : pc.to);
	out_picked = false;
	out_k = 0;
	out_job = 0;
	snd = (scr_t){ .title = "Send a photo", .draw = snd_draw, .tap = snd_tap, .tick = snd_tick, .close = snd_close,
		       .foot_h = SND_FOOT, .foot = snd_foot };
	ui_push(&snd);
}

static char for_call[TL_CALL_LEN];
static void for_done(int i, void *c)
{
	(void)c;
	if (i == 0)
		scr_camera_open(for_call);
	else
		scr_photos_open(for_call);
}
void scr_photo_for(const char *to)
{
	char t[40];
	static const mitem_t it[2] = { { IC_CAMERA, "Take one", NULL, 0 }, { IC_PHOTO, "Choose one", "Taken before, or received", 0 } };
	snprintf(for_call, sizeof(for_call), "%s", to);
	snprintf(t, sizeof(t), "A photo for %s", for_call);
	ui_menu(t, NULL, it, 2, for_done, NULL);
}

// ---- Behind every screen ---------------------------------------------------------------------------------------------
// The map's tiles, the 3D sea floor and the browser make room for the camera: they are read again when they are looked at. False: in a moment
bool cam_make_room(void)
{
	web_make_room();
	tc_trim();
	deep_close();
	return deep_state() != DEEP_ON && deep_state() != DEEP_OPENING;
}

void photos_poll(void)
{
	static bool on;
	static uint32_t off_ms;
	bool want = ui_top() == &cam && !ui_asleep() && !cam_rests();
	if (on && hw_cam_state(NULL, 0) == CAM_OFF) {	// turned off to be tried again: after a moment
		on = false;
		off_ms = hw_ms();
	}
	if (want != on && (!want || hw_ms() - off_ms > 300u) && (!want || hw_cam_room() || cam_make_room())) {
		on = want;
		if (!want)
			off_ms = hw_ms();
		hw_cam(want);
	}
}
