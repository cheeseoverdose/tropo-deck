// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's screens on a computer, worked with a finger: taps, holds, drags and pinches go in where a finger
// would put them, and what comes out is checked. With a folder's name it also keeps a picture of each screen there
// (make -C host p4-shots)
#include "p4/p4app.h"
#include "dm32.h"
#include "fake_dm32.h"
#include "fake_data.h"
#include "fake_home.h"
#include "fake_cps.h"
#include "fake_stub.h"
#include "../main/p4/hrcodec.h"
#include "../main/p4/kiss.h"
#include "p4/dmfw.h"
#include "p4/sha256.h"
#include "../main/p4/dmcps.h"
#include "p4/dmrdata.h"
#include "p4/linkdata.h"
#include "p4/pack.h"
#include "p4/webp.h"
#include "p4/jpgenc.h"
#include "p4/sstv.h"
#include "p4/tcache.h"
#include "p4/wifi.h"
#include "p4/webkeep.h"
#include "p4/webtask.h"
#include "web.h"
#include "p4/dmapp.h"
#include "p4/dmmail.h"
#include "p4/dmtrk.h"
#include "p4/sats.h"
#include "p4/tidecalc.h"
#include "tv_tone.h"
#include "p4/deep.h"
#include "p4/sea3d.h"
#include "p4/squares.h"
#include "p4_pack.h"
#include "world_jpeg.h"
#include "names.h"
#include "tiles.h"
#include "chat.h"
#include "companion.h"
#include "cw.h"
#include "inbox.h"
#include "kestrel.h"
#include "voice.h"
#include "wspr_svc.h"
#include "aprs/ax25.h"
#include "p4/pkmemo.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

extern uint32_t sim_ms, sim_clock, sim_ms_step;
extern uint16_t sim_stripes;
extern int sim_bt_starts, sim_bt_stops, sim_cam_starts, sim_pct, sim_tv_jobs, sim_motion_how;
extern bool sim_cam_there, sim_cam_room, sim_save_bad[SAVE_N], sim_slow, sim_gps_rests, sim_c6_up, sim_sd_in;
extern uint8_t sim_light;
extern sstv_job_t sim_tv_job;
bool sim_cam_on(void);
extern bool sim_cam_waits;
bool sim_cam_held(void);
void sim_scene(int x, int y, uint8_t c[3]);
extern bool sim_screen_on, sim_ext_antenna, sim_c6, sim_dot, sim_dash;
extern int sim_screen_dead;
extern float sim_heading, sim_pitch, sim_roll;
extern const int16_t *sim_mic;
extern const char *sim_sd;
extern int sim_mic_pairs;
#define M_DEEP_ 16		// the flat map's "3D" button (map.c)
extern size_t sim_room;	// (deep.c: the memory there is for the 3D map)
void sim_touch(const hw_touch_t *t);
bool sim_touch_left(void);
const uint16_t *sim_glass(void);
void sim_gps(const char *line);
bool tnb_glue_init(void);

static const char *dir;
static bool say;			// more is said of what is done
static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// What the scenes leave out (p4_rest.h), each called in the scene whose pages it needs
static void rest_dm32(void), rest_web(void), rest_deep(void), number_in(const char *t);

// ---- Time and fingers ---------------------------------------------------------------------------------------------
static double slowest;			// the longest any turn of the loop took here, and on what screen
static char slow_on[40];
static int aired;			// how many bursts there have been
static void air(void)			// the radio's own task: what is waiting goes out, and nobody answers
{
	static uint32_t sent_ms;	// one is being sent until then
	tl_tx_t *tx = NULL;
	if (sent_ms) {
		if ((int32_t)(sim_ms - sent_ms) < 0)
			return;
		sent_ms = 0;
		tl_link_tx_done(&LINK, sim_ms);
	}
	if (app_radio_on() && !cw_on() && tl_link_poll(&LINK, sim_ms, &tx) && tx) {
		sent_ms = (sim_ms + LINK.tx_air_ms) | 1u;
		aired++;
	}
}

// The DM-32UV's cable has a task of its own on the radio: here it is stepped when it would have run
extern int sim_usb, sim_usb_starts, sim_usb_stops;
extern int sim_kiss_apps, sim_kiss_heard;
extern bool (*sim_kiss_out)(const uint8_t *f, int n);
extern uint32_t sim_usb_plugs;
extern bool sim_usb_on;
extern int sim_beeps, sim_beep_hz, sim_buzz_ms;
extern bool sim_button_down;
extern int sim_web_clients, sim_buzzes, sim_button, sim_frames, sim_tone, sim_ma, sim_locked;
extern wifi_net_t sim_nets[8];
extern int sim_nnets, sim_joins;
extern int sim_web_asks, sim_web_late;
extern char sim_web_last[1200], sim_web_head[4000], sim_web_body[2000], sim_web_saved[400];
extern const char *webtask_try_fall;
extern int sim_web_cut;
extern bool sim_web_stands;
void sim_web_put(const char *url, const void *b, size_t n);
void dm32_task_start(void) {}
static void cable(void)
{
	static uint32_t next, was;
	FK.ms += was ? sim_ms - was : 12;	// (the radio's clock runs with everybody else's)
	was = sim_ms;
	if (!ms_ahead(sim_ms, next) && sim_ms - next > 60)
		next = sim_ms - 60;
	for (int i = 0; i < 6 && !ms_ahead(sim_ms, next); i++) {	// (a request takes the cable some 10 ms)
		const uint32_t w = dm32_step();
		next = w > 10 ? sim_ms + w : next + 10;
	}
}

void sim_kb_on(bool on);
void sim_kb_key(int n, bool down);
void sim_kb_pass(void);
static void gps_second(void);
static void run(int ms)			// the radio's loop, for that long
{
	for (uint32_t end = sim_ms + (uint32_t)ms; (int32_t)(end - sim_ms) > 0;) {
		sim_ms += 12;
		air();
		cable();
		struct timespec t0, t1;
		clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
		ui_loop();
		clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
		double took = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
		if (took > slowest) {
			slowest = took;
			snprintf(slow_on, sizeof(slow_on), "%s", ui_top()->title ? ui_top()->title : "?");
		}
		p4_poll();
		gps_second();
		static uint32_t half;
		if (sim_ms - half > 500u) {
			half = sim_ms;
			aprs_poll();
		}
		static bool on_wifi;	// Tropo Chat's own task, but for its sockets
		if (on_wifi != net_up())
			chat_net(on_wifi = net_up());
		(void)chat_step();
		while (tc_work())
			;
		while (photo_work())
			;
		for (int i = 0; i < 4; i++)
			webtask_work();
		sim_kb_pass();
#ifdef DEEP_THREADS		// (the 3D map's reader and second core are threads then, and need a moment of the real clock)
		usleep(ui_top() == &scr_map ? 500 : 0);
#endif
		if (sim_locked) {	// on the radio nothing else would run from here on
			bad++;
			printf("FAILED: the lock is held after %s\n", ui_top()->title ? ui_top()->title : "?");
			sim_locked = 0;
		}
	}
}

// The picture is the same whatever was in the frame before it was drawn
static void whole(void)
{
	static uint16_t first[LCD_W * LCD_H];
	uint32_t step = sim_ms_step;
	sim_ms_step = 0;
	for (int i = 0; i < 3; i++) {	// (the first of them settles how far down it is)
		sim_stripes = (uint16_t)(sim_stripes * 5u + 0x1234u);
		ui_redraw();
		if (i == 1)
			memcpy(first, sim_glass(), sizeof(first));
	}
	sim_ms_step = step;
	if (memcmp(first, sim_glass(), sizeof(first))) {
		int at = 0;
		while (first[at] == sim_glass()[at])
			at++;
		bad++;
		printf("FAILED: %s leaves what was there at %d, %d%s\n", ui_top()->title ? ui_top()->title : "?", at % LCD_W,
		       at / LCD_W, ui_sheet_up() ? " (a sheet is up)" : "");
	}
}

// (x, y) is where it is on the screen the way that is drawn now; the glass has its own way up
static hw_touch_t now_;
static void finger(int f, bool on, float x, float y, int in_ms)
{
	const float gx = d_way == D_UP ? x : d_way == D_LEFT ? (float)LCD_W - 1 - y : y, gy = d_way == D_UP ? y : d_way == D_LEFT ? x : (float)LCD_H - 1 - x;
	now_.ms = sim_ms + (uint32_t)in_ms;
	now_.on[f] = on;
	now_.x[f] = (int16_t)(gx < 0 ? 0 : gx > LCD_W - 1 ? LCD_W - 1 : gx);
	now_.y[f] = (int16_t)(gy < 0 ? 0 : gy > LCD_H - 1 ? LCD_H - 1 : gy);
	sim_touch(&now_);
}

static void tap(int x, int y)
{
	finger(0, true, (float)x, (float)y, 0);
	finger(0, false, (float)x, (float)y, 60);
	run(110);
	for (int i = 0; i < 60 && sim_touch_left(); i++)	// (turns in which a pass is worked out take longer, and there may have been one or two)
		run(12);
}

static void hold(int x, int y, int ms)
{
	finger(0, true, (float)x, (float)y, 0);
	run(ms);
	finger(0, false, (float)x, (float)y, 0);
	run(40);
}

static void drag(int x0, int y0, int x1, int y1, int ms)
{
	int n = ms / 12;
	finger(0, true, (float)x0, (float)y0, 0);
	for (int i = 1; i <= n; i++)
		finger(0, true, (float)x0 + (float)(x1 - x0) * (float)i / (float)n, (float)y0 + (float)(y1 - y0) * (float)i /
		       (float)n, i * 12);
	finger(0, false, (float)x1, (float)y1, ms + 8);
	run(ms + 30);
}

static void pinch(int cx, int cy, float d0, float d1, int ms)
{
	int n = ms / 12;
	for (int i = 0; i <= n; i++) {
		float d = (d0 + (d1 - d0) * (float)i / (float)n) / 2;
		finger(0, true, (float)cx - d, (float)cy, i * 12);
		finger(1, true, (float)cx + d, (float)cy, i * 12);
	}
	finger(0, false, (float)cx - d1 / 2, (float)cy, ms + 10);
	finger(1, false, (float)cx + d1 / 2, (float)cy, ms + 20);
	run(ms + 60);
}

// A place on the page as it is upright, 540 x 1168, wherever that comes when the radio is held sideways: as far across the page
// and as far down it. In the bar at the very top as far along that
static void there(int *x, int *y)
{
	int bx, by, bw, bh;
	if (d_way == D_UP)
		return;
	ui_body(&bx, &by, &bw, &bh);
	if (*y < UI_STATUS) {
		*x = *x * D_W / LCD_W;
		return;
	}
	*x = bx + *x * bw / LCD_W;
	*y = *y < 140 ? by - 10 : by + 4 + (*y - 140) * (bh - 8) / (LCD_H - 140 - UI_TABS);
	*y = *y > D_H - 4 ? D_H - 4 : *y;
}
static void tap_at(int x, int y) { there(&x, &y); tap(x, y); }
static void hold_at(int x, int y, int ms) { there(&x, &y); hold(x, y, ms); }
static void drag_at(int x0, int y0, int x1, int y1, int ms) { there(&x0, &y0); there(&x1, &y1); drag(x0, y0, x1, y1, ms); }
static void pinch_at(int x, int y, float d0, float d1, int ms) { there(&x, &y); pinch(x, y, d0, d1, ms); }

static void rest(void)			// a list that is going comes to rest: a finger on one that hasn't only stops it
{
	for (int i = 0, at = -1; i < 20 && ui_scrolled() != at; i++) {
		at = ui_scrolled();
		run(i ? 200 : 1300);
	}
}

#define press(id, arg) press_(__LINE__, id, arg)
static bool press_(int line, int id, int arg)	// the thing with this number, wherever it is on the screen
{
	int x, y;
	bool found = ui_find(id, arg, &x, &y);
	for (int i = 0; i < 24 && !found && d_way != D_UP && !ui_sheet_up(); i++) {	// (sideways there is less of a page to be seen at once)
		drag_at(270, i < 12 ? 800 : 400, 270, i < 12 ? 500 : 700, 200);
		rest();
		found = ui_find(id, arg, &x, &y) && y < ui_low() - 20;
	}
	if (!found && !ui_find(id, arg, &x, &y)) {
		printf("FAILED %s:%d: nothing on the screen is %d, %d\n", __FILE__, line, id, arg);
		bad++;
		return false;
	}
	tap(x, y);
	return true;
}

// Tapped after scrolling down to it
static bool reach(int id, int arg)
{
	int x, y;
	for (int k = 0; k < 2; k++) {
		for (int i = 0; i < 24 && (!ui_find(id, arg, &x, &y) || y > ui_low() - 30); i++)
			drag_at(270, 900, 270, 560, 260);
		rest();
		if (ui_find(id, arg, &x, &y))
			break;
		ui_scroll_to(0);		// (it may be farther up)
		run(300);
	}
	return press(id, arg);
}

// The keyboard: each character's key, wherever it is
static void type(const char *s)
{
	for (; *s; s++) {
		const int c = *s;
		int x, y;
		if (ui_find_key(c, &x, &y) || ui_find_key(c >= 'A' && c <= 'Z' ? c + 32 : c >= 'a' && c <= 'z' ? c - 32 : c, &x, &y)) {
			tap(x, y);
		} else {
			printf("no key for %d\n", c);
			bad++;
		}
	}
}

// ---- What the radio hears and where it is -------------------------------------------------------------------------
static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[128];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

// The GPS: a fix a second where it was put last (sky), or none
static void gps_says(bool there, double lat, double lon, int t, double alt, double knots)
{
	char b[120], la[16], lo[16];
	double alat = lat < 0 ? -lat : lat;
	snprintf(la, sizeof(la), "%02d%07.4f", (int)alat, (alat - (int)alat) * 60);
	snprintf(lo, sizeof(lo), "%03d%07.4f", (int)lon, (lon - (int)lon) * 60);
	int at = 21 * 3600 + 1800 + t, hh = at / 3600 % 24, mm = at / 60 % 60, ss = at % 60;	// t: from 21:30 UTC on the 20th
	if (there)
		snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,%s,S,%s,E,1,09,0.9,%.1f,M,0.0,M,,", hh, mm, ss, la, lo, alt);
	else
		snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,,,,,0,00,99.9,,,,,,", hh, mm, ss);
	nmea(b);
	if (there)
		snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,%s,S,%s,E,%.1f,62.0,%02d1226,,,A", hh, mm, ss, la, lo, knots,
			 20 + at / 86400);
	else
		snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,V,,,,,,,%02d1226,,,N", hh, mm, ss, 20 + at / 86400);
	nmea(b);
}
static int t_now(void) { return (int)(app_time() - (9850u * 86400u + 21u * 3600u + 1800u)); }

static struct { bool there; double lat, lon, alt, knots; } sky;
#include "sky_sim.h"
static int sky_least;			// which of the pretend sky's satellites are heard: those stronger than this
static void gps_second(void)		// on the radio the GPS's own task does this
{
	static uint32_t t;
	if (sim_ms - t < 1000u)
		return;
	t = sim_ms;
	if (!sim_gps_rests && app_time())
		gps_says(sky.there, sky.lat, sky.lon, t_now(), sky.alt, sky.knots);
	gps_poll();
	if (!sim_gps_rests && app_time())
		sim_sky(nmea, sky_least);
	gps_poll();
	navigate_poll(hw_ms());
}

static void fix(double lat, double lon, int t, double alt, double knots)
{
	sky.there = true;
	sky.lat = lat;
	sky.lon = lon;
	sky.alt = alt;
	sky.knots = knots;
	gps_says(true, lat, lon, t, alt, knots);
	gps_poll();
	navigate_poll(hw_ms());
}

static void heard(const char *from, const char *info, int rssi, uint8_t top)
{
	tl_hdr_t h = { .kind = TL_K_UI, .level = TL_L_SHARED, .top = top, .nblk = 1, .blen = 100, .burst = 3 };
	snprintf(h.src, sizeof(h.src), "%s", from);
	snprintf(h.dst, sizeof(h.dst), "%s", TL_CALL_ALL);
	uint8_t hb[TL_HDR_LEN];
	tl_hdr_encode(&h, hb);
	tl_rxplan_t plan;
	tl_link_rx_header(&LINK, hb, NULL, rssi, hw_ms(), &plan);
	ax25_frame_t f;
	memset(&f, 0, sizeof(f));
	ax25_addr_parse("APZTDK", 6, &f.dst);
	ax25_addr_parse(from, strlen(from), &f.src);
	f.control = 3;
	f.pid = 0xF0;
	f.info = (const uint8_t *)info;
	f.info_len = (uint16_t)strlen(info);
	uint8_t buf[300];
	size_t n = ax25_encode(&f, buf, sizeof(buf));
	aprs_on_deliver(from, TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)n, TL_L_SHARED, rssi);
	tl_link_rx_end(&LINK, hw_ms());
}

// Whatever page or sheet is up: all that can be pressed on it, upright, can be pressed when the radio is held sideways, either
// way; none of it is behind the camera's hole or off the screen; and no text is cut short there that isn't upright
typedef struct { int id, arg; } what_t;
#define WHATS 1200
static int pages_turned, now_cut;
static char cut_up[400][64], (*cut_to)[64];
static int ncut_up;
static const char *cut_on;
static void cut_short(const char *s)
{
	char b[64];
	snprintf(b, sizeof(b), "%s", s);
	for (int i = 0; i < ncut_up; i++)
		if (!strcmp(cut_up[i], b))
			return;
	if (cut_to) {
		if (ncut_up < 400)
			snprintf(cut_up[ncut_up++], sizeof(b), "%s", b);
		return;
	}
	now_cut++;
	if (say)
		printf("cut short sideways, on %s: %s\n", cut_on, b);
	if (ncut_up < 400)
		snprintf(cut_up[ncut_up++], sizeof(b), "%s", b);	// (once is enough)
}
static int gather(what_t *to, const char *name)
{
	int n = 0, id = 0, arg = 0, box[4];
	bool more = true;
	const int hx = d_way == D_LEFT ? 44 : LCD_H - 1 - 44, hy = 270;	// the hole
	for (int at = 0; more; at += 150) {
		more = ui_scroll_to(at);
		for (int i = 0; i < ui_zones(i, &id, &arg, box); i++) {
			const int mx = box[0] + box[2] / 2, my = box[1] + box[3] / 2;
			if (box[0] < 0 || box[1] < 0 || box[0] + box[2] > D_W || box[1] + box[3] > D_H) {
				bad++;
				printf("FAILED: %s: %d, %d is off the screen\n", name, id, arg);
			}
			if (d_way != D_UP && abs(mx - hx) < 24 && abs(my - hy) < 24) {
				bad++;
				printf("FAILED: %s: %d, %d is behind the camera's hole\n", name, id, arg);
			}
			if (ui_top()->title && !strncmp(ui_top()->title, "Camera", 6) && id == 7)
				id = 10000;	// (sideways its page has a way back of its own)
			if (id < 0 || id > 10002 || id == 10001)	// (the tabs are the same everywhere, and what is under a sheet isn't pressed)
				continue;
			int k = 0;
			while (k < n && (to[k].id != id || to[k].arg != arg))
				k++;
			if (k == n && n < WHATS)
				to[n++] = (what_t){ id, arg };
		}
	}
	return n;
}
// arg false: only the kinds of things are compared. (A photo in a list is known by its place among those that are up at once, and
// sideways there can be more of them)
static int missing(const what_t *a, int na, const what_t *b, int nb, bool args, const char *name, const char *how)
{
	int n = 0;
	for (int i = 0; i < na; i++) {
		int k = 0;
		while (k < nb && (b[k].id != a[i].id || (args && b[k].arg != a[i].arg)))
			k++;
		if (k == nb) {
			n++;
			printf("FAILED: %s: %d, %d %s\n", name, a[i].id, a[i].arg, how);
		}
	}
	return n;
}
enum { WB_ADDR = 1, WB_LOCK, WB_AGAIN, WB_BACK, WB_ON, WB_MARKS, WB_TABS, WB_MENU, WB_APPS, WB_MARK = 11, WB_WIFI = 13, WB_STRIP, WB_STRIP_NO, WB_FELL, WB_FELL2, WB_FIND,
       WB_FIND_UP, WB_FIND_DOWN, WB_FIND_NO, WB_NEXT, WB_HIDE };	// webscr.c's
static bool web_typed_in(bool keys)	// something is typed into a page: with the keys up on the screen, or even without
{
	static web_view_t v;
	int x, y;
	if (ui_top() != &scr_web)
		return false;
	webtask_view(&v);
	return ui_find(WB_HIDE, -1, &x, &y) || (!keys && v.typing);
}
static bool deep_page(void) { return ui_top() == &scr_map && (P4.map_show & MAPS_DEEP) && ui_app_now() == &app_maps; }
static void turned(const char *name)
{
	static what_t up[WHATS], on[WHATS];
	if (d_way != D_UP || ui_asleep() || deep_page())	// (what moves by itself has its own tests)
		return;
	ui_held(D_LEFT);
	ui_redraw();
	if (d_way == D_UP) {		// a finger holds something: it doesn't turn
		ui_held(D_UP);
		return;
	}
	ui_held(D_UP);
	ui_redraw();
	const int at = ui_scrolled(), before = bad;
	ncut_up = 0;
	cut_on = name;
	d_cut_short = cut_short;
	cut_to = cut_up;
	int n = gather(up, name);
	cut_to = NULL;
	if (web_typed_in(true)) {	// (sideways the address's bar makes room for what is typed)
		int k = 0;
		for (int i = 0; i < n; i++)
			if (up[i].id > WB_AGAIN)
				up[k++] = up[i];
		n = k;
	}
	for (int way = D_LEFT; way <= D_RIGHT; way++) {
		ui_held(way);
		ui_redraw();
		CHECK(d_way == way);
		const int m = gather(on, name);
		bad += missing(up, n, on, m, true, name, way == D_LEFT ? "isn't there with its top to the left" : "isn't there with its top to the right");
		bad += missing(on, m, up, n, false, name, "is there only sideways");
	}
	d_cut_short = NULL;
	ui_held(D_UP);
	ui_scroll_to(at);
	run(48);			// (what another picture had to be read for is there again)
	checks++;
	pages_turned++;
	if (bad != before && say)
		printf("  (%d upright)\n", n);
}

// ... and all of it can be come to with the arrows of LilyGO's keyboard, which has the radio on its side: from the first thing on the
// page each of the four is tried, and from whatever that comes to, and so on. (Of a list of hundreds only down it)
extern bool sim_kb;
static int pages_keyed;
static void keyed(const char *name)
{
	static what_t on[WHATS], met[WHATS + 1];
	static int far[WHATS + 1];		// how far down the page was when that was come to
	if (d_way != D_UP || ui_asleep() || deep_page() || web_typed_in(false))	// (what is typed into has the keys)
		return;
	ui_held(D_RIGHT);
	ui_redraw();
	if (d_way == D_UP) {
		ui_held(D_UP);
		return;
	}
	sim_kb = true;
	const uint32_t step = sim_ms_step;
	sim_ms_step = 0;			// (all of it in no time)
	const int at = ui_scrolled(), before = bad, mods = ui_top() == &scr_map || !strcmp(ui_top()->title, "CW") ? KB_SHIFT : 0;
	const int n = gather(on, name);
	int m = 0, id, arg, box[4];
	ui_scroll_to(0);
	ui_unmark();
	ui_try_key(KB_HOME, 0);
	if (!ui_mark_at(&id, &arg, box) && ui_top()->flags & SCR_NOTABS)	// (a page with keys of its own marks nothing by itself)
		ui_try_key(KB_TAB, 0);
	if (!ui_mark_at(&id, &arg, box))
		ui_try_key(K_DOWN, mods);
	for (int i = 0; i < 4 && !ui_mark_at(&id, &arg, box); i++)	// (and one with nothing to press has its bar: once it is at its top again)
		ui_try_key(K_UP, mods);
	if (ui_mark_at(&id, &arg, box)) {
		met[0] = (what_t){ id, arg };
		far[0] = ui_scrolled();
		m = 1;
	}
	for (int i = 0; i < m; i++)
		for (int to = K_UP; to <= K_RIGHT; to++) {
			if (n > 150 && to != K_DOWN)
				continue;
			ui_scroll_to(far[i]);
			ui_mark(met[i].id, met[i].arg);
			ui_redraw();
			if (to >= K_LEFT && ui_mark_slides())
				continue;		// (that would move it)
			for (int again = 0, was = far[i]; again < 12; again++) {	// (where there is only text it goes by a piece at a time)
				ui_try_key(to, mods);
				if (ui_scrolled() == was)
					break;
				// (with nothing to press on the screen the way back is marked, and the next one goes on from there)
				if (ui_mark_at(&id, &arg, box) && (id != met[i].id || arg != met[i].arg) && !(to == K_DOWN && id == 10000))
					break;
				was = ui_scrolled();
			}
			if (!ui_mark_at(&id, &arg, box))
				continue;
			int k = 0;
			while (k < m && (met[k].id != id || met[k].arg != arg))
				k++;
			if (k == m && m < WHATS) {
				met[m] = (what_t){ id, arg };
				far[m++] = ui_scrolled();
			}
		}
	for (int k = 0; k < n; k++) {
		// Esc is the way back, on every page; the camera that rests is woken by any key; and a photo among messages is known by its
		// place among those on the screen
		bool same = on[k].id == 10000 || (n > 150 && on[k].id >= 9000) || (on[k].id == 6 && !strncmp(ui_top()->title, "Camera", 6));
		for (int q = 0; q < m && ui_top()->foot_h && on[k].id == 6; q++)
			same |= met[q].id == 6;
		if (same)
			met[m < WHATS ? m++ : m] = on[k];
	}
	bad += missing(on, n, met, m, true, name, "can't be come to with the arrows");
	ui_unmark();
	sim_kb = false;
	sim_ms_step = step;
	ui_held(D_UP);
	ui_scroll_to(at);
	checks++;
	pages_keyed++;
	if (bad != before && say)
		printf("  (%d of %d)\n", m, n);
}

static void shot(const char *name)
{
	ui_dirty();
	run(24);
	if (!ui_asleep())
		whole();
	if (!dir) {
		keyed(name);
		turned(name);
		return;
	}
	char p[200];
	snprintf(p, sizeof(p), "%s/%s.ppm", dir, name);
	FILE *f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", D_W, D_H);		// the way it is held
	const uint16_t *fb = sim_glass();
	static uint8_t row[LCD_H * 3];
	for (int y = 0; y < D_H; y++) {
		for (int x = 0; x < D_W; x++) {
			const int gx = d_way == D_UP ? x : d_way == D_LEFT ? LCD_W - 1 - y : y, gy = d_way == D_UP ? y : d_way == D_LEFT ? x : LCD_H - 1 - x;
			uint16_t c = fb[gy * LCD_W + gx];
			if ((gx - 270) * (gx - 270) + (gy - 44) * (gy - 44) < 20 * 20)	// the camera's hole in the glass
				c = 0;
			row[3 * x] = (uint8_t)((c >> 11) * 255 / 31);
			row[3 * x + 1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
			row[3 * x + 2] = (uint8_t)((c & 31) * 255 / 31);
		}
		fwrite(row, 3, (size_t)D_W, f);
	}
	fclose(f);
}

static void home(void)
{
	if (ui_sheet_up())
		ui_sheet_close();
	ui_tab(TAB_HOME);
	run(2700);			// any toast gone
}

// Something like talking: a buzz that comes and goes four times a second
static void babble(int16_t *out, int n, int rate, int step)
{
	for (int i = 0; i < n; i++) {
		float t = (float)i / (float)rate, env = sinf(3.14159f * 4.0f * t), v = 0;
		for (int h = 1; h < 12; h++)
			v += sinf(6.28318f * 130.0f * (float)h * t + (float)h) / (float)h;
		out[i * step] = (int16_t)(4000.0f * v * env * env);
	}
}

// ---- The walk -----------------------------------------------------------------------------------------------------
// Home's tiles: press(7, one of these)
enum { T_VOICE, T_CAM, T_PHOTOS, T_CW, T_WSPR, T_WX, T_KES, T_PHONE, T_RADIO, T_BAT, T_SET, T_ABOUT, T_TIDES };
static bool count_wpt(const nav_wpt_t *w, void *c) { (void)w; ++*(int *)c; return true; }
static int wpt_n(void)
{
	int n = 0;
	run(60);
	navigate_poll(hw_ms());
	navigate_wpt_each(count_wpt, &n);
	return n;
}

static void test_home(void)
{
	shot("01_home_first");
	CHECK(ui_find(4, -1, &(int){ 0 }, &(int){ 0 }));	// asks for the callsign
	press(4, -1);
	shot("02_radio_first");
	press(2, -1);			// the callsign
	shot("03_callsign_empty");
	type("ZL0TST");
	shot("04_callsign_typed");
	type("\n");
	CHECK(strcmp(S.call, "ZL0TST") == 0);
	press(3, -1);			// the SSID
	press(1, 7);			// 7 on the pad
	shot("05_ssid");
	press(7, -1);
	CHECK(S.ssid == 7);
	press(3, -1);			// nought is a number too, and 07 is 7
	press(1, 0);
	press(7, -1);
	CHECK(S.ssid == 0);
	press(3, -1);
	press(1, 0);
	press(1, 7);
	press(7, -1);
	CHECK(S.ssid == 7);
	home();
	shot("06_home_no_fix");
}

static void walk_there(void)
{
	for (int i = 0; i < 90; i++) {
		sim_ms += 1000;
		double k = i / 90.0;
		fix(-39.2130 + 0.014 * k + 0.0012 * sin(k * 9), 175.5480 + 0.021 * k + 0.0009 * cos(k * 13), i, 1120 + 260 * k, 2.1);
	}
	navigate_mark_at(-392010000, 1755600000, "HUT");
	navigate_poll(hw_ms());
	navigate_mark_at(-391960000, 1755730000, "SADDLE");
	navigate_poll(hw_ms());
	navigate_mark_at(-392090000, 1755560000, "CAR");
	navigate_poll(hw_ms());
	heard("ZL2TDK-7", "!3911.70S/17534.50E[Up on the ridge, all OK", -96, TL_L_FSK38K);
	sim_ms += 40000;
	heard("ZL1DMR-7", "!3912.20S/17533.10E-Base camp", -88, TL_L_SHARED);
	sim_ms += 20000;
	heard("ZL2WX-13", "!3911.10S/17533.60E_225/012g020t054r000p000P000h78b10132Hut roof", -103, TL_L_SHARED);
	sim_ms += 30000;
	heard("ZL1DMR-7", ":ZL0TST-7 :Kettle's on. How far off are you?{12", -88, TL_L_SHARED);
	fix(-39.1990, 175.5690, 91, 1385, 2.4);
	run(200);
}

// How much of the map is in a color: the letters of the sea floor's names, which nothing else on it is in
static int inked(uint16_t c)
{
	int n = 0;
	for (int i = LCD_W * UI_STATUS; i < LCD_W * (LCD_H - UI_TABS); i++)
		n += sim_glass()[i] == c;
	return n;
}

static void test_map(void)
{
	press(10001, TAB_MAP);
	CHECK(ui_tab_now() == TAB_MAP);
	run(400);
	CHECK(!strcmp(map_layer_name(), "Topo map"));
	shot("10_map");
	drag_at(270, 700, 180, 480, 240);
	shot("11_map_moved");
	run(1500);
	shot("12_map_at_rest");
	press(4, -1);			// back to here
	run(300);
	pinch_at(270, 560, 160, 330, 300);
	run(500);
	shot("13_map_zoomed");
	tap_at(300, 500);			// twice: in
	tap_at(300, 500);
	run(700);
	pinch_at(270, 560, 420, 90, 300);
	pinch_at(270, 560, 420, 160, 300);
	run(900);
	shot("14_map_out");
	int before = wpt_n();
	hold_at(330, 420, 600);		// that spot
	shot("15_map_spot");
	press(10, -1);			// marked
	CHECK(wpt_n() == before + 1);
	run(3000);
	press(1, -1);
	shot("16_map_layers");
	press(10002, 1);		// the aerial photos
	run(400);
	CHECK(!strcmp(map_layer_name(), "Aerial photos"));
	shot("17_map_aerial");
	const uint16_t water = RGB(0, 56, 150), closed = RGB(190, 16, 16);
	CHECK(!inked(water) && !inked(closed));
	press(1, -1);
	press(10002, 2);
	run(400);
	CHECK(!strcmp(map_layer_name(), "Sea floor"));
	shot("18_map_sea");
	if (!dir) {			// the sea floor's names, in the middle of it and away from the buttons
		scr_map_station("ZL1DMR-7");	// (a card at the bottom: they keep clear of that too)
		run(400);
		press(6, -1);
		run(400);
		press(4, -1);
		run(900);
		whole();
		CHECK(inked(water) > 100 && inked(closed) > 300);
		drag_at(300, 600, 200, 480, 200);	// and they are there while it moves
		CHECK(inked(water) > 60);
		press(4, -1);
		run(900);
	}
	if (!dir) {			// the sea floor in its other colours: a row of its own in the menu, and light names
		char p[200];
		snprintf(p, sizeof(p), "%s/maps/sea/colours.txt", hw_sd_root());
		FILE *f = fopen(p, "w");
		fprintf(f, "# colours 1\nDark\nsea\tcee4f2\t000000\nland\t3a280c\tffffff\nname\tf8fcf8\t000000\n"
			"water\t8ccbff\nclosed\tff6a6a\nc\t1234\t45bf\n");
		fclose(f);
		tc_open(hw_sd_root());
		const uint16_t light = RGB(0x8c, 0xcb, 0xff), red = RGB(0xff, 0x6a, 0x6a);
		int x, y;
		press(1, -1);
		CHECK(ui_find(10002, 3, &x, &y) && ui_find(10002, 7, &x, &y));	// one row more: the four after it are still there
		press(10002, 3);
		run(900);
		whole();
		CHECK(!strcmp(map_layer_name(), "Sea floor, dark") && tiles_dark());
		CHECK(inked(light) > 60 && inked(red) > 200 && !inked(water) && !inked(closed));
		uint32_t show = P4.map_show;
		press(1, -1);
		press(10002, 4);	// the row after it is the stations', as before
		CHECK((P4.map_show ^ show) == MAPS_STATIONS && tiles_dark());
		press(1, -1);
		press(10002, 4);
		CHECK(P4.map_show == show);
		CHECK(map_toggle_layer() && !tiles_dark() && !strcmp(map_layer_name(), "Topo map"));	// on round: the next pack
		press(1, -1);
		press(10002, 2);	// and the sea floor's own row is its own colours
		run(900);
		whole();
		CHECK(!strcmp(map_layer_name(), "Sea floor") && !tiles_dark() && inked(water) > 60 && !inked(light));
		CHECK(map_toggle_layer() && !strcmp(map_layer_name(), "Sea floor, dark"));	// the sea floor, then the dark one
		for (int i = 0; i < 30; i++) {	// out past every pack: the screen is filled as dark as the map, not pale
			press(3, -1);
			run(300);
		}
		whole();
		CHECK(inked(RGB(0x3a, 0x28, 0x0c)) > LCD_W * 200 && !inked(RGB(238, 236, 226)) && !inked(RGB(206, 228, 242)));
		remove(p);
		tc_open(hw_sd_root());
		CHECK(!tiles_dark_has() && !strcmp(map_layer_name(), "Sea floor"));	// a card without them: its own
	}
	press(1, -1);
	press(10002, 0);
	run(400);
	CHECK(!strcmp(map_layer_name(), "Topo map"));
	scr_map_station("ZL1DMR-7");
	run(400);
	shot("19_map_station");
	press(8, -1);			// go to them
	run(400);
	shot("20_map_going");
	press(5, -1);
	shot("21_pointer");
	nav_view_t v;
	navigate_poll(hw_ms());
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_POINT);
}

static void test_nav(void)
{
	press(10001, TAB_NAV);
	shot("22_navigate");
	press(3, -1);
	shot("23_waypoints");
	press(1, 1);
	shot("24_waypoint");
	press(3, -1);			// renamed
	for (int i = 0; i < 10; i++)
		type("\b");
	type("BIVVY 2");
	shot("25_rename");
	type("\n");
	navigate_poll(hw_ms());
	ui_pop();
	run(100);
	shot("26_waypoints_after");
	ui_tab(TAB_NAV);
	run(60);
	press(4, -1);			// courses
	press(1, -1);
	type("LOOP");
	type("\n");
	shot("27_course_new");
	press(1, 0);
	press(1, 2);
	press(1, 1);
	shot("28_course_points");
	press(UI_ACT1, -1);
	navigate_poll(hw_ms());
	run(2800);
	shot("29_courses");
	press(2, 0);
	shot("30_course_menu");
	press(10002, 0);		// follow it
	navigate_poll(hw_ms());
	run(200);
	nav_view_t v;
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_COURSE && v.target.legs == 3);
	shot("31_pointer_course");
	ui_tab(TAB_NAV);
	run(60);
	reach(9, -1);
	shot("32_trip");
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("33_trip_more");
}

static void test_compass(void)
{
	scr_compass_open();
	run(200);
	shot("34_compass_new");
	press(1, -1);
	for (int i = 0; i < 400; i++) {	// turned every way
		sim_heading = (float)(i * 7 % 360);
		sim_pitch = 80.0f * sinf((float)i * 0.09f);
		sim_roll = (float)(i * 11 % 360);
		run(24);
		if (i == 30)
			shot("35_compass_turning");
		if (P4.calibrated)
			break;
	}
	CHECK(P4.calibrated == 1);
	CHECK(abs(P4.off[0] - 120) < 8 && abs(P4.off[1] + 310) < 8 && abs(P4.off[2] - 80) < 8);
	sim_pitch = 40;
	sim_roll = 0;
	sim_heading = 100;
	run(2500);
	float h;
	// and the variation there is 21.6 degrees east. Drawn sideways, ahead is what is up on the screen, a quarter turn from the top
	const float side = d_way == D_UP ? 0 : d_way == D_LEFT ? 90 : -90;
	CHECK(p4_heading(&h) && fabsf(h - side - 121.6f) < 2.5f);
	shot("36_compass");
	ui_pop();
	run(100);
	for (int i = 0; i < 8; i++) {	// standing still, the pointer goes by the compass
		sim_ms += 1000;
		fix(-39.1990, 175.5690, 120 + i, 1385, 0);
	}
	scr_pointer_open();
	run(2000);
	shot("37_pointer_compass");
	navigate_stop();
	navigate_poll(hw_ms());
	run(100);
	shot("38_pointer_none");
}

static void test_messages(void)
{
	home();
	CHECK(msg_unread() == 1);
	press(10001, TAB_MSG);
	shot("40_messages");
	press(1, 0);
	CHECK(msg_unread() == 0);
	shot("41_thread");
	press(1, -1);
	type("On the ridge, half an hour");
	shot("42_typing");
	int n = msg_count();
	type("\n");
	CHECK(msg_count() == n + 1);
	CHECK(strcmp(msg_at(0)->text, "On the ridge, half an hour") == 0);
	shot("43_thread_sent");
	press(3, -1);
	shot("44_quick");
	press(10002, 0);
	CHECK(strncmp(msg_at(0)->text, "I'm at NZTM ", 12) == 0);
	run(3000);
	home();
	int buzzed = sim_buzzes;
	heard("ZL2TDK-7", ":ZL0TST-7 :Made it to the saddle, view's great{31", -94, TL_L_FSK38K);
	run(100);
	CHECK(sim_buzzes == buzzed + 1);
	shot("45_banner");
	press(10006, -1);
	run(100);
	shot("46_thread_banner");
	// one nobody answers can be sent again from where it is, whatever comes in meanwhile
	msg_send("ZL1DMR-7", "Anybody there");
	for (int i = 0; i < 6; i++) {
		sim_ms += 250000;
		aprs_poll();
	}
	CHECK(msg_at(0)->flags & MSG_FAILED);
	scr_thread_open("ZL1DMR-7");
	run(60);
	int last = 0, bx, by;
	while (ui_find(4, last + 1, &bx, &by))
		last++;
	CHECK(ui_find(4, last, &bx, &by));
	heard("ZL1DMR-7", ":ZL0TST-7 :Back at the hut{40", -90, TL_L_SHARED);
	finger(0, true, (float)bx, (float)by, 0);
	finger(0, false, (float)bx, (float)by, 2);
	run(24);
	CHECK(ui_sheet_up());
	shot("46_send_again");
	press(10004, -1);
	CHECK(strcmp(msg_at(0)->text, "Anybody there") == 0 && !(msg_at(0)->flags & MSG_IN));
	run(3000);
	press(10001, TAB_STA);
	shot("47_stations");
	press(1, 0);
	shot("48_station");
	drag_at(270, 900, 270, 400, 200);
	run(900);
	shot("49_station_more");
}

static void test_radio(void)
{
	home();
	press(7, T_RADIO);
	shot("50_radio");
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("51_radio_more");
	scr_radio_open();
	drag_at(270, 300, 270, 1000, 200);
	run(900);
	press(4, -1);
	shot("52_frequency");
	press(10002, FREQ_SPOTS);
	shot("53_frequency_typed");
	const int k[] = { 4, 3, 3 };
	for (int i = 0; i < 3; i++)
		press(1, k[i]);
	press(2, -1);
	press(1, 1);
	press(1, 0);
	press(1, 0);
	shot("54_frequency_433");
	press(7, -1);
	CHECK(S.freq_hz == 433100000u);
	press(4, -1);
	press(10002, 0);
	CHECK(S.freq_hz == FREQ_DEFAULT_HZ);
	reach(6, -1);			// the antenna: only after a yes
	shot("55_antenna");
	CHECK(!sim_ext_antenna);
	press(10005, -1);
	CHECK(!sim_ext_antenna);
	reach(6, -1);
	press(10004, -1);
	CHECK(sim_ext_antenna && P4.ext_antenna);
	reach(6, -1);
	CHECK(!sim_ext_antenna);
	run(2800);
	reach(12, -1);			// the trim, with a sign and a point
	press(1, 1);
	press(2, -1);
	press(1, 5);
	press(3, -1);
	shot("56_trim");
	press(7, -1);
	CHECK(S.trim_cppm == -150);
	S.trim_cppm = 0;
}

static void test_settings(void)
{
	home();
	press(7, T_SET);
	shot("57_settings");
	int x, y;
	CHECK(ui_find(1, -1, &x, &y));
	drag(x - 210, y, x + 230, y, 200);
	CHECK(S.brightness == 16);
	drag(x + 230, y, x + 15, y, 200);
	CHECK(S.brightness >= 8 && S.brightness <= 10);
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("58_settings_more");
	drag_at(270, 900, 270, 300, 200);
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("59_settings_end");
	reach(9, -1);
	shot("60_hardware");
	home();
	press(7, T_SET);
	reach(7, -1);			// what the map shows: those on the card, and the one that is picked
	shot("60_settings_map");
	press(10002, 2);
	CHECK(!strcmp(map_layer_name(), "Sea floor"));
	reach(7, -1);
	press(10002, 0);
	CHECK(!strcmp(map_layer_name(), "Topo map"));
	tc_open("/nowhere");
	reach(7, -1);
	CHECK(ui_sheet_up() && !ui_find(10002, 0, &x, &y) && !ui_find(10002, 1, &x, &y) && ui_find(10002, 3, &x, &y));
	tc_open(hw_sd_root());
	drag(4, 300, 300, 310, 160);	// a sheet goes by the same swipe a screen does
	CHECK(!ui_sheet_up() && ui_top() != &scr_home);
	drag_at(270, 500, 270, 900, 60);	// while the list is still going, the tabs work
	press(10001, TAB_NAV);
	CHECK(ui_tab_now() == TAB_NAV);
	home();
	press(7, T_ABOUT);
	shot("61_about");
	S.night = true;
	d_theme(true);
	home();
	shot("62_home_night");
	ui_tab(TAB_MAP);
	run(400);
	shot("63_map_night");
	S.night = false;
	d_theme(false);
}

static void test_cw(void)
{
	home();
	press(7, T_CW);
	run(300);
	CHECK(cw_on());
	shot("70_cw");
	int x, y;
	CHECK(ui_find(7, 0, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(60);
	CHECK(hw_cw_key());
	shot("71_cw_down");
	finger(0, false, (float)x, (float)y, 0);
	run(60);
	CHECK(!hw_cw_key());
	press(3, -1);
	shot("72_cw_key");
	press(10002, 2);		// iambic B
	run(100);
	shot("73_cw_paddles");
	// both paddles at once, two fingers: dots and dashes in turn
	int x2, y2;
	CHECK(ui_find(7, 0, &x, &y) && ui_find(7, 1, &x2, &y2));
	finger(0, true, (float)x, (float)y, 0);
	finger(1, true, (float)x2, (float)y2, 4);
	run(24);
	int marks = 0;
	bool was = false;
	for (int i = 0; i < 300; i++) {
		sim_ms += 4;
		bool k = hw_cw_key();
		marks += k && !was;
		was = k;
	}
	unsigned unit = 1200u / CW.wpm;	// a dot and a dash and their gaps are 6 units
	CHECK(marks >= (int)(1200u / (3u * unit)) - 1 && marks <= (int)(1200u / (3u * unit)) + 2);
	finger(0, false, (float)x, (float)y, 0);
	finger(1, false, (float)x2, (float)y2, 4);
	run(24);
	for (int i = 0; i < 200; i++) {	// what a squeeze leaves goes out, and then nothing
		sim_ms += 4;
		was = hw_cw_key();
	}
	CHECK(!was);
	press(5, -1);
	type("CQ");
	type("\n");
	CHECK(cw_sending());
	run(100);
	shot("74_cw_sending");
	press(6, -1);
	CHECK(!cw_sending());
	press(1, -1);			// the editor is over it: still on
	CHECK(cw_on());
	shot("75_cw_speed");
	press(7, -1);
	CHECK(cw_on());
	press(10000, -1);
	run(60);
	CHECK(!cw_on());
	P4.keyer = KEYER_STRAIGHT;
}

static void test_voice(void)
{
	static int16_t pcm[8000 * 8], mic[2 * 16000 * 8];
	static uint8_t file[VOICE_FILE_MAX], msg[VOICE_FILE_MAX + 100];
	home();
	voice_start();
	(void)voice_delete_all();
	VOICE.autoplay = false;
	VOICE.to[0] = 0;
	babble(pcm, 8000 * 8, 8000, 1);
	static const struct { const char *from; int s, mode; } came[2] = { { "ZL2TDK-7", 6, VOICE_M_3200 },
		{ "ZL1DMR-7", 4, VOICE_M_1300 } };
	for (int i = 0; i < 2; i++) {
		uint32_t len = voice_encode(came[i].mode, pcm, 8000u * (uint32_t)came[i].s, file, sizeof(file));
		uint32_t h = inbox_file_begin("voice-00003.c2", msg);
		memcpy(msg + h, file, len);
		inbox_file_end(msg, len);
		aprs_on_deliver(came[i].from, "ZL0TST-7", TL_PT_FILE, msg, h + len, TL_L_SHARED, -90);
	}
	run(100);
	shot("80_home_memo");
	run(7000);
	press(7, T_VOICE);
	shot("81_voice_to");
	press(1, -1);
	shot("82_voice_choose");
	press(10002, 1);
	babble(mic, 16000 * 8, 16000, 2);
	sim_mic = mic;
	sim_mic_pairs = 16000 * 8;
	int x, y;
	CHECK(ui_find(2, -1, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(30);
	voice_status_t st;
	for (int i = 0; i < 400; i++) {
		voice_step();
		voice_status(&st);
		if (st.rec_ms >= 3300)
			break;
	}
	run(120);
	voice_status(&st);
	CHECK(st.state == VS_REC);
	shot("83_voice_talking");
	finger(0, false, (float)x, (float)y, 0);
	run(30);
	voice_step();
	voice_step();
	shot("84_voice_packing");
	while (voice_step())
		;
	run(100);
	voice_status(&st);
	CHECK(st.have_last && st.send_id);
	shot("85_voice_sent");
	press(3, -1);
	shot("86_memos");
	press(1, 0);
	for (int i = 0; i < 60; i++)
		voice_step();
	voice_status(&st);
	CHECK(st.state == VS_PLAY);
	CHECK(ui_find(1, 1, &x, &y));
	hold(x, y, 650);
	shot("87_memo_menu");
	ui_sheet_close();
	ui_pop();
	run(60);
	shot("88_voice_playing");
	while (voice_step())
		;
	press(5, -1);
	shot("89_voice_settings");
	reach(6, -1);
	for (int i = 0; i < 40; i++) {
		voice_step();
		run(12);
	}
	shot("90_mic_test");
	home();
	voice_status(&st);
	for (int i = 0; i < 10; i++)
		voice_step();
	voice_status(&st);
	CHECK(st.state == VS_IDLE);
}

static void test_more(void)
{
	home();
	press(7, T_WSPR);
	shot("91_wspr");
	press(1, -1);
	shot("92_wspr_every");
	ui_sheet_close();
	home();
	press(7, T_WX);
	shot("93_weather");
	press(1, -1);
	shot("94_kestrel");
	kestrel_set_on(true);
	bl_kestrel_t k = { 0 };
	k.have[KD_TEMP] = k.have[KD_RH] = k.have[KD_PRESS] = k.have[KD_DA] = true;
	k.v[KD_TEMP] = 1184;
	k.v[KD_RH] = 7710;
	k.v[KD_PRESS] = 8561;
	k.v[KD_DA] = 14240;
	kesc_state(KS_READY, "Connected");
	kesc_reading(&k);
	run(300);
	shot("95_kestrel_on");
	kestrel_set_on(false);
	// the chip its Bluetooth is in doesn't answer: that is said, and it is tried again when it is wanted again
	int starts = sim_bt_starts;
	kes_status_t ks;
	kestrel_set_on(true);
	kesc_failed("The Wi-Fi and Bluetooth chip doesn't answer");
	kestrel_status(&ks);
	CHECK(ks.failed && ks.text[0] == 'T' && kestrel_available());
	run(300);
	shot("95_kestrel_failed");
	kestrel_set_on(false);
	kestrel_set_on(true);
	kestrel_status(&ks);
	CHECK(!ks.failed && sim_bt_starts == starts + 1);
	kestrel_set_on(false);
	home();
	press(7, T_PHONE);
	run(100);
	shot("96_phone");
	sim_web_clients = 1;
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("97_phone_more");
	// everything the bar at the top can hold: it stays clear of the camera's hole
	sim_ma = 400;
	P4.ext_antenna = true;
	R.state = RADIO_RX;
	run(300);
	const uint16_t *fb = sim_glass();
	bool clear = true;
	for (int y = 0; y < UI_STATUS && d_way == D_UP; y++)	// (sideways the hole isn't in it)
		for (int x = UI_HOLE_X0; x < UI_HOLE_X1; x++)
			clear &= fb[y * LCD_W + x] == fb[0];
	CHECK(clear);
	shot("97_phone_bar");
	sim_ma = -180;
	P4.ext_antenna = false;
	R.state = RADIO_IDLE;
	reach(2, -1);
	run(100);
	shot("98_phone_off");
	home();
	sim_c6 = false;
	press(7, T_PHONE);
	run(100);
	shot("99_phone_failed");
	sim_c6 = true;
	home();
}

static void test_sleep(void)
{
	home();
	ui_sleep_after(30);
	tap_at(270, 100);
	run(25500);
	CHECK(!ui_asleep());
	run(5000);
	CHECK(ui_asleep() && !sim_screen_on);
	int f = sim_frames;
	tap_at(270, 600);			// a pocket: nothing happens
	CHECK(ui_asleep() && sim_frames == f && ui_top() == &scr_home);
	sim_button = HW_BTN_PRESS;
	run(40);
	CHECK(!ui_asleep() && sim_screen_on);
	run(25000);			// the light has gone down: this touch only brings it back
	tap_at(80, 1000);
	CHECK(ui_top() == &scr_home && !ui_asleep());
	run(29000);
	CHECK(!ui_asleep());
	sim_button = HW_BTN_PRESS;
	run(40);
	CHECK(ui_asleep());
	sim_screen_dead = 3;			// one that doesn't come on is tried again: after 3 seconds, 6 more, 12 more
	sim_button = HW_BTN_PRESS;
	run(40);
	CHECK(!ui_asleep() && !sim_screen_on && sim_screen_dead == 2);
	run(3200);
	CHECK(!sim_screen_on && sim_screen_dead == 1);
	run(6200);
	CHECK(!ui_asleep() && !sim_screen_on && !sim_screen_dead);
	run(12200);
	CHECK(!ui_asleep() && sim_screen_on);
	ui_sleep_after(0);
	drag(4, D_H / 2, 300, D_H / 2 + 10, 160);	// from the edge: back. There is nowhere further back than Home
	CHECK(ui_top() == &scr_home);
	press(7, T_ABOUT);
	CHECK(ui_top() != &scr_home);
	drag(4, D_H / 2, 300, D_H / 2 + 10, 160);
	CHECK(ui_top() == &scr_home);
}

// ---- Held sideways ------------------------------------------------------------------------------------------------
// Each thing in the left half is whole at its foot, and what comes next is at the head of the right one
static int rows_seen;
static void whole_rows(const char *when)
{
	int id = 0, arg = 0, box[4], bx, by, bw, bh;
	ui_body(&bx, &by, &bw, &bh);
	for (int i = 0; i < ui_zones(i, &id, &arg, box); i++) {
		if (id >= 9000 || box[0] > bx + bw / 2 - 40)
			continue;
		rows_seen++;
		if (box[1] > by + 2 && box[3] < 70) {	// (over its head one can be cut: it has been moved up)
			printf("FAILED: %s: %d, %d is only %d high at the foot of the left half\n", when, id, arg, box[3]);
			bad++;
		}
	}
	checks++;
}

static void test_sideways(void)
{
	int x, y, x2, y2;
	const uint8_t turns = P4.turns;
	home();
	// it turns as the radio is turned, a moment after, and back again; lying flat it stays as it was
	sim_pitch = 0;
	sim_roll = 90;
	run(200);
	CHECK(d_way == D_UP);
	run(500);
	const int one = d_way;
	CHECK(one != D_UP && D_W == LCD_H && D_H == LCD_W);
	sim_roll = 0;
	run(2000);
	CHECK(d_way == one);
	sim_roll = -90;
	run(700);
	CHECK(d_way != D_UP && d_way != one);
	sim_roll = 0;
	sim_pitch = 60;
	run(700);
	CHECK(d_way == D_UP);
	// asleep it isn't felt; woken, it is drawn as it is held by then
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(ui_asleep());
	sim_pitch = 0;
	sim_roll = 90;
	run(3000);
	CHECK(d_way == D_UP && sim_motion_how != MOTION_WAY);
	sim_button = HW_BTN_PRESS;
	run(200);
	CHECK(!ui_asleep() && d_way == one);
	// it can be told to stay as it is
	P4.turns = TURNS_UP;
	run(100);
	CHECK(d_way == D_UP && sim_motion_how != MOTION_WAY);
	P4.turns = TURNS_SIDE;
	sim_roll = 0;
	sim_pitch = 60;
	run(700);
	CHECK(d_way == one);
	P4.turns = TURNS_HELD;
	run(700);
	CHECK(d_way == D_UP);
	// while a finger holds the key to talk it doesn't turn under it
	scr_voice_to("ZL2TDK-7");
	run(100);
	CHECK(ui_find(2, -1, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(300);
	sim_pitch = 0;
	sim_roll = 90;
	run(1500);
	CHECK(d_way == D_UP);
	finger(0, false, (float)x, (float)y, 0);
	run(200);
	CHECK(d_way == one);
	voice_cancel();
	run(100);
	home();
	// a page in two halves: at rest nothing is cut through, however far it was moved, by a finger in either half
	for (int page = 0; page < 3; page++) {
		page == 0 ? scr_settings_open() : page == 1 ? scr_radio_open() : scr_battery_open();
		run(100);
		whole_rows("as it opens");
		for (int i = 0; i < 9; i++) {
			const int half = i % 2 ? D_W * 3 / 4 : D_W * 2 / 5, by = 31 + i * 17;
			drag(half, 500, half, 500 - by, 400);
			run(1400);
			whole_rows("moved up");
		}
		const int end = ui_scrolled();
		CHECK(end > 0);
		drag(D_W / 2, 500, D_W / 2, 140, 200);
		run(1400);
		CHECK(ui_scrolled() >= end);
		for (int i = 0; i < 5; i++) {
			drag(D_W * 3 / 4, 200, D_W * 3 / 4, 260 + i * 11, 300);
			run(1400);
			whole_rows("moved down");
		}
		home();
	}
	CHECK(rows_seen > 60);
	// what is in the right half goes with the finger, at the start a little ahead of it, and never in a jump
	scr_settings_open();
	run(100);
	int was = -1, most = 0;
	for (int at = 0; ui_scroll_to(at); at++) {
		if (!ui_find(7, -1, &x, &y) || x < D_W / 2) {	// (the row of the map that is shown)
			was = -1;
			continue;
		}
		if (was >= 0 && was - y > most)
			most = was - y;
		CHECK(was < 0 || (y <= was && was - y <= 4));
		was = y;
	}
	CHECK(most > 0);
	ui_scroll_to(100000);
	CHECK(ui_find(11, -1, &x, &y) && x > D_W / 2 && y < D_H - 40);	// its last row is whole at its end
	home();
	// the compass is turned every way while it is set: its page isn't
	scr_compass_open();
	run(100);
	press(1, -1);
	run(100);
	sim_roll = 0;
	sim_pitch = 80;
	run(1500);
	CHECK(d_way == one);
	press(1, -1);
	run(700);
	CHECK(d_way == D_UP);
	// typed sideways: the same letters, and the figures beside them
	sim_pitch = 0;
	sim_roll = 90;
	run(700);
	scr_compose("ZL2TDK-7");
	run(100);
	type("A longer one, that goes on over 2 lines of 30/40 letters each");
	CHECK(ui_find_key('8', &x, &y) && ui_find_key('p', &x2, &y2) && x > x2);
	shot("g1_typing_sideways");
	type("\n");
	run(200);
	CHECK(!strcmp(msg_at(0)->text, "A longer one, that goes on over 2 lines of 30/40 letters each"));
	shot("g2_sent_sideways");
	home();
	sim_roll = 0;
	sim_pitch = 40;
	run(700);
	P4.turns = turns;
	run(100);
}

// ---- The camera ---------------------------------------------------------------------------------------------------
static void scene_rows(void *ctx, int y, int n, uint8_t *rgb)	// the camera's scene, at another size
{
	const jpg_enc_t *e = ctx;
	for (int j = 0; j < n; j++)
		for (int x = 0; x < e->w; x++)
			sim_scene(x * CAM_W / e->w, (y + j) * CAM_H / e->h, rgb + (size_t)(j * e->w + x) * 3);
}

// A photo comes from another station: taken there, by them. bytes: only so many of it are a photo
static void photo_from(const char *from, const char *name, double lat, double lon, int hour, uint32_t bytes)
{
	static uint8_t msg[COMP_FILE_MAX + 100];
	uint8_t mark[PIC_MARK_MAX], *jpg = NULL, *src;
	char me[TL_CALL_LEN];
	size_t n = 0;
	pic_info_t i = { .year = 2026, .mon = 12, .day = 20, .hour = (uint8_t)hour, .min = 12, .ahead = 780, .pos = true,
			 .lat = (int32_t)(lat * 1e7), .lon = (int32_t)(lon * 1e7), .alt = 1200 };
	snprintf(i.who, sizeof(i.who), "%s", from);
	jpg_enc_t e = { .w = 512, .h = 288, .quality = 56, .tight = true, .app1 = mark, .rows = scene_rows };
	e.app1_n = pic_mark(&i, true, NULL, 0, mark, sizeof(mark));
	e.ctx = &e;
	jpg_enc_t *self = &e;
	CHECK(jpg_encode_mem(*self, COMP_FILE_MAX, &jpg, &n));
	src = jpg;
	if (bytes && bytes < n)
		memset(src + bytes, 0x55, n - bytes);
	app_mycall(me);
	uint32_t h = inbox_file_begin(name, msg);
	memcpy(msg + h, src, n);
	inbox_file_end(msg, (uint32_t)n);
	aprs_on_deliver(from, me, TL_PT_FILE, msg, h + (uint32_t)n, TL_L_FSK38K, -90);
	free(jpg);
}

static void test_camera(void)
{
	photo_t p;
	home();
	CHECK(!sim_cam_on() && photo_count() == 0);
	press(7, T_PHOTOS);
	run(100);
	shot("c01_photos_none");
	sim_cam_waits = true;
	press(2, -1);			// Take one
	run(100);
	CHECK(sim_cam_on() && sim_cam_starts == 1);
	shot("c02_camera_starting");
	sim_buzzes = sim_beeps = 0;
	press(1, -1);			// too soon: it is taken as soon as the camera has started
	CHECK(photo_taken(NULL, NULL, 0) == SHOT_NONE && !strcmp(ui_toast_text(), "Once the camera has started") && !sim_buzzes);
	sim_cam_waits = false;
	run(3200);
	shot("c03_camera");
	CHECK(photo_taken(NULL, NULL, 0) == SHOT_SAVED && photo_count() == 1 && !sim_cam_held());
	CHECK(sim_buzzes == 1 && sim_buzz_ms == 60 && sim_beeps == (S.beep_msg ? 2 : 0));	// (a click and a short buzz: it is taken)
	CHECK(photo_get(0, &p) && p.ok && !p.id.came && p.i.pos && labs((long)(p.i.lat + 391990000)) < 2000 && p.i.turn == 0 &&
	      !strcmp(p.i.who, "ZL0TST-7") && p.i.year == 2026 && p.size > 20000);
	shot("c04_camera_taken");
	// the side button is the shutter here, for a radio that is turned away: as it goes down, and once however long it is held
	sim_buzzes = 0;
	sim_button_down = true;
	run(24);
	CHECK(sim_buzzes == 1 && sim_buzz_ms == 60);
	run(700);
	CHECK(photo_count() == 2);
	sim_button = HW_BTN_LONG;
	run(1500);
	CHECK(photo_count() == 2 && !ui_asleep() && sim_buzzes == 1);
	{	// the hand that presses it is on the glass as well: on the way back, and it slides in from the edge
		finger(0, true, 60, 90, 0);
		run(40);
		sim_button_down = true;
		run(40);
		sim_button = HW_BTN_PRESS;
		run(40);
		finger(0, false, 60, 90, 0);
		run(40);
		finger(0, true, 4, 700, 0);
		run(40);
		for (int k = 1; k < 9; k++) {
			finger(0, true, 4.0f + 30.0f * (float)k, 700, 0);
			run(24);
		}
		finger(0, false, 250, 700, 0);
		run(1300);
		CHECK(!strcmp(ui_top()->title, "Camera") && photo_count() == 3 && !ui_asleep());
		sim_button = HW_BTN_PRESS;	// two at once
		run(24);
		sim_button = HW_BTN_PRESS;
		run(3000);
		CHECK(photo_count() == 5);
		photo_t gone;
		for (int k = 0; k < 3; k++) {
			CHECK(photo_get(0, &gone));
			photo_delete(&gone.id);
			run(400);
		}
		CHECK(photo_count() == 2);
	}
	press(2, -1);			// the timer: 3 seconds
	press(1, -1);
	run(900);
	shot("c05_camera_timer");
	CHECK(photo_count() == 2);
	run(3500);
	CHECK(photo_count() == 3);
	press(1, -1);			// pressed again while it counts: never mind
	run(500);
	press(1, -1);
	run(4000);
	CHECK(photo_count() == 3);
	press(2, -1);
	press(2, -1);			// 10, and off
	// held on its side, the photo is still upright; without a fix it doesn't say where
	sim_roll = 0;
	sim_pitch = 0;
	sky.there = false;
	run(8000);
	sim_roll = 90;
	run(700);
	CHECK(d_way != D_UP);		// (and the page has turned with it)
	press(1, -1);
	run(1500);
	CHECK(photo_count() == 4 && photo_get(0, &p) && !p.i.pos && (p.i.turn == 1 || p.i.turn == 3));
	sim_roll = 0;
	sim_pitch = 40;
	run(700);
	CHECK(d_way == D_UP || P4.turns == TURNS_SIDE);
	shot("c06_camera_no_fix");
	fix(-39.1990, 175.5690, t_now(), 1385, 0);
	// it is on for this page only, while the screen is, and not for ever
	ui_sleep_after(30);
	run(31000);
	CHECK(!ui_asleep() && sim_cam_on());	// (it may have been turned away: the screen's own half a minute is too short for that)
	run(150500);
	CHECK(ui_asleep() && !sim_cam_on());
	sim_button = HW_BTN_PRESS;
	run(600);
	CHECK(!ui_asleep() && sim_cam_on());
	ui_sleep_after(0);
	run(181000);
	CHECK(!sim_cam_on());
	run(200);
	shot("c07_camera_resting");
	press(6, -1);
	run(800);
	CHECK(sim_cam_on());
	run(180500);			// it rests again, and the side button wakes it: the photo is taken once it has started
	CHECK(!sim_cam_on());
	sim_button = HW_BTN_PRESS;
	run(4500);
	CHECK(sim_cam_on() && photo_count() == 5);
	{
		CHECK(photo_get(0, &p));
		photo_delete(&p.id);
		run(400);
		CHECK(photo_count() == 4);
	}
	home();
	CHECK(!sim_cam_on());
	// one that isn't there
	sim_cam_there = false;
	press(7, T_CAM);
	run(1000);
	shot("c08_camera_failed");
	sim_beeps = 0;
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(photo_count() == 4 && sim_buzz_ms == 400 && (!S.beep_msg || (sim_beeps == 1 && sim_beep_hz == 420)));	// (a low note: none taken)
	sim_cam_there = true;
	press(6, -1);
	run(1200);
	CHECK(hw_cam_state(NULL, 0) == CAM_RUNNING);
	S.night = true;
	d_theme(true);
	run(3000);
	shot("c09_camera_night");
	S.night = false;
	d_theme(false);
	home();
}

static void test_photos(void)
{
	photo_t p;
	photo_id_t id;
	int x, y;
	photo_from("ZL2TDK-7", "ZL2TDK_20261220-091200.jpg", -39.1950, 175.5750, 9, 0);
	photo_from("ZL1DMR-7", "hut.jpg", -39.2030, 175.5520, 17, 0);
	photo_from("ZL2TDK-7", "broken.jpg", -39.2, 175.57, 18, 3000);
	run(100);
	home();
	shot("c10_banner_photo");
	photo_look();
	run(7000);			// (the banner over the bar's buttons goes)
	CHECK(photo_count() == 7);
	press(7, T_PHOTOS);
	run(300);
	shot("c11_photos");
	press(1, 0);
	run(300);
	shot("c12_photo");
	uint8_t was = photo_get(0, &p) ? p.i.turn : 9;
	press(UI_ACT0, -1);		// turned
	run(300);
	CHECK(photo_get(0, &p) && p.i.turn == ((was + 1) & 3));
	press(UI_ACT0, -1);
	run(100);
	press(UI_ACT0, -1);
	run(100);
	press(UI_ACT0, -1);
	run(300);
	CHECK(photo_get(0, &p) && p.i.turn == was);
	const int px = ui_wide() ? 300 : 270, py = ui_wide() ? 330 : 400;	// (on the picture)
	drag(px + 130, py, px - 150, py + 10, 160);	// the next one
	run(300);
	shot("c13_photo_next");
	tap(px, py);			// big
	run(300);
	shot("c14_photo_wide");
	CHECK(ui_top()->flags & SCR_FULL);
	drag_at(270, 800, 275, 400, 160);
	run(300);
	tap(px, py);
	CHECK(!(ui_top()->flags & SCR_FULL));
	home();
	press(7, T_PHOTOS);
	run(200);
	press(1, 6);			// the hut, from ZL1DMR-7, or the other one
	run(300);
	shot("c15_photo_came");
	press(3, -1);			// where it was taken
	run(500);
	shot("c16_map_photo");
	CHECK(ui_tab_now() == TAB_MAP && ui_find(12, -1, &x, &y));
	press(12, -1);			// open it from there
	run(200);
	press(4, -1);			// and go there
	navigate_poll(hw_ms());
	nav_view_t v;
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_POINT);
	navigate_stop();
	navigate_poll(hw_ms());
	// deleted
	home();
	press(7, T_PHOTOS);
	run(200);
	press(1, 0);
	run(100);
	int n = photo_count();
	press(UI_ACT1, -1);
	shot("c17_photo_delete");
	press(10004, -1);
	run(200);
	CHECK(photo_count() == n - 1);
	home();
	// in the messages it is the photo itself
	scr_thread_open("ZL2TDK-7");
	run(400);
	shot("c18_thread_photo");
	CHECK(ui_find(6, 0, &x, &y));
	press(6, 0);
	run(200);
	CHECK(ui_top() != &scr_home && ui_find(1, -1, &x, &y));
	home();
	(void)id;
}

static void test_send_photo(void)
{
	int x, y;
	home();
	S.radio_on = true;
	press(7, T_PHOTOS);
	run(200);
	press(1, 0);
	run(200);
	press(1, -1);			// Send
	run(600);
	shot("c20_send_who");
	press(4, -1);			// Choose who it is for
	shot("c21_send_choose");
	for (int i = 0; i < 12; i++)
		if (ui_find(10002, i, &x, &y))
			break;
	press(10002, 0);
	run(300);
	shot("c22_send");
	int before = msg_count();
	press(2, 2);			// Medium
	press(4, -1);
	run(400);
	shot("c23_sending");
	CHECK(msg_count() == before + 1 && companion_going());
	photo_id_t id;
	CHECK(photo_of_line(msg_at(0)->text, &id) && !(msg_at(0)->flags & MSG_IN) && msg_job(msg_at(0)));
	char to[TL_CALL_LEN];
	snprintf(to, sizeof(to), "%s", msg_at(0)->peer);
	int job = msg_job(msg_at(0));
	scr_thread_open(to);
	run(400);
	shot("c24_thread_sending");
	for (int h = 1; h < 1000 && companion_going(); h++)	// (which of the link's sends it is, only companion.c knows)
		aprs_on_status(h, TL_ST_DELIVERED, 100, 100, TL_L_FSK38K);
	run(700);
	CHECK(msg_at(0)->flags & MSG_ACKED && !msg_job(msg_at(0)) && job);
	shot("c25_thread_sent");
	// from a station's page: a photo taken for them goes to the Send page by itself
	home();
	scr_station_open(to);
	run(100);
	press(3, -1);
	shot("c26_photo_for");
	press(10002, 0);
	run(900);
	int had = photo_count();
	press(1, -1);
	run(1800);
	CHECK(photo_count() == had + 1);
	CHECK(ui_find(4, -1, &x, &y) && ui_find(2, 0, &x, &y));	// (the Send page)
	shot("c27_send_new");
	press(3, -1);			// without saying where
	run(500);
	press(3, -1);
	home();
	CHECK(!sim_cam_on());
}

static void test_sstv(void)
{
	home();
	companion_cancel(companion_going() ? msg_job(msg_at(0)) : 0);
	LINK.tx_what = TL_TX_NONE;
	for (int i = 0; i < 60 && companion_going(); i++) {
		sim_ms += 5000;
		aprs_poll();
		run(50);
	}
	press(7, T_PHOTOS);
	run(200);
	press(1, 1);
	run(200);
	press(2, -1);
	run(600);
	shot("c30_sstv");
	press(1, -1);
	shot("c31_sstv_modes");
	press(10002, 1);		// Scottie 1
	run(500);
	press(4, -1);
	run(200);
	CHECK(sim_tv_jobs == 1 && sim_tv_job.mode == SSTV_S1 && !strcmp(sim_tv_job.call, "ZL0TST-7") &&
	      sim_tv_job.dial_hz == 432220000u);
	shot("c32_sstv_waiting");
	R.tv = TV_SENDING;
	R.tv_line = 140;
	run(500);
	shot("c33_sstv_sending");
	press(5, -1);
	run(200);
	CHECK(R.tv == TV_STOPPED);
	R.tv = TV_SENT;
	run(2100);
	shot("c34_sstv_sent");
	R.tv = TV_NONE;
	home();
}

extern int battery_percent(int mv, int ma, int soc, int full);
static int percent(int times, int mv, int ma, int soc, int full)	// after the gauge has been asked that often
{
	int p = 0;
	while (times--)
		p = battery_percent(mv, ma, soc, full);
	return p;
}

static void test_battery(void)
{
	// how full it is. The gauge's own count is right for the battery it was set for: its figure, whatever the voltage does
	CHECK(percent(1, 3910, -200, 66, 1000) == 66 && percent(1, 3780, -200, 65, 1000) == 65 && percent(1, 4150, 500, 82, 1000) == 82);
	CHECK(percent(1, 3600, -700, 9, 1000) == 9 && percent(1, 4190, 20, 100, 1000) == 100);
	// the keyboard board's cell is in use now, nearly full, and the P4's own was nearly empty when it was put on
	CHECK(percent(1, 3690, -200, 18, 1000) == 18 && percent(60, 4100, -300, 17, 1000) > 90);
	CHECK(percent(60, 3800, -300, 0, 1000) > 45 && percent(60, 3800, -300, 0, 1000) < 65);
	// when the two come to the same it is counted again; and it doesn't go from one to the other and back at each load
	CHECK(percent(1, 3690, -200, 18, 1000) == 18 && percent(1, 3800, -300, 40, 1000) == 40 && percent(1, 3910, -300, 55, 1000) == 55);
	// a full one of its own put back after the keyboard's was run down: the gauge hasn't counted that one's charging
	CHECK(percent(1, 4160, -100, 30, 1000) < 65 && percent(60, 4160, -100, 30, 1000) > 90);
	CHECK(percent(1, 3750, -100, 38, 1000) == 38);
	// at the size it comes with it is the voltage, smoothed; and without an answer from it too
	CHECK(percent(60, 3850, 0, 5, 3000) == 60 && percent(1, 3700, -500, 5, 3000) > 50 && percent(60, 3850, 0, -1, 1000) == 60);
	srand(5);
	for (int i = 0; i < 20000; i++) {
		int p = battery_percent(rand() % 5000, rand() % 4000 - 2000, rand() % 120 - 5, rand() % 3 ? 1000 : rand() % 4000);
		if (p < 0 || p > 100) {
			CHECK(p >= 0 && p <= 100);
			break;
		}
	}
	home();
	run(60000);
	reach(7, T_BAT);
	run(60000);
	shot("d01_battery");
	drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("d02_battery_more");
	// low: the saver
	uint8_t bright = S.brightness;
	S.brightness = 12;
	hw_backlight(p4_backlight_level());
	CHECK(!saver_on() && sim_light == 12);
	sim_pct = 20;
	run(100);
	CHECK(saver_on() && sim_light == 8);
	shot("d03_battery_low");
	home();
	P4.sleep_s = 0;
	tap_at(270, 100);
	run(31000);
	CHECK(ui_asleep());		// even when it never sleeps else
	sim_pct = 23;
	run(100);
	CHECK(saver_on());
	sim_ma = 400;			// on the charger
	run(100);
	CHECK(!saver_on());
	sim_ma = -180;
	sim_pct = 67;
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(!ui_asleep() && sim_light == 12);
	P4.saver = SAVER_ALWAYS;
	run(100);
	CHECK(saver_on());
	P4.saver = SAVER_LOW;
	run(100);
	CHECK(!saver_on());
	// with the screen off the processor waits slowly, and the GPS rests, unless something needs it
	S.beacon_min = 0;
	W.every_min = 0;
	navigate_set_log(false);
	navigate_stop();
	navigate_poll(hw_ms());
	sim_button = HW_BTN_PRESS;
	run(5000);
	CHECK(ui_asleep() && sim_slow && !sim_gps_rests);
	run(8000);
	CHECK(sim_gps_rests && sim_motion_how == MOTION_OFF);
	S.beacon_min = 10;
	run(1500);
	CHECK(!sim_gps_rests);
	S.radio_on = false;		// (nothing to send it with)
	run(8000);
	CHECK(sim_gps_rests);
	S.radio_on = true;
	run(1500);
	CHECK(!sim_gps_rests);
	S.beacon_min = 0;
	run(1500);
	CHECK(sim_gps_rests);
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(!sim_gps_rests && !sim_slow);
	// a track is being recorded: only while the radio lies still, until it is moved, with a look now and then
	navigate_set_log(true);
	fix(-39.1990, 175.5690, t_now(), 1385, 0);
	sim_button = HW_BTN_PRESS;
	run(60000);
	CHECK(ui_asleep() && !sim_gps_rests && sim_motion_how == MOTION_FEEL);
	run(260000);
	CHECK(sim_gps_rests);
	sim_pitch += 9;			// picked up
	run(1500);
	CHECK(!sim_gps_rests);
	run(290000);
	CHECK(!sim_gps_rests);
	run(20000);
	CHECK(sim_gps_rests && !G.fix);
	nav_view_t v;
	CHECK(!here(&v));		// where it was then isn't where it is
	sky.there = false;
	run(602000);			// a look: the sky isn't seen, so a minute and a half
	CHECK(!sim_gps_rests);
	run(60000);
	CHECK(!sim_gps_rests);
	run(40000);
	CHECK(sim_gps_rests);
	run(602000);
	CHECK(!sim_gps_rests);
	sky.there = true;		// it is where it was
	run(4000);
	CHECK(sim_gps_rests);
	run(590000);
	CHECK(sim_gps_rests);
	sky.lat = -39.1980;		// it isn't: on a boat
	run(20000);
	CHECK(!sim_gps_rests);
	run(60000);
	CHECK(!sim_gps_rests);
	P4.gps_stays = 1;
	run(400000);
	CHECK(!sim_gps_rests && sim_motion_how == MOTION_OFF);
	P4.gps_stays = 0;
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(!ui_asleep());
	// Bluetooth is let go of a minute after the Kestrel was turned off, and started again when it is wanted
	int stops = sim_bt_stops, starts;
	kestrel_set_on(true);
	run(70000);
	CHECK(sim_bt_stops == stops);
	kestrel_set_on(false);
	run(50000);
	CHECK(sim_bt_stops == stops);
	run(15000);
	CHECK(sim_bt_stops == stops + 1);
	run(70000);
	CHECK(sim_bt_stops == stops + 1);
	starts = sim_bt_starts;
	kestrel_set_on(true);
	CHECK(sim_bt_starts == starts + 1);
	kestrel_set_on(false);
	// one of the ways to save has failed
	home();
	sim_save_bad[SAVE_SCREEN] = true;
	reach(7, T_BAT);
	run(200);
	shot("d04_battery_failed");
	reach(5, SAVE_SCREEN);
	shot("d05_battery_again");
	press(10004, -1);
	CHECK(!sim_save_bad[SAVE_SCREEN]);
	// what the settings were before there were these is kept
	p4_cfg_t keep = P4, old = P4;
	old.version = 1;
	old.sleep_s = 300;
	old.tone_hz = 777;
	hw_kv_set("p4", &old, offsetof(p4_cfg_t, saver));
	p4_load();
	CHECK(P4.sleep_s == 300 && P4.tone_hz == 777 && P4.saver == SAVER_LOW && P4.bat_mah == 0 && P4.turns == TURNS_HELD && P4.tablet == TABLET_NONE && P4.version == 4);
	P4 = keep;
	p4_save();
	S.brightness = bright;
	home();
}

static void coast(int which)		// a card with these packs on it, and no others
{
	if (system("rm -rf /tmp/p4-coast"))
		printf("couldn't clear /tmp/p4-coast\n");
	pack_coast("/tmp/p4-coast", -39.2, 175.57, -38.85, 175.9, which);
	tc_open("/tmp/p4-coast");
}

// ---- The world under the map (maps/world on the card) -----------------------------------------------------------------
int map_middle(int32_t *lat, int32_t *lon);	// (map.c: where the middle of it is, and how close it is in hundredths of a zoom)
bool map_smooth(void);		// (... and whether it is drawn as it is at rest)
static void world_block(const char *dir, int z, int x0, int y0, int x1, int y1)	// those of a zoom, all the same picture: sea to the left, land to the right
{
	char p[200];
	snprintf(p, sizeof(p), "mkdir -p /tmp/p4-world/maps/%s/%d", dir, z);
	CHECK(system(p) == 0);
	static uint8_t head[32 + 4096 * 8];
	memset(head, 0, sizeof(head));
	memcpy(head, "TDPK\1\0", 6);
	head[6] = (uint8_t)z;
	head[7] = 1;
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) {
			const uint32_t v[2] = { sizeof(head), sizeof(world_jpeg) };
			memcpy(head + 32 + ((y & 63) * 64 + (x & 63)) * 8, v, 8);
		}
	snprintf(p, sizeof(p), "/tmp/p4-world/maps/%s/%d/%d_%d.tdp", dir, z, x0 / 64, y0 / 64);
	FILE *f = fopen(p, "wb");
	fwrite(head, 1, sizeof(head), f);
	fwrite(world_jpeg, 1, sizeof(world_jpeg), f);
	fclose(f);
}
static void world_at_(double lat, double lon, int zoom100)
{
	scr_map_spot((int32_t)(lat * 1e7), (int32_t)(lon * 1e7), "There");
	run(200);
	int32_t a, o;
	for (int i = 0; i < 40 && map_middle(&a, &o) > zoom100 + 20; i++) {
		press(3, -1);
		run(300);
	}
	for (int i = 0; i < 40 && map_middle(&a, &o) < zoom100 - 20; i++) {
		press(2, -1);
		run(300);
	}
	run(900);
	whole();
}
static uint16_t world_dot(int dx, int dy)	// so far from the middle of the map, as it is held
{
	const int mid = (UI_STATUS + LCD_H - UI_TABS) / 2;
	return sim_glass()[(mid + dy) * LCD_W + LCD_W / 2 + dx];
}
static bool world_land(uint16_t c) { return abs((c >> 11 << 3) - 70) < 24 && abs((c >> 5 & 63) * 4 - 100) < 24 && abs((c & 31) * 8 - 50) < 28; }
static void test_world(void)
{
	int32_t a, o;
	home();
	press(10001, TAB_MAP);
	if (getenv("WORLD_CARD")) {		// a real one, to be looked at
		static const struct { const char *name; double lat, lon; int z; } at[] = { { "w1", 0, 160, 100 }, { "w3", -25, 150, 300 }, { "w5", 47, 8, 500 }, { "w6", -41, 174, 600 },
			{ "w8", -43.5, 171, 800 }, { "w10", -41.2, 174, 1000 }, { "w12", -45.5, 167.5, 1200 }, { "wfiji", -17, 179.9, 600 } };
		tc_open(getenv("WORLD_CARD"));
		CHECK(tiles_has(TILES_WORLD));
		for (size_t i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
			world_at_(at[i].lat, at[i].lon, at[i].z);
			shot(at[i].name);
		}
		th_night = true;
		world_at_(-41, 174, 600);
		shot("w6_night");
		th_night = false;
	}
	if (system("rm -rf /tmp/p4-world && mkdir -p /tmp/p4-world/maps"))
		printf("couldn't clear /tmp/p4-world\n");
	// Without it the map goes out to where a card could have some, and no further; with it until the world is as wide as the map
	tc_open("/tmp/p4-world");
	CHECK(!map_ready() && !tiles_has(TILES_WORLD));
	world_at_(-39, 175, 100);
	CHECK(map_middle(&a, &o) == 500);
	for (int z = 0; z <= 7; z++)
		world_block("world", z, 0, z == 7 ? 64 : 0, z < 6 ? (1 << z) - 1 : 63, z < 6 ? (1 << z) - 1 : z == 7 ? 90 : 63);
	world_block("world", 7, 64, 64, 127, 90);
	world_block("world", 8, 245, 153, 255, 166);
	tc_open("/tmp/p4-world");
	CHECK(map_ready() && !tiles_any() && tiles_has(TILES_WORLD) && tiles_has(TILES_WORLD_DEEP) && !tiles_has(TILES_WORLD_DEEP + 1));
	if (!getenv("SIDE")) {
		world_at_(0, 0, 90);
		CHECK(abs(map_middle(&a, &o) - (int)(100 * log2(540 / 256.0))) <= 1);
		// either side of Greenwich: land, and sea
		CHECK(world_land(world_dot(-60, 100)) && world_dot(60, 100) == TILES_PALE_SEA);
		world_at_(0, 179.9, 300);		// and on past 180 degrees
		CHECK(world_land(world_dot(-60, 100)) && world_dot(60, 100) == TILES_PALE_SEA);
		drag_at(400, 700, 100, 700, 300);
		run(1500);
		map_middle(&a, &o);
		CHECK(o < 0);				// (round the other side)
		// New Zealand has a zoom more here; elsewhere the last one is magnified, three times over and no more
		world_at_(-10, 2.2, 1000);
		CHECK(world_land(world_dot(0, 100)));
		world_at_(-10, 2.2, 1100);
		CHECK(world_dot(0, 100) == TILES_PALE_SEA);
		world_at_(-10, 0.5, 900);
		CHECK(world_dot(0, 100) == TILES_PALE_SEA);
		world_at_(-70, 20, 700);		// (the ice is there to zoom 6)
		const double w = (20 + 180) / 360.0 * 64;
		CHECK(w - floor(w) < 0.47 ? world_dot(0, 100) == TILES_PALE_SEA : w - floor(w) < 0.53 || world_land(world_dot(0, 100)));
		// Round the photos it has their sea
		world_block("aerial", 8, 252, 156, 252, 156);
		tc_open("/tmp/p4-world");
		CHECK(tiles_any() && !strcmp(map_layer_name(), "Aerial photos"));
		world_at_(0, 0, 300);
		CHECK(world_land(world_dot(-60, 100)) && world_dot(60, 100) == TILES_AERIAL_SEA);
	}
	shot("25_map_world");
	tc_open(hw_sd_root());
	press(4, -1);
	home();
}

// ---- Shaken -------------------------------------------------------------------------------------------------------
// Fingers anywhere doing anything, for as long as asked, while messages, positions, weather, memos, the GPS and the
// Kestrel come and go and the clock jumps. Nothing is looked for but a crash, a hang, a mistake with memory (make san)
// or more screens over each other than there are
// GPS status: from the Navigate tab, and from the home of the app that is for where you are. With a fix, with too few satellites for one, with
// none at all, and as it is told to a tablet
static void stands(sky_t *k, gps_words_t *w)
{
	gps_sky(k);
	gps_words(k, w);
}
static void test_gps_page(void)
{
	sky_t k;
	gps_words_t w;
	char b[60];
	const bool was = sky.there;
	home();
	sky.there = true;
	run(4000);
	press(10001, TAB_NAV);
	shot("GPS_navigate");
	reach(17, -1);
	CHECK(!strcmp(ui_top()->title, "GPS status"));
	run(2000);
	stands(&k, &w);
	CHECK(G.fix && k.n > 15 && w.used > 5 && w.heard >= w.used && !strcmp(w.word, "3D fix") && !w.why[0] && w.off_dm);
	CHECK(inked(RGB(37, 125, 224)) > 800 && inked(RGB(204, 138, 0)) > 400);
	shot("GPS_status");
	gps_line(b, sizeof(b));
	CHECK(strstr(b, "3D fix, ") && strstr(b, " satellites"));
	for (int i = 0; i < 3; i++)
		drag_at(270, 900, 270, 300, 200);
	run(900);
	shot("GPS_status_lines");
	char *j = gps_json();
	CHECK(j && strstr(j, "{\"has\":true,\"fix\":true,\"word\":\"3D fix\"") && strstr(j, "\"name\":\"L76K\"") && strstr(j, "\"first_s\":") && strstr(j, "\"sky\":[[\"G\","));
	free(j);
	ui_scroll_to(0);
	// the fix gone, and only the strongest heard; then none, and it says what each of them wants
	sky.there = false;
	sky_least = 45;
	run(9000);
	stands(&k, &w);
	CHECK(!G.fix && !strcmp(w.word, "Looking") && w.heard > 0 && w.heard < 4 && strstr(w.why, "takes 4 satellites"));
	shot("GPS_status_few");
	gps_line(b, sizeof(b));
	CHECK(strstr(b, "Looking, hears "));
	sky_least = 99;
	run(9000);
	stands(&k, &w);
	CHECK(!w.heard && strstr(w.why, "hears no satellites"));
	shot("GPS_status_none");
	// it has slept: what it says begins anew, and isn't that it can't be heard
	sim_gps_rests = true;		// (battery.c has it awake again at its next look: the screen is on)
	gps_poll();
	stands(&k, &w);
	CHECK(!strcmp(w.word, "Resting") && strstr(w.why, "sleeps"));
	sim_ms += 60000;
	sim_gps_rests = false;
	gps_poll();
	stands(&k, &w);
	CHECK(!strcmp(w.word, "Looking") && strstr(w.why, "only just"));
	sky_least = 0;
	sky.there = true;
	run(4000);
	stands(&k, &w);
	CHECK(G.fix && G.first_ms && G.first_ms < 6000 && !strcmp(w.word, "3D fix"));
	ui_pop();
	CHECK(ui_top() == &scr_nav);
	// ... and the other way to it
	ui_app(&app_maps);
	run(300);
	reach(13, 4);			// (home.c: H_ROW, G_GPS)
	CHECK(!strcmp(ui_top()->title, "GPS status"));
	run(1200);
	shot("GPS_status_maps");
	ui_app(ui_app_complete());
	run(300);
	sky.there = was;
	run(2000);
	home();
}

static unsigned rnd(unsigned n) { return n ? (unsigned)rand() % n : 0; }
static int shaken;
static void stuck(int sig)
{
	(void)sig;
	printf("FAILED: stuck at step %d\n", shaken);
	fflush(stdout);
	abort();
}

static void any_finger(void)
{
	int x = (int)rnd((unsigned)D_W), y = (int)rnd((unsigned)D_H);
	switch (rnd(14)) {
	default: tap(x, y); break;
	case 6: hold(x, y, 300 + (int)rnd(1500)); break;
	case 7: tap(x, y); tap(x, y); break;
	case 8: case 9: drag(x, y, (int)rnd((unsigned)D_W), (int)rnd((unsigned)D_H), 24 + (int)rnd(500)); break;
	case 10: drag((int)rnd(12), y, (int)rnd((unsigned)D_W), y, 60 + (int)rnd(200)); break;
	case 11: pinch(x, y, (float)rnd(500), (float)rnd(500), 24 + (int)rnd(400)); break;
	case 12:			// fingers that come and go in any order
		for (int i = 0, n = (int)rnd(12); i < n; i++) {
			finger((int)rnd(HW_FINGERS), rnd(2), (float)rnd((unsigned)D_W), (float)rnd((unsigned)D_H), (int)rnd(40));
			run((int)rnd(120));
		}
		for (int f = 0; f < HW_FINGERS; f++)
			finger(f, false, 0, 0, 0);
		run(20);
		break;
	case 13:			// two at once, and a third thing on the way
		finger(0, true, (float)x, (float)y, 0);
		finger(1, true, (float)rnd((unsigned)D_W), (float)rnd((unsigned)D_H), (int)rnd(30));
		run((int)rnd(700));
		sim_button = (int)rnd(3);
		run((int)rnd(100));
		finger((int)rnd(2), false, (float)x, (float)y, 0);
		run((int)rnd(100));
		finger(0, false, (float)x, (float)y, 0);
		finger(1, false, (float)x, (float)y, 0);
		run(20);
		break;
	}
}

static void any_text(char *b, int max)
{
	int n = (int)rnd((unsigned)max);
	for (int i = 0; i < n; i++)
		b[i] = (char)(rnd(9) ? 32 + rnd(95) : rnd(256));
	b[n] = 0;
}

static void any_news(void)
{
	static const char *const who[] = { "ZL1AAA-1", "ZL2BBB", "ZL3CCC-15", "ZL4ZZZ-9", "ZL8WWW-7", "ZL9XYZ-3" };
	const char *from = who[rnd(6)];
	char t[160], b[200], me[TL_CALL_LEN];
	app_mycall(me);
	switch (rnd(17)) {
	case 0: case 1:
		any_text(t, 68);
		snprintf(b, sizeof(b), ":%-9s:%s{%u", me, t, rnd(1000));
		heard(from, b, -(int)rnd(140), (uint8_t)rnd(TL_L_COUNT));
		break;
	case 2: {
		any_text(t, 40);
		snprintf(b, sizeof(b), "!%02u%02u.%02uS/1%02u%02u.%02uE>%s", 34 + rnd(13), rnd(60), rnd(100), 66 + rnd(14),
			 rnd(60), rnd(100), t);
		heard(from, b, -(int)rnd(140), (uint8_t)rnd(TL_L_COUNT));
		break;
	}
	case 3:
		snprintf(b, sizeof(b), "!3911.%02uS/17534.%02uE_%03u/%03ug%03ut%03uh%02ub%05u", rnd(100), rnd(100), rnd(361),
			 rnd(200), rnd(200), rnd(999), rnd(100), rnd(99999));
		heard(from, b, -(int)rnd(140), 0);
		break;
	case 4:
		any_text(t, 150);
		heard(from, t, 0, (uint8_t)rnd(256));
		break;
	case 5: aprs_on_status((int)rnd(40), (int)rnd(6), rnd(5000), rnd(5000), (uint8_t)rnd(TL_L_COUNT)); break;
	case 6: {
		static const double at[][2] = { { -39.2, 175.57 }, { -43.95, -176.55 }, { -47.29, 167.5 }, { -34.4, 172.7 },
						{ 0, 0 }, { -79.9, 179.999 },
						{ -39.2001, 175.5701 }, { -39.21, 175.56 } };
		int k = (int)rnd(8);
		if (at[k][1] >= 0)
			fix(at[k][0], at[k][1], (int)rnd(7000), rnd(3000), rnd(60));
		else
			nmea("GNRMC,220000.00,A,4357.0000,S,17633.0000,W,3.0,62.0,201226,,,A"), gps_poll(), navigate_poll(hw_ms());
		break;
	}
	case 7: nmea("GNRMC,220001.00,V,,,,,,,201226,,,N"); gps_poll(); navigate_poll(hw_ms()); break;
	case 8: {
		bl_kestrel_t k;
		for (int i = 0; i < KD_N; i++) {
			k.have[i] = rnd(4);
			k.v[i] = (int32_t)rnd(20000) - 4000;
		}
		kesc_state((uint8_t)rnd(6), rnd(2) ? "" : "Something about it");
		kesc_reading(&k);
		bl_adv_t a = { 0 };
		snprintf(a.name, sizeof(a.name), rnd(2) ? "D3 - 12345%u" : "", rnd(10));
		uint8_t ad[6] = { (uint8_t)rnd(20), 1, 2, 3, 4, 5 };
		kesc_heard(ad, 0, -(int8_t)rnd(100), &a);
		break;
	}
	case 9:
		sim_web_clients = (int)rnd(3);
		sim_ma = (int)rnd(900) - 400;
		sim_c6 = rnd(4);
		sim_heading = (float)rnd(360);
		sim_pitch = (float)rnd(180) - 90;
		R.state = (int)rnd(4);
		R.noise = (int16_t)-(int)rnd(130);
		snprintf(R.err, sizeof(R.err), "%s", rnd(3) ? "" : "TX timeout");
		break;
	case 10: {
		static uint8_t f[4000];
		int m = rnd(2) ? 0 : 4, n = 7 + (int)rnd(3000);
		uint8_t head[7] = { 0xC0, 0xDE, 0xC2, 1, 0, (uint8_t)m, 0 };
		for (int i = 0; i < n; i++)
			f[i] = i < 7 ? head[i] : (uint8_t)rnd(256);
		aprs_on_deliver(from, me, TL_PT_FILE, f, (uint32_t)n, 5, -90);
		break;
	}
	case 11:
		run(rnd(5) ? (int)rnd(3000) : (int)rnd(200000));
		break;
	case 12: {			// a photo, whole or not, from somewhere; and files that only call themselves one
		snprintf(b, sizeof(b), "%s%u.jpg", rnd(2) ? "20261224-1200" : "a", 10 + rnd(50));
		photo_from(from, b, -39.2 + rnd(100) * 1e-4, 175.57 - rnd(100) * 1e-4, (int)rnd(24), rnd(3) ? 0 : 1 + rnd(4000));
		break;
	}
	case 13: {			// (and the card: in, out, one that can't be read, one that fails, one worn out)
		extern int sim_sd_state, sim_sd_seen, sim_sd_wrong;
		extern bool sim_sd_found, sim_sd_counted, sim_sd_ro;
		sim_cam_there = rnd(5);
		sim_cam_room = rnd(4);
		sim_sd_in = rnd(6);
		sim_sd_state = (int)rnd(4) == SD_OK ? SD_NONE : (int)rnd(4);
		if (sim_sd_state == SD_OK)
			sim_sd_state = SD_FAULT;
		sim_sd_seen = (int)rnd(7);
		sim_sd_found = rnd(2);
		sim_sd_counted = rnd(4);
		sim_sd_ro = rnd(8) == 0;
		sim_sd_wrong = rnd(3) ? 0 : (int)rnd(500);
		sim_roll = (float)rnd(360);
		photo_look();
		break;
	}
	case 14:
		sim_pct = (int)rnd(103) - 1;
		P4.saver = (uint8_t)rnd(SAVER_N);
		P4.gps_stays = (uint8_t)rnd(2);
		P4.sleep_s = (uint16_t)(rnd(3) * 30);
		ui_sleep_after(p4_sleep_s());
		sim_save_bad[rnd(SAVE_N)] = rnd(2);
		sky.there = rnd(3);
		break;
	case 15:
		if (R.tv == TV_WAITING || R.tv == TV_SENDING)
			R.tv = (uint8_t)(rnd(3) ? TV_SENDING : rnd(2) ? TV_SENT : TV_TAKEN);
		R.tv_line = (uint16_t)rnd(257);
		sim_button = (int)rnd(3);
		break;
	case 16: {			// another card, with other maps on it or none
		static int which;
		if (rnd(4) == 0 || !which)
			coast(which = 1 + (int)rnd(15));
		tc_open(rnd(3) ? "/tmp/p4-coast" : rnd(2) ? hw_sd_root() : "/nowhere");
		S.night = rnd(2);
		d_theme(S.night);
		break;
	}
	}
}

static int32_t la7(double v) { return (int32_t)lround(v * 1e7); }
static void deep_heard(const char *call, float x, float y)	// a station that a DM-32UV on the cable hears by packet is there
{
	double la, lo;
	char info[80];
	sea3d_from(x, y, &la, &lo);
	snprintf(info, sizeof(info), "!%02d%05.2fS/%03d%05.2fEs045/006Fishing", (int)-la, (-la - (int)-la) * 60, (int)lo, (lo - (int)lo) * 60);
	pk_frame_t f = { .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = (const uint8_t *)info, .len = (uint16_t)strlen(info) };
	ax25_addr_parse(call, strlen(call), &f.src);
	ax25_addr_parse("APZTDK", 6, &f.dst);
	app_lock();
	dm_heard_aprs(&f);
	app_unlock();
	run(100);
}

// With --shake-apps the apps are in it: the start screen, each app's tabs, and the DM-32UV's cable doing what cables do
static bool apps_mode;
// The DM-32UV hears a picture from now on
static void on_air(int mode, const uint8_t *rgb, int lines)	// what the radio hears from now on
{
	restart();
	quiet(400, false);
	picture(mode, rgb, lines);
	quiet(700, false);
	FK.tv_air = track;
	FK.tv_air_n = ntrack;
	FK.tv_air_ms = FK.ms;
}

// Somebody at the other end of the DM-32UV's data, in the random runs: they answer most of the time, with something
static size_t a_picture(uint8_t *out, size_t max, int w, int h, int quality);
static void wild_dg(uint32_t dst, const uint8_t *b, int n, bool confirmed)
{
	char line[80] = "", call[12], kind[4] = "", t[60];
	unsigned num = 0, i = 0, all = 0;
	(void)confirmed;
	memcpy(line, b, (size_t)(n < 79 ? n : 79));
	if (sscanf(line, "%11s TP1 %3s %u %u %u", call, kind, &num, &i, &all) < 3 || rnd(4) == 0)
		return;
	if (kind[0] == 'M')
		snprintf(t, sizeof(t), "%s TP1 R %u M", rnd(8) ? "ZL1TST" : "ZL9XYZ", num);
	else if (kind[0] == 'F' && i + 1 == all)
		snprintf(t, sizeof(t), rnd(3) ? "ZL1TST TP1 R %u F ok" : rnd(2) ? "ZL1TST TP1 R %u F bad" : "ZL1TST TP1 R %u F miss 2", num);
	else if (kind[0] == 'T' && i + 1 == all)
		snprintf(t, sizeof(t), "ZL1TST TP1 R %u T %u", num, 1 + rnd(all));
	else
		return;
	fake_dg_hear(dst, (const uint8_t *)t, (int)strlen(t));
}
static void wild_lk(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage)
{
	(void)flags;
	(void)blen;
	(void)stage;
	if (kind == 1 && rnd(5))
		fake_lk_header(3, (int)rnd(7), 0, 0, no, 0, rnd(4) ? (1 << nblk) - 1 : (int)rnd(16), dst, FK.call);
}
static void wild_data(int what)
{
	static const char *const call[] = { "ZL1TST", "ZL1TST-7", "ZL2TDK-7", "ZL9XYZ" };
	static uint8_t file[9000], msg[9200];
	static unsigned num = 1;
	const char *who = call[rnd(4)];
	size_t n = rnd(3) ? a_picture(file, sizeof(file), 160 + (int)rnd(200), 90 + (int)rnd(200), 30) : 1 + rnd(3000);
	const bool pic = file[0] == 'R' && n > 1000;
	FD.dg_air = wild_dg;
	FD.lk_air = wild_lk;
	switch (what) {
	case 0: {				// a text, or a file in its pieces, some of them lost
		char line[700];
		num = num % 60000 + 1;
		if (rnd(2)) {
			const int k = snprintf(line, sizeof(line), "%s TP1 M %u\n%.*s", who, num, (int)rnd(90), "Some of what is to be said, w\xC4\x81hine m\xC4\x81, as far as it goes before it is cut short");
			fake_dg_hear(5300102 + rnd(3), (const uint8_t *)line, k);
			break;
		}
		const int all = (int)(n + 479) / 480;
		for (int i = 0; i < all; i++) {
			int k = snprintf(line, sizeof(line), i ? "%s TP1 F %u %d %d %zu %08x" : "%s TP1 F %u %d %d %zu %08x %c %s", who, num, i, all, n, (unsigned)inbox_crc32(file, (uint32_t)n),
					 pic && rnd(5) ? 'P' : rnd(2) ? 'B' : 'Z', rnd(2) ? "one of these.webp" : "\xC4\x81 thing/with\\anything in it.gpx");
			line[k++] = '\n';
			const int m = i < all - 1 ? 480 : (int)n - i * 480;
			memcpy(line + k, file + i * 480, (size_t)m);
			if (rnd(30))
				fake_dg_hear(5300102, (const uint8_t *)line, k + m);
			run(600);
		}
		break;
	}
	case 1: {				// the same on the link
		const char *const dst = rnd(4) ? FK.call : "QST";
		int all, type = LKP_TEXT;
		if (rnd(2)) {
			all = snprintf((char *)msg, sizeof(msg), "%.*s", 1 + (int)rnd(300), "A longer one than a block has room for, so that it comes in two or three of them, or in one when it is cut short: "
				       "it says nothing in particular, and says it at some length, with an \xC4\x81 in it, and a line\nor two that end where they like, until there is no more of it to be said.");
		} else {
			type = rnd(6) ? LKP_FILE : 1 + (int)rnd(5);
			all = (int)inbox_file_begin(rnd(2) ? "hill.webp" : "notes.txt", msg);
			memcpy(msg + all, file, n);
			inbox_file_end(msg, (uint32_t)n);
			all += (int)n;
			if (rnd(6) == 0)
				msg[all / 2] ^= 4;
		}
		num++;
		for (int at = 0; at < all; at += 400) {
			const int k = (all - at + 99) / 100;
			(void)fake_lk_burst(who, dst, (int)num + at / 400, (int)num & 255, type, msg, all, at, k < 4 ? k : 4, rnd(20) ? 0 : (int)rnd(16));
			run(400);
		}
		break;
	}
	case 2: FD.dg_deny = (uint8_t)(rnd(2) ? 0 : rnd(6)); FD.dg_away = rnd(3) ? 0 : (int)rnd(12) - 1; FD.dg_full = (int)rnd(3); FD.dg_silent = rnd(6) == 0;
		FD.dg_budget = rnd(4) ? 150000 : (int32_t)rnd(20000) - 9000; FD.own_id = rnd(6) ? 5300101 : 0; break;
	case 3: FD.lk_on_channel = rnd(4) != 0; FD.lk_busy = (int)rnd(4); FD.has_dg = rnd(6) != 0; FD.has_lk = rnd(6) != 0; break;
	default:				// onto their pages, with the radio there
		ui_app(&app_dm32);
		FK.on = FK.tropo = FD.has_dg = FD.has_lk = true;
		sim_usb = USB_SERIAL;
		run(3000);
		if (what == 4)
			dm_data_open((int)rnd(2));
		else if (rnd(2))
			dm_data_dmr();
		else
			dm_data_link();
		break;
	}
}

static void wild_mail(int what);
static void wild_cps(void);
static void wild_fw(void);
static void wild_topo(void);
static void wild_chat(void);

static void any_app(void)
{
	static const char *const who[] = { "ZL1AAA-1", "ZL2BBB", "ZL3CCC-15", "ZL4ZZZ-9" };
	switch (rnd(122)) {
	case 0: case 1: apps_open(); break;
	case 2: ui_app(&app_radio); break;
	case 3: ui_app(&app_maps); break;
	case 4: case 5: case 6: ui_app(&app_dm32); break;
	case 7: ui_app(ui_app_complete()); break;
	case 8: sim_usb = (int)rnd(3); break;
	case 9: case 10: sim_usb = USB_SERIAL; FK.on = FK.tropo = true; break;
	case 11: FK.on = rnd(3) != 0; break;
	case 12: FK.tropo = rnd(4) != 0; break;
	case 13: case 14: {
		char t[80];
		any_text(t, 68);
		for (char *p = t; *p; p++)
			if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7E)
				*p = '?';
		fake_msg_in(who[rnd(4)], t[0] ? t : "x");
		break;
	}
	case 15: fake_msg_end(2 + (int)rnd(4)); break;
	case 16: fake_wpts((int)rnd(3) ? (int)rnd(40) : (int)rnd(501)); fake_courses((int)rnd(41)); break;
	case 17: FK.has_nav = rnd(4) != 0; FK.has_pkt = rnd(4) != 0; FK.has_aprs = rnd(4) != 0; FK.nav_area = rnd(4) != 0; break;
	case 18: FK.fix = FK.had_fix = rnd(3) != 0; FK.lat = (int32_t)rnd(1800000000) - 900000000; FK.lon = (int32_t)rnd(3600000000u)
		 - 1800000000; FK.alt = rnd(4) ? (int16_t)((int)rnd(4000) - 300) : INT16_MIN; break;
	case 19: FK.drop = (int)rnd(3); FK.garble = (int)rnd(2); FK.noise = (int)rnd(3); FK.stale = (int)rnd(2); break;
	case 20: FK.busy = (int)rnd(4); FK.corrupt_request = (int)rnd(2); break;
	case 21: FK.rf_sent += rnd(2); FK.rf_failed += rnd(2); FK.rf_busy += rnd(2); break;
	case 22: FK.aprs_hz = rnd(2) ? 144575000u : 144390000u; FK.refuse_msg = rnd(4) == 0; FK.refuse_beacon = rnd(4) == 0; break;
	case 23: snprintf(FK.state, sizeof(FK.state), "%s", rnd(2) ? "tx" : rnd(2) ? "rx" : "idle"); FK.battery = rnd(4) != 0;
		 FK.bat_pct = (int)rnd(101); break;
	case 24: snprintf(FK.channel, sizeof(FK.channel), "%s", rnd(2) ? "A long channel name" : ""); FK.tx_hz = rnd(2) ? FK.rx_hz :
		 0; break;
	case 25: case 26: FK.tv_open = rnd(5) != 0; break;
	case 27: case 28: {			// a picture on the air, all of it or its beginning, tuned right or not
		static uint8_t rgb[640 * 496 * 3];
		const int m = rnd(4) ? (int)rnd(TV_MODES) : TV_R36, w = tv_modes[m].w, h = tv_modes[m].h;
		source((int)rnd(2), w, h, rgb);
		FK.tv_open = true;
		on_air(m, rgb, rnd(3) ? h : (int)rnd((unsigned)h));
		FK.tv_air_sent = rnd(4) == 0;
		break;
	}
	case 29: FK.tv_air = NULL; FK.tv_busy = (int)rnd(4); FK.tv_refuse = rnd(4) == 0; FK.tv_wait = rnd(4) == 0; break;
	case 30: fake_tv_ptt(); break;
	case 31: FK.say_can = (uint8_t)(rnd(3) ? 0 : rnd(15)); FK.say_deny = (uint8_t)rnd(21); FK.say_out_s = (uint16_t)(rnd(2) ? 0 : rnd(200));
		 FK.say_narrow = rnd(2); break;
	case 32: FK.has_tv = rnd(5) != 0; FK.has_say = rnd(5) != 0; break;
	case 33: case 34: case 35: case 36:	// onto the pages for what goes out through it
		ui_app(&app_dm32);
		FK.on = FK.tropo = FK.has_tv = FK.has_say = FK.tv_open = true;
		sim_usb = USB_SERIAL;
		run(3000);
		if (rnd(2)) {
			dm_say_open();
		} else {
			photo_t p;
			ui_tab(2);
			if (photo_get(photo_count() ? (int)rnd((unsigned)photo_count()) : 0, &p))
				scr_dmtv_send(&p.id);
		}
		break;
	case 37: case 38:			// it goes for a walk
		fake_walk(FK.time += 1000 + rnd(200000), (int32_t)rnd(100000000) - 420000000, 1700000000 + (int32_t)rnd(80000000), 1 + (int)rnd(1500));
		break;
	case 39: if (rnd(3)) fake_track_trim(1 + (int)rnd(3)); else fake_track_clear(); break;
	case 40: FK.forget_dead = rnd(4) == 0; FK.forget_busy = rnd(4) == 0; break;
	case 41: case 42: case 43: {		// onto the pages of its track, or a day of it onto the map
		trk_day_t d;
		ui_app(&app_dm32);
		FK.on = FK.tropo = FK.has_nav = FK.nav_area = true;
		sim_usb = USB_SERIAL;
		run(3000);
		dm_days_open();
		run(300);
		if (rnd(2) && trk_day((int)rnd((unsigned)trk_days()), &d))
			dm_day_open(d.day);
		break;
	}
	case 60: case 61: case 62:		// the sea floor in 3D, wherever the radio is, however it is held, and with little memory at times
		deep_look(rnd(5) ? "/tmp/p4-deep" : NULL);
		P4.map_show |= MAPS_DEEP;
		ui_app(&app_maps);
		ui_tab(1);
		break;
	case 63: case 64: {
		double la, lo;
		sea3d_from((float)rnd(9000) - 4500, (float)rnd(9000) - 4500, &la, &lo);
		fix(la, lo, t_now(), 3, (double)rnd(30));
		break;
	}
	case 65: case 66: sim_roll = (float)rnd(4) * 90; sim_pitch = (float)rnd(3) * 45; break;
	case 67: sim_room = (size_t)(rnd(4) ? 24 : rnd(16)) << 20; break;
	case 68: deep_close(); break;
	case 69: case 70: case 71: case 72: case 73: {	// something of the radio's is on that map, or just off it: made, gone to, or picked from its list
		static uint16_t made;
		static bool cable;		// (a DM-32UV has heard nobody before its app was first opened)
		cable |= dm32_app_up();
		double la, lo;
		char at[80];
		sea3d_from((float)rnd(9000) - 4500, (float)rnd(9000) - 4500, &la, &lo);
		const int32_t a = la7(la), o = la7(lo);
		snprintf(at, sizeof(at), "!%02d%05.2fS/%03d%05.2fE%c%03d/%03dx", (int)-la, (-la - (int)-la) * 60, (int)lo, (lo - (int)lo) * 60, rnd(2) ? 's' : '-',
			 (int)rnd(361), (int)rnd(40));
		switch (rnd(12)) {
		case 0: case 1: case 2: made = navigate_mark_at(a, o, rnd(2) ? "SPOT" : ""); break;
		case 3: case 4: heard(who[rnd(4)], at, -100 + (int)rnd(60), TL_L_FSK38K); break;
		case 5: case 6: if (cable) deep_heard(who[rnd(4)], (float)rnd(9000) - 4500, (float)rnd(9000) - 4500); break;
		case 7: if (made) scr_map_wpt(made); break;
		case 8: if (made) navigate_goto_wpt(made); else navigate_goto_point(a, o, "THERE"); break;
		case 9: scr_map_spot(a, o, rnd(2) ? "There" : ""); break;
		case 10: rnd(2) ? scr_map_station(who[rnd(4)]) : scr_map_heard(rnd(3) ? who[rnd(4)] : NULL, 0); break;
		default: {
			dm_pt_t *p = malloc(60 * sizeof(*p));
			for (int i = 0; i < 60; i++)
				p[i] = (dm_pt_t){ a + (int32_t)rnd(200000), o + (int32_t)rnd(200000), 851000000u + 10u * (uint32_t)i, 2, !rnd(9) };
			scr_map_day(p, rnd(5) ? 60 : 0, "The DM-32's track", "Some day");
			break;
		}
		}
		run(200);
		break;
	}
	case 74: navigate_stop(); dm_heard_clear(); break;
	case 77: case 78: wild_data(0); break;
	case 79: case 80: wild_data(1); break;
	case 81: wild_data(2); break;
	case 82: wild_data(3); break;
	case 83: case 84: wild_data(4); break;
	case 85: case 86: wild_data(5); break;
	case 87: wild_mail(0); break;
	case 88: wild_mail(1); break;
	case 89: case 90: wild_mail(2); break;
	case 91: case 92: case 93: wild_mail(3); break;
	case 94: case 95: wild_mail(4); break;
	case 96: wild_mail(5); break;
	case 97: wild_mail(6); break;
	case 98: case 99: case 100: case 101: case 102: case 103: wild_cps(); break;
	case 104: case 105: case 106: case 107: case 108: case 109: wild_fw(); break;
	case 110: case 111: case 112: case 113: wild_topo(); break;
	case 114: case 115: case 116: case 117: case 118: case 119: case 120: case 121: wild_chat(); break;
	case 75: P4.map_show ^= (uint8_t)(1u << rnd(6)); break;
	case 76: sea3d_prefer(1u << 31 | (uint32_t)rnd(6) << 16 | (uint32_t)rnd(4) << 8 | rnd(256)); break;
	case 44: case 45: ui_app(&app_tides); ui_tab((int)rnd(3)); break;
	case 48: case 49: case 50: ui_app(&app_web); break;
	case 51: case 52: case 53: case 54: {	// a page that something led to, whether the browser is up or not
		static const char *const at[] = { "https://paper.test/", "https://paper.test/two", "https://form.test/", "https://popup.test/", "https://wide.test/",
						  "https://files.test/", "https://poison.test/", "https://nowhere.test/", "http://plain.test/", "https://files.test/manual.pdf" };
		if (rnd(3))
			ui_app(&app_web);
		webtask_open(at[rnd(sizeof(at) / sizeof(at[0]))], rnd(4) != 0);
		break;
	}
	case 55:				// on a Wi-Fi network, or not
		sim_nets[0] = (wifi_net_t){ "Coffee Cart", -66, WA_OPEN };
		sim_nnets = 1;
		if (rnd(3)) {
			net_mode(NET_WIFI);
			net_join("Coffee Cart", "");
		} else {
			net_mode((int)rnd(3));
		}
		break;
	case 56: webtask_try_fall = rnd(2) ? "fell" : "memory"; break;
	case 57: sim_web_late = (int)rnd(3) * 700; break;
	case 58: sim_kiss_apps = rnd(3) ? (int)rnd(KISS_APPS + 1) : 0; break;	// apps on the Wi-Fi come and go, and send what isn't always a packet
	case 59:
		for (int k = (int)rnd(8); k > 0 && sim_kiss_out; k--) {
			uint8_t f[KISS_FRAME];
			pk_frame_t g = { .control = PK_UI, .pid = 0xF0, .info = f, .len = (uint16_t)rnd(200), .command = true };
			for (size_t i = 0; i < sizeof(f); i++)
				f[i] = (uint8_t)rnd(256);
			int n = KISS_LEAST + (int)rnd(KISS_FRAME - KISS_LEAST + 1);
			static uint8_t made_[KISS_FRAME];
			if (rnd(2) && ax25_addr_parse("CQ", 2, &g.dst) && ax25_addr_parse(who[rnd(4)], strlen(who[0]) - 2, &g.src) && (n = pk_encode(&g, made_, sizeof(made_))) >= KISS_LEAST)
				memcpy(f, made_, (size_t)n);
			(void)sim_kiss_out(f, n > 0 ? n : KISS_LEAST);
		}
		break;
	case 46: case 47: fix(-34 - (double)rnd(140) / 10, 166 + (double)rnd(130) / 10, t_now(), 3, 0); break;	// anywhere round the country
	default: break;
	}
}

// With --shake-keys LilyGO's keyboard is on it as well, and a cat walks over that: any of its keys, those that do most the
// oftenest, some left down; and it is taken off and put on
static bool keys_mode;
static void any_keys(void)
{
	static const uint8_t often[] = { 50, 50, 60, 60, 60, 59, 68, 64, 64, 11, 54, 55, 63, 53 };	// arrows, Enter, Esc, Tab, space, delete, Shift
	if (rnd(hw_kb_there() ? 300 : 20) == 0)
		sim_kb_on(!hw_kb_there());
	for (int i = (int)rnd(7); i > 0; i--) {
		const int n = rnd(3) ? often[rnd(sizeof(often))] : 1 + (int)rnd(68);
		sim_kb_key(n, true);
		run(rnd(9) ? (int)rnd(80) : (int)rnd(2500));
		if (rnd(9))			// (else it is down until it is come to again)
			sim_kb_key(n, false);
		run((int)rnd(60));
	}
}

static void shake(unsigned seed, int steps)
{
	srand(seed);
	signal(SIGALRM, stuck);
	static int16_t mic[16000 * 4];
	babble(mic, 16000 * 2, 16000, 2);
	ui_sleep_after((int)rnd(3) * 30);
	for (shaken = 0; shaken < steps; shaken++) {
		alarm(60);
		unsigned was = (unsigned)rand();
		if (say)
			printf("step %d (%s)\n", shaken, ui_top()->title ? ui_top()->title : "?"), fflush(stdout);
		srand(was);
		if (rnd(5))
			any_finger();
		else
			any_news();
		if (apps_mode)
			any_app();
		if (keys_mode)
			any_keys();
		sim_mic = mic;
		sim_mic_pairs = 16000 * 2;
		for (int i = (int)rnd(4); i > 0; i--)
			voice_step();
		if (cw_on()) {
			sim_dot = rnd(3) == 0;
			sim_dash = rnd(3) == 0;
			for (int i = 0; i < 60; i++, sim_ms += 4) {
				if (!cw_tx_key(hw_ms(), hw_cw_key()))
					cw_rx_sample(hw_ms(), rnd(2) ? -120 : -70);
			}
		}
		if (rnd(60) == 0)
			home();
		if (rnd(12) == 0 && !ui_asleep())
			whole();
		aprs_poll();
	}
	alarm(0);
	if (keys_mode) {
		sim_kb_on(false);
		run(200);
		CHECK(!hw_kb_contacts());
	}
	CHECK(!FS.wrong);
	CHECK(FS.wiped ? fake_loader_whole() : fake_stub_whole());	// (whatever was done: what starts the radio, and its codec, are as they were)
	const char *in = ui_app_now()->name;
	if (apps_mode) {		// out of whatever app it ended in: the DM-32's lets go of the USB port, unless its switch
		ui_app(ui_app_complete());	// says otherwise, and of the P4's own radio: at once, or half a minute after the cable is out
		CHECK(!dm32_app_up() && dm32_app_linked() == sim_usb_on);
		sim_usb = USB_NONE;
		run(100);
		sim_ms += 31000;
		run(100);
		CHECK(!radio_parked());
	}
	if (ui_app_now() != ui_app_complete())	// (a finger that was held on the bar at the top has opened the apps' page)
		ui_app(ui_app_complete());
	home();
	CHECK(ui_top() == &scr_home);
	printf("T-Display P4 shaken%s: %d steps from %u, %d failed; the slowest turn %.0f ms, on %s; it ended in %s\n",
	       keys_mode ? ", keys, apps and all" : apps_mode ? ", apps and all" : "", steps, seed, bad, slowest, slow_on, in);
}

// ---- The sea floor, in a bare map -----------------------------------------------------------------------------------
static int count(uint16_t c)		// the map's pixels of this color
{
	int n = 0;
	for (int i = LCD_W * UI_STATUS; i < LCD_W * (LCD_H - UI_TABS); i++)
		n += sim_glass()[i] == c;
	return n < 200 ? 0 : n;		// (the smooth edges of the buttons have a few of any color)
}

static int photo(void) { return count(PK_PHOTO_LAND) + count(PK_PHOTO_SEA); }
static int depths(void)
{
	int n = 0;
	for (int z = 10; z <= 17; z++)
		n += count(PK_SEA(z));
	return n;
}

static bool settled(void)		// everything there is to read has been, and nothing is asked for again
{
	run(4500);			// (and a toast has gone)
	uint32_t was = tc_serial();
	run(2500);
	return tc_serial() == was && !tc_busy() && map_smooth();
}

// The same, with no contour line, bush or photo in any picture on the way there, and the bare land in the last
static bool settled_bare(void)
{
	int n = 0;
	for (int i = 0; i < 40; i++) {
		run(24);
		n += count(PK_LINES) + count(PK_BUSH) + photo();
	}
	return settled() && !n && !count(PK_LINES) && !count(PK_BUSH) && !photo() && count(PK_BARE) > 5000;
}

// The sea floor's names are written over it (names.c), on that map only, in letters that are all there
static void test_names(void)
{
	static const font_t *const f[] = { &f24, &f28 };
	for (unsigned k = 0; k < 2; k++)
		for (int c = 0x21; c < 0x100; c++) {
			char one[2] = { (char)c, 0 };
			bool there = c < 0x7F || (c >= 0x80 && c <= 0x89) || (c > 0xA0 && c != 0xAD && c != 0xB5);
			if (there && !f[k]->g[c].w)
				printf("no letter 0x%02X in font %u\n", c, k);
			CHECK(!there || (f[k]->g[c].w && d_textw(f[k], one) > 0));
		}
	coast(1 | 4);
	FILE *t = fopen("/tmp/p4-coast/maps/sea/names.txt", "w");
	CHECK(t != NULL);
	if (!t)
		return;
	fprintf(t, "# names 1\n-38.8500\t175.9000\tx\t0\t10\t16\tNO FISHING|\xC5\x8Ctama\n"
		"-38.8600\t175.9000\tw\t0\t10\t16\tMercury Bay\n-38.8400\t175.9050\tp\t1\t12\t16\tK\xC5\x8Dkako Reef\n");
	fclose(t);
	tc_open("/tmp/p4-coast");
	CHECK(names_n() == 3);
	const uint16_t red = RGB(190, 16, 16), blue = RGB(0, 56, 150);
	fix(-38.85, 175.9, t_now(), 5, 0);
	home();
	press(10001, TAB_MAP);
	press(4, -1);
	CHECK(settled() && !count(red) && !count(blue));	// the topo map prints its own
	press(14, -1);
	CHECK(settled_bare() && count(red) > 300 && count(blue) > 300);
	shot("e07_names");
	drag_at(270, 700, 270, 560, 200);	// they go with the map (held sideways, the southern one comes out from behind the card only as it glides on)
	CHECK(count(red) > 300 && (d_way != D_UP || count(blue) > 300));
	CHECK(settled_bare() && count(red) > 300 && count(blue) > 300);
	press(14, -1);
	CHECK(settled() && !count(red) && !count(blue));
}

static void test_sea_floor(void)
{
	int x, y;
	coast(1 | 2 | 4);
	fix(-39.2, 175.57, t_now(), 300, 0);
	home();
	press(10001, TAB_MAP);
	press(4, -1);
	CHECK(!(P4.map_show & MAPS_SEA) && !strcmp(map_layer_name(), "Topo map"));
	CHECK(settled() && ui_find(14, -1, &x, &y) && count(PK_LINES) > 50000 && count(PK_WATER) > 50000 && !depths());
	press(14, -1);			// on: none of it is here, so the map goes to it, all of it, 48 km away
	CHECK(settled_bare() && depths() > 100000 && !strcmp(map_layer_name(), "Sea floor"));
	shot("e01_sea_floor");
	int n = depths();
	press(14, -1);			// off, and the map stays where it is
	CHECK(settled() && !depths() && count(PK_LINES) > 100000 && !strcmp(map_layer_name(), "Topo map"));
	press(14, -1);
	CHECK(settled_bare() && depths() == n);

	// From as far out as the map goes to as close in: a bare map all the way, and the depths wherever there are any
	for (int i = 0; i < 24; i++)
		press(3, -1), run(300);
	CHECK(settled_bare());
	for (int i = 1; i <= 26; i++) {
		int z = (11 + i) / 2;	// from zoom 5, half a zoom at a time: the nearest whole one
		press(2, -1);
		CHECK(settled_bare());
		if (z >= 10 && z < 14)
			CHECK(count(PK_SEA(z)) > 15000);
		else if (z >= 14 && z < 16)	// (every other tile is missing here: the topo map's own, without the topo)
			CHECK(count(PK_SEA(z)) > 20000 && count(PK_WATER) > 20000);
		else if (z >= 17)	// where the last zoom has no tile the one before it is there, magnified
			CHECK(count(PK_SEA(17)) > 10000 && (z > 17 || count(PK_SEA(16)) > 10000));
		if (i == 20)
			shot("e02_sea_floor_close");
	}
	shot("e03_sea_floor_closest");

	// Where there is none of it, the bare map goes on, and a tap turns it off where the map is
	press(4, -1);
	for (int i = 0; i < 6; i++)
		press(3, -1), run(300);
	CHECK(settled_bare() && !depths() && count(PK_WATER) > 50000 && (P4.map_show & MAPS_SEA));
	shot("e04_none_here");
	press(14, -1);
	CHECK(settled() && !(P4.map_show & MAPS_SEA) && count(PK_LINES) > 50000);
	fix(-38.85, 175.75, t_now(), 5, 0);	// 9 km from the nearest of it: that comes into view, about as close as the map was
	press(4, -1);
	CHECK(settled() && !depths());
	press(14, -1);
	CHECK(settled_bare() && depths() > 20000);

	// The sheet: one map of the three. The waves go back to the one that was picked before the sea floor
	press(1, -1);
	press(10002, 1);
	CHECK(settled() && count(PK_PHOTO_LAND) > 50000 && !depths() && !strcmp(map_layer_name(), "Aerial photos"));
	press(1, -1);
	press(10002, 2);
	CHECK(settled_bare() && depths() > 20000 && !strcmp(map_layer_name(), "Sea floor"));
	S.night = true;
	d_theme(true);
	ui_dirty();
	run(400);
	shot("e05_sea_floor_night");
	S.night = false;
	d_theme(false);
	press(14, -1);
	CHECK(settled() && count(PK_PHOTO_LAND) > 50000 && !depths());
	press(1, -1);
	press(10002, 0);
	CHECK(settled() && count(PK_LINES) > 50000 && !photo());
	// Zoomed out farther than the sea floor goes: it goes to it
	for (int i = 0; i < 24; i++)
		press(3, -1), run(300);
	press(14, -1);
	CHECK(settled_bare() && depths() > 5000);
	press(14, -1);
	// The sheet opened from Settings turns it on without moving the map
	fix(-39.2, 175.57, t_now(), 300, 0);
	press(4, -1);
	home();
	press(7, T_SET);
	reach(7, -1);
	press(10002, 2);
	CHECK(P4.map_show & MAPS_SEA);
	press(10001, TAB_MAP);
	CHECK(settled_bare() && !depths());
	// Where none of the packs has anything, with all of them asked: that is looked up once
	fix(-36.0, 178.5, t_now(), 0, 0);
	press(4, -1);
	CHECK(settled() && !depths() && !count(PK_BARE));
	fix(-39.2, 175.57, t_now(), 300, 0);
	press(4, -1);

	// No sea floor on the card: no button for it, the map that was there before, and the sheet says where it goes
	coast(1);
	CHECK(settled() && !ui_find(14, -1, &x, &y) && !strcmp(map_layer_name(), "Topo map") && count(PK_LINES) > 50000);
	press(1, -1);
	CHECK(ui_find(10002, 0, &x, &y) && !ui_find(10002, 1, &x, &y) && !ui_find(10002, 2, &x, &y));
	CHECK(ui_find(10002, 3, &x, &y));
	shot("e06_no_sea_floor");
	press(10002, 0);
	for (int i = 0; i < 12; i++)
		press(2, -1), run(300);
	coast(2);			// the topo map picked, and only photos there: those
	CHECK(settled() && !strcmp(map_layer_name(), "Aerial photos") && photo() > 100000);
	// Nothing but the sea floor: it is the map, picked or not
	coast(4);
	CHECK(settled() && !ui_find(14, -1, &x, &y) && !strcmp(map_layer_name(), "Sea floor") && !(P4.map_show & MAPS_SEA));
	press(1, -1);
	press(10002, 2);
	CHECK(settled_bare() && depths() > 5000);

	tc_open(hw_sd_root());		// the card as it was
	press(1, -1);
	press(10002, 0);
	fix(-39.2, 175.57, t_now(), 300, 0);
	press(4, -1);
	run(400);
}

// The sea floor's other colors, dark ones: they lie in a bare map as dark, and nothing pale is there on the way to it
static int astray(void)
{
	return count(PK_LINES) + count(PK_BUSH) + count(PK_BARE) + count(PK_WATER) + photo() + depths() +
	       count(pk_dim(PK_LINES)) + count(pk_dim(PK_BUSH));
}

static bool settled_dark(void)
{
	int n = 0;
	for (int i = 0; i < 40; i++) {
		run(24);
		n += astray();
	}
	int map = count(PK_DARK_LAND) + count(PK_DARK_WATER);
	for (int z = 10; z <= 17; z++)
		map += count(PK_DARK(z));
	return settled() && !n && !astray() && map > LCD_W * 400;
}

static int glow(void)			// how bright the map's red is, all in all: 0 to 31
{
	long n = 0;
	for (int i = LCD_W * UI_STATUS; i < LCD_W * (LCD_H - UI_TABS); i++)
		n += sim_glass()[i] >> 11;
	return (int)(n / (LCD_W * (LCD_H - UI_TABS - UI_STATUS)));
}

static void test_sea_dark(void)
{
	int x, y;
	coast(1 | 2 | 4 | 8);
	fix(-38.85, 175.9, t_now(), 5, 0);
	home();
	press(10001, TAB_MAP);
	press(4, -1);
	CHECK(settled() && count(PK_LINES) > 50000 && !strcmp(map_layer_name(), "Topo map"));
	press(1, -1);
	CHECK(ui_find(10002, 7, &x, &y));	// a row for them
	press(10002, 3);
	CHECK(settled_dark() && !strcmp(map_layer_name(), "Sea floor, dark"));
	shot("e08_sea_dark");
	for (int i = 0; i < 24; i++)
		press(3, -1), run(300);
	CHECK(settled_dark());
	for (int i = 1; i <= 26; i++) {
		int z = (11 + i) / 2;
		press(2, -1);
		CHECK(settled_dark());
		if (z >= 10 && z <= 17)
			CHECK(count(PK_DARK(z)) > 20000);
	}
	fix(-39.2, 175.57, t_now(), 5, 0);	// away from it
	press(4, -1);
	for (int i = 0; i < 8; i++)
		press(3, -1), run(300);
	CHECK(settled_dark() && count(PK_DARK_WATER) > 50000);
	int day = glow();
	S.night = true;				// at night it is as dark as by day, and not turned about as a pale map is
	d_theme(true);
	ui_dirty();
	run(400);
	CHECK(glow() <= day);
	shot("e09_sea_dark_night");
	S.night = false;
	d_theme(false);
	press(14, -1);				// off: the topo map in its own colors; and on again, dark as before
	CHECK(settled() && count(PK_LINES) > 50000 && count(PK_WATER) > 50000);
	CHECK(!count(PK_DARK_LAND) && !count(PK_DARK_WATER));
	press(14, -1);
	CHECK(settled_dark());
	press(1, -1);
	press(10002, 2);			// the row above: in its own colors
	CHECK(settled_bare() && !count(PK_DARK_LAND) && !strcmp(map_layer_name(), "Sea floor"));
	press(14, -1);
	tc_open(hw_sd_root());
	run(400);
}

// ---- The card: its row in Settings, and what is said when one goes, comes, can't be read or is worn out -----------------
static void card_says(bool brief, const char *want)
{
	char t[80];
	card_text(t, sizeof(t), brief);
	if (strcmp(t, want)) {
		printf("the card's line is \"%s\", not \"%s\"\n", t, want);
		bad++;
	}
	const int room = UI_W - 100 + (ui_wide() ? 8 : 0);	// (the second line of a row with an icon: ui_row)
	if (d_textw(&f24, t) > room) {
		printf("the card's line \"%s\" is %d wide: too long for its row by %d\n", t, d_textw(&f24, t),
		       d_textw(&f24, t) - room);
		bad++;
	}
	checks += 2;
}

static void toast_says(const char *want)
{
	run(300);
	if (strcmp(ui_toast_text(), want)) {
		printf("what is said is \"%s\", not \"%s\"\n", ui_toast_text(), want);
		bad++;
	}
	checks++;
	run(2700);			// ... and it has gone
}

static void test_card(void)
{
	extern int sim_sd_state, sim_sd_seen, sim_sd_wrong;
	extern bool sim_sd_found, sim_sd_counted, sim_sd_ro;
	extern uint64_t sim_sd_free;
	static const char *const seen[] = { "Unreadable", "Unreadable", "Blank", "NTFS", "Linux format", "Mac format" };
	char want[80];
	home();
	sim_sd_in = sim_sd_found = sim_sd_counted = true;
	sim_sd_ro = false;
	sim_sd_wrong = 0;
	run(3000);
	card_says(true, "28.0 GB free of 128 GB");
	card_says(false, "128 GB exFAT, 40 MHz");
	sim_sd_counted = false;
	card_says(true, "128 GB. Counting what is free");
	sim_sd_counted = true;
	sim_sd_wrong = 1;
	card_says(false, "128 GB exFAT, 40 MHz, 1 slip");
	sim_sd_wrong = 123456;
	card_says(false, "128 GB exFAT, 40 MHz, 999 slips");
	sim_sd_wrong = 0;
	// (the sizes cards come in, as their labels have them)
	extern uint64_t sim_sd_card, sim_sd_size;
	static const struct { uint64_t card, size, free; const char *full, *brief; } sizes[] = {
		{ 63864569856ull, 63847792640ull, 59600000000ull, "63.8 GB exFAT, 40 MHz", "59.6 GB free of 64 GB" },
		{ 512110190592ull, 512076873728ull, 488800000000ull, "512 GB exFAT, 40 MHz", "489 GB free of 512 GB" },
		{ 1024209543168ull, 1024175636480ull, 999400000000ull, "1.0 TB exFAT, 40 MHz", "999 GB free of 1.0 TB" },
		{ 2000398934016ull, 2000365379584ull, 1888800000000ull, "2.0 TB exFAT, 40 MHz", "1.8 TB free of 2.0 TB" },
		{ 127865454ull * 512, 127800000ull * 512, 900000000ull, "65.4 GB exFAT, 40 MHz", "900 MB free of 65 GB" },
	};
	for (unsigned k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
		sim_sd_card = sizes[k].card;
		sim_sd_size = sizes[k].size;
		sim_sd_free = sizes[k].free;
		card_says(false, sizes[k].full);
		card_says(true, sizes[k].brief);
	}
	sim_sd_card = 128043712512ull;
	sim_sd_size = 128010158080ull;
	sim_sd_free = 28000000000ull;
	// Taken out: said, and the map says why it has nothing to show
	sim_sd_in = false;
	sim_sd_state = SD_NONE;
	toast_says("The card is out");
	card_says(true, "None found. Put one in");
	card_says(false, "None found");
	// Its row, tapped with the slot still empty: looked into again, and said
	sim_sd_found = false;
	press(7, T_SET);
	reach(8, -1);
	toast_says("No card found");
	shot("e10_card_none");
	// One that a computer formatted some other way: which, and what to do about it
	for (int k = 0; k <= SD_SEEN_MAC; k++) {
		sim_sd_seen = k;
		sim_sd_state = SD_FORMAT;
		if (k == 0)
			toast_says("This card can't be read: Settings says why");
		snprintf(want, sizeof(want), "%s: use exFAT or FAT32", seen[k]);
		card_says(true, want);
		card_says(false, want);
	}
	run(300);
	shot("e11_card_mac");
	// One that keeps failing
	sim_sd_state = SD_FAULT;
	toast_says("The card failed: starting it again");
	card_says(true, "It is failing. Tap to try again");
	card_says(false, "It is failing");
	// A good one put in, found by a tap on the row
	sim_sd_found = true;
	reach(8, -1);
	toast_says("The card is in");
	card_says(true, "28.0 GB free of 128 GB");
	// ... which turns out to be worn out: it is kept, to be read
	sim_sd_ro = true;
	toast_says("The card can't be written any more");
	card_says(true, "Worn out. It can only be read");
	card_says(false, "128 GB exFAT, 40 MHz, read only");
	CHECK(hw_sd_ok());
	shot("e12_card_worn");
	sim_sd_in = false;
	sim_sd_state = SD_NONE;
	toast_says("The card is out");
	sim_sd_in = true;
	toast_says("The card is in, for reading only");
	sim_sd_ro = false;
	run(300);
	home();
}

// ---- The map, when the card fails under it -------------------------------------------------------------------------
static bool first_tile(uint32_t x, uint32_t y, void *ctx)
{
	uint32_t *at = ctx;
	at[0] = x;
	at[1] = y;
	at[2] = 1;
	return false;
}

static int tile_is(uint8_t z, const uint32_t *at)
{
	int st;
	tc_get(TILES_TOPO, z, at[0], at[1], z == 13 ? 0 : 1, &st);	// (the one at zoom 13 is wanted first)
	return st;
}

static void test_map_card(void)
{
	extern int sim_sd_state;
	char cmd[400];
	uint32_t at[3] = { 0 }, other[3] = { 0 };
	const uint8_t z = 13;
	home();
	tc_open(hw_sd_root());
	tc_walk(TILES_TOPO, z, first_tile, at);
	tc_walk(TILES_TOPO, 12, first_tile, other);
	CHECK(at[2] && other[2] && tile_is(z, at) == TC_LOADING);
	run(300);
	CHECK(tile_is(z, at) == TC_READY);
	// A bad spot on the card under the map: every block of this zoom opens, and can't be read. The tile is asked for
	// three times, a second apart, in case it was the card's moment; then it is left out, like sea. The map doesn't
	// wait for it for ever, and the card isn't asked for it for ever
	snprintf(cmd, sizeof(cmd), "cd %s/maps/topo/%u && for f in *.tdp; do mv $f $f.was && mkdir $f || exit 1; done", sim_sd, z);
	CHECK(system(cmd) == 0);
	tc_open(hw_sd_root());		// (the files it had open are still the good ones, here)
	CHECK(tile_is(z, at) == TC_LOADING && tile_is(12, other) == TC_LOADING);
	run(300);
	CHECK(tile_is(z, at) == TC_LOADING && tile_is(12, other) == TC_READY);	// (the rest of the map isn't kept waiting)
	run(1200);
	CHECK(tile_is(z, at) == TC_LOADING);
	run(3000);
	CHECK(tile_is(z, at) == TC_EMPTY);
	// With no card in use it is another matter: nothing is given up, the map waits for a card
	tc_open(hw_sd_root());
	sim_sd_in = false;
	sim_sd_state = SD_NONE;
	CHECK(tile_is(z, at) == TC_LOADING);
	run(9000);
	CHECK(tile_is(z, at) == TC_LOADING);
	// ... and has its tile when there is one (p4_main.c opens the packs again when a card is taken into use)
	snprintf(cmd, sizeof(cmd), "cd %s/maps/topo/%u && for f in *.tdp.was; do rmdir ${f%%.was} && mv $f ${f%%.was} || exit 1; done",
		 sim_sd, z);
	CHECK(system(cmd) == 0);
	sim_sd_in = true;
	tc_open(hw_sd_root());
	CHECK(tile_is(z, at) == TC_LOADING);
	run(300);
	CHECK(tile_is(z, at) == TC_READY);
	run(3000);			// (what was said about the card has gone)
}

// ---- The apps -----------------------------------------------------------------------------------------------------
// The toolkit's own things to press: a tab, the Apps button at the left of an app's tabs, a sheet's rows, its yes
enum { O_BACK = 10000, O_TAB, O_SHEET, O_SHEET_OUT, O_YES, O_NO, O_BANNER, O_TOAST, O_APPS, O_APPS_HOLD, O_NOTHING };
static void to_apps(void)
{
	if (ui_sheet_up())
		ui_sheet_close();
	apps_open();
	run(2700);
}

enum { PK_RADIO, PK_DM32, PK_MAPS, PK_TIDES, PK_WEB, PK_ALL, PK_N };	// the start screen's buttons, from the top
static void test_apps(void)
{
	// the start screen: the apps, none of them up yet
	apps_start();
	run(100);
	CHECK(ui_app_now() == &app_picker && ui_depth() == 1);
	shot("a0_apps");
	int x, y;
	for (int i = 0; i < PK_N; i++)
		CHECK(ui_find(1, i, &x, &y));
	CHECK(!ui_find(O_TAB, -1, &x, &y) && !ui_find(O_APPS, -1, &x, &y));	// no tabs under it
	// Tropo complete is what it was: its five tabs, no Apps button, Home on top
	press(1, PK_ALL);
	CHECK(ui_app_now() == ui_app_complete() && ui_top() == &scr_home && ui_tab_now() == TAB_HOME);
	CHECK(ui_find(O_TAB, 4, &x, &y) && !ui_find(O_APPS, -1, &x, &y));
	press(O_TAB, TAB_MAP);
	CHECK(ui_top() == &scr_map);
	// a tap on the bar at the very top does nothing; a finger held there comes back to the apps, from anywhere
	tap_at(120, 28);
	CHECK(ui_app_now() == ui_app_complete() && ui_top() == &scr_map);
	int buzzes = sim_buzzes;
	hold_at(120, 28, 700);
	CHECK(ui_app_now() == &app_picker && sim_buzzes == buzzes + 1);
	press(1, PK_ALL);
	press(7, T_SET);
	CHECK(ui_depth() == 2);
	hold_at(400, 20, 700);
	CHECK(ui_app_now() == &app_picker && ui_depth() == 1);
	// ... and a finger that only passes over it scrolls as it always did
	press(1, PK_ALL);
	drag_at(270, 30, 270, 400, 200);
	CHECK(ui_app_now() == ui_app_complete());
	// a tap on a sheet's name does nothing either: the sheet stays, and so does the app
	press(O_TAB, TAB_MAP);
	map_layers_menu();
	run(100);
	int id = 0, arg, box[4] = { 0 };
	for (int i = 0; i < ui_zones(i, &id, &arg, box) && id != O_NOTHING; i++)
		;
	CHECK(id == O_NOTHING);
	tap(box[0] + box[2] / 2, box[1] + 44);
	CHECK(ui_sheet_up() && ui_app_now() == ui_app_complete());
	ui_sheet_close();
	to_apps();
	// a message that comes while the start screen is up: what it says, tapped, opens over it, and back is the start
	// screen again
	char me[TL_CALL_LEN], line[100];
	app_mycall(me);
	snprintf(line, sizeof(line), ":%-9s:At the start screen{71", me);
	heard("ZL2TDK-7", line, -80, TL_L_SHARED);
	run(300);
	CHECK(ui_find(O_BANNER, -1, &x, &y));
	press(O_BANNER, -1);
	run(200);
	CHECK(ui_app_now() == &app_picker && ui_depth() == 2);
	shot("a0_apps_message_over");
	press(O_BACK, -1);
	CHECK(ui_depth() == 1 && ui_app_now() == &app_picker);
	run(2700);

	// ---- 433 radio: the radio inside, and nothing else ----
	press(1, PK_RADIO);
	CHECK(ui_app_now() == &app_radio && ui_top() == &scr_radio_home);
	shot("a1_radio");
	CHECK(ui_find(O_APPS, 0, &x, &y) && (d_way == D_LEFT ? x > D_W - 84 : x < 84) && ui_find(O_TAB, 2, &x, &y) && !ui_find(O_TAB, 3, &x, &y));
	// its card is the radio's settings; its buttons send a position and start a message
	press(8, -1);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Radio"));
	press(O_BACK, -1);
	press(9, -1);
	CHECK(strstr(ui_toast_text(), "Position") || strstr(ui_toast_text(), "fix") || strstr(ui_toast_text(), "callsign"));
	run(2700);
	press(10, -1);
	CHECK(ui_sheet_up() || ui_depth() == 2);
	shot("a2_radio_new_message");
	if (ui_sheet_up())
		ui_sheet_close();
	ui_pop_to(&scr_radio_home);
	run(100);
	// what goes with the radio is on it, what doesn't isn't: voice, CW and WSPR, no weather, no battery
	CHECK(ui_find(7, T_VOICE, &x, &y) && ui_find(7, T_CW, &x, &y) && ui_find(7, T_WSPR, &x, &y) && ui_find(7, T_RADIO, &x, &y));
	CHECK(!ui_find(7, T_WX, &x, &y) && !ui_find(7, T_KES, &x, &y) && !ui_find(7, T_BAT, &x, &y));
	press(7, T_CW);
	CHECK(ui_depth() == 2 && cw_on());
	press(O_BACK, -1);
	CHECK(!cw_on() && ui_top() == &scr_radio_home);
	// its tabs are the same screens Tropo complete has
	press(O_TAB, 1);
	CHECK(ui_top() == &scr_msgs);
	shot("a3_radio_messages");
	press(O_TAB, 2);
	CHECK(ui_top() == &scr_stas);
	shot("a4_radio_stations");
	// the stations on the map: this app has no map of its own, so it comes up over the list, with the way back
	press(UI_ACT0, -1);
	CHECK(ui_top() == &scr_map && ui_depth() == 2 && ui_find(15, -1, &x, &y));
	shot("a5_radio_map_over");
	press(15, -1);
	CHECK(ui_top() == &scr_stas && ui_depth() == 1);
	// back on the first tab from another, as in Tropo complete
	press(O_TAB, 0);
	CHECK(ui_top() == &scr_radio_home);
	// the Apps button
	press(O_APPS, 0);
	CHECK(ui_app_now() == &app_picker);
	run(2700);

	// ---- GPS and maps ----
	press(1, PK_MAPS);
	CHECK(ui_app_now() == &app_maps && ui_top() == &scr_gps_home);
	shot("a6_maps_home");
	CHECK(ui_find(7, T_TIDES, &x, &y) && ui_find(7, T_CAM, &x, &y) && ui_find(7, T_PHOTOS, &x, &y) && !ui_find(7, T_CW, &x, &y));
	CHECK(!ui_find(7, T_VOICE, &x, &y) && !ui_find(7, T_RADIO, &x, &y) && !ui_find(9, -1, &x, &y));
	ui_scroll_to(100000);
	run(100);
	CHECK(ui_find(7, T_WX, &x, &y) && ui_find(7, T_SET, &x, &y) && !ui_find(7, T_VOICE, &x, &y) && !ui_find(7, T_RADIO, &x, &y));
	ui_scroll_to(0);
	run(100);
	int before = wpt_n();
	press(11, -1);			// Mark here
	CHECK(wpt_n() == before + 1);
	run(2700);
	press(12, -1);			// Open the map: this app's own tab
	CHECK(ui_top() == &scr_map && ui_depth() == 1 && ui_tab_now() == 1 && !ui_find(15, -1, &x, &y));
	shot("a7_maps_map");
	press(O_TAB, 2);
	CHECK(ui_top() == &scr_nav);
	shot("a8_maps_nav");
	press(O_TAB, 0);
	press(1, -1);			// where it is: the map
	CHECK(ui_top() == &scr_map && ui_tab_now() == 1);
	press(O_TAB, 0);
	reach(13, 0);			// its waypoints
	CHECK(ui_depth() == 2 && strstr(ui_top()->title, "aypoint"));
	// a waypoint on the map from its page goes to this app's Map tab
	scr_map_wpt(1);
	run(100);
	CHECK(ui_top() == &scr_map && ui_depth() == 1 && ui_tab_now() == 1);
	press(O_TAB, 0);
	reach(13, 3);			// the map's layers: a sheet
	CHECK(ui_sheet_up());
	shot("a9_maps_layers");
	ui_sheet_close();
	run(100);
	reach(13, 2);
	CHECK(ui_depth() == 2);
	press(O_BACK, -1);
	to_apps();
}

// ---- The tides ----------------------------------------------------------------------------------------------------
// What its button says, held against the sums themselves: the next high or low at that place, by the clock there
static bool says_next(const char *place)
{
	char b[96], brief[32], want[96], hm[8], name[64];
	tide_turn_t q[8];
	const int p = tide_find(place);
	const uint32_t t = app_time();
	const int n = tide_turns(p, t, t + 86400, q, 8);
	tides_line(b, sizeof(b), false, NULL, 0);
	tides_line(brief, sizeof(brief), true, NULL, 0);
	if (n < 3)
		return false;
	app_fmt_time(q[0].t + 30, hm, sizeof(hm));
	d_from_utf8(name, sizeof(name), (const uint8_t *)place, (int)strlen(place));
	snprintf(want, sizeof(want), "%s at %s, %s", q[0].high ? "High" : "Low", hm, name);
	const bool is = !strcmp(b, want);
	snprintf(want, sizeof(want), "%s %s", q[0].high ? "High" : "Low", hm);
	if (!is || strcmp(brief, want))
		printf("  (the tides: \"%s\", \"%s\" for %s)\n", b, brief, want);
	return is && !strcmp(brief, want);
}

static bool tides_say(const char *what)	// that is in what its button says
{
	char b[96];
	tides_line(b, sizeof(b), false, NULL, 0);
	return strstr(b, what) != NULL;
}

// The sea floor in 3D, one of the map's layers in the GPS and maps app (deep_card.c makes a small one)
int deep_card(const char *root);
float deep_card_ground(float x, float y);
extern int s3_laid;
static int differ(const uint16_t *a, const uint16_t *b)
{
	int n = 0;
	for (int i = UI_STATUS * LCD_W; i < (LCD_H - UI_TABS) * LCD_W; i++)
		n += a[i] != b[i];
	return n;
}
static bool deep_rests(int ms)		// it is open, has all its squares and has come to rest
{
	int still = 0;
	for (int t = 0; t < ms && still < 8; t += 24) {
		run(24);
		still = deep_state() == DEEP_ON && !sea3d_moving() && !sea3d_missing() ? still + 1 : 0;
	}
	if (still < 8)
		printf("(3D: state %d, moving %d, missing %d)\n", deep_state(), sea3d_moving(), sea3d_missing());
	return still >= 8;
}
static void test_deep_keys(void);
// What else of the radio's is on it: waypoints, stations and photos, their cards, the way to where you're going; and how much taller than
// it is the ground is drawn
enum { IN3D_ = 40, D_GUIDE = IN3D_ + 5, D_CLOSE, D_MSG, D_GO, D_MORE, D_DAY = IN3D_ + 17, D_DAY_OFF, D_NEARER };	// (map.c's buttons there)
static void deep_wpt(const char *name, float x, float y)
{
	double la, lo;
	sea3d_from(x, y, &la, &lo);
	CHECK(navigate_mark_at(la7(la), la7(lo), name));
	run(1200);
}
static char wn_[NAV_NAME_LEN + 1];
static nav_wpt_t wn_w;
static bool wn_take(const nav_wpt_t *w, void *c)
{
	if (wn_[0] && strcmp(w->name, wn_))
		return true;
	wn_w = *w;
	*(int *)c += 1;
	return true;
}
static int wpts_named(const char *name)		// how many are called that (NULL: how many there are); wn_w is the last of them
{
	int n = 0;
	snprintf(wn_, sizeof(wn_), "%s", name ? name : "");
	navigate_wpt_each(wn_take, &n);
	return n;
}
static void deep_from(float x, float y, float dist, float yaw, float tilt)
{
	const rl_cam_t c = { x, y, -60, dist, yaw, tilt, 0, 0 };
	sea3d_follow(false);
	sea3d_cam(&c);
	CHECK(deep_rests(9000));
}
static bool deep_tap(float x, float y)		// what is there on the water, looked at with it in the middle: held sideways there isn't much of it over a card
{
	float sx, sy;
	bool behind;
	deep_from(x, y, 2600, 0.35f, 0.9f);
	if (!sea3d_glass(x, y, &sx, &sy, &behind) || behind)
		return false;
	tap((int)sx, (int)sy);
	run(700);
	return true;
}
static void test_deep_marks(void)
{
	nav_view_t v;
	double la, lo;
	char info[80], b[64];
	int x, y;
	const uint8_t shown = P4.map_show;
	const rl_cam_t was = *sea3d_where();
	// a place in metres without the long sums is where those have it, all over the map
	float worst = 0, ring[3];
	CHECK(sea3d_ring(sqs_first(), SQS_FIRST, ring));
	for (int k = 0; k < 3000; k++) {
		const float r = fabsf(ring[2]);
		sea3d_from(ring[0] + (float)((k * 7919) % 2000 - 1000) / 1000 * r, ring[1] + (float)((k * 104729) % 2000 - 1000) / 1000 * r, &la, &lo);
		float a, c, d, e;
		CHECK(deep_spot(la7(la), la7(lo), &a, &c));
		sea3d_spot(la7(la) / 1e7, la7(lo) / 1e7, &d, &e);
		worst = fmaxf(worst, hypotf(a - d, c - e));
	}
	if (say)
		printf("(places in metres: %.3f m off at most)\n", (double)worst);
	CHECK(worst < 0.2f);
	float sx, sy;
	bool behind;
	CHECK(!deep_spot(-392010000, 1755600000, &sx, &sy) && !deep_glass(-392010000, 1755600000, &sx, &sy, &behind));
	// waypoints and a station near you
	P4.map_show |= MAPS_WAYPOINTS | MAPS_STATIONS;
	deep_wpt("REEF", -1700, -700);
	deep_wpt("SNAPPER", -2900, -600);
	deep_wpt("HOLE", -2500, -1500);
	sea3d_from(-1450, -1500, &la, &lo);
	snprintf(info, sizeof(info), "!%02d%05.2fS/%03d%05.2fE-On the water", (int)-la, (-la - (int)-la) * 60, (int)lo, (lo - (int)lo) * 60);
	heard("ZL2TDK-7", info, -96, TL_L_FSK38K);
	deep_from(-1700, -1150, 3400, 0.35f, 0.9f);
	CHECK(inked(RGB(20, 40, 160)) > 300 && inked(RGB(214, 104, 0)) > 200);
	shot("cf_deep_marks");
	// one is tapped: its card says how deep it is there, and it comes closer
	CHECK(deep_tap(-1700, -700) && ui_find(D_NEARER, 0, &x, &y) && ui_find(D_GO, 0, &x, &y) && !ui_find(D_MSG, 0, &x, &y));
	sea3d_depth(-1700, -700, b, sizeof(b));
	CHECK(strstr(b, "deep") || strstr(b, "above"));
	CHECK(deep_rests(9000));
	shot("cg_deep_waypoint");
	const float dist = sea3d_where()->dist;
	press(D_NEARER, 0);
	CHECK(deep_rests(9000) && sea3d_where()->dist < dist * 0.5f && hypotf(sea3d_where()->x + 1700, sea3d_where()->y + 700) < 12);
	CHECK(ui_find(D_NEARER, 0, &x, &y));
	shot("ch_deep_closer");
	// it is gone to: how far and which way is along the top, a line goes there, and the map is on you again
	press(D_GO, 0);
	run(1200);
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_WPT && !strcmp(v.target.name, "REEF") && ui_find(D_GUIDE, 0, &x, &y) && !ui_find(D_NEARER, 0, &x, &y));
	CHECK(sea3d_follows() && deep_rests(12000));
	deep_from(-2050, -850, 2300, 0.35f, 0.9f);
	const int way_ = inked(RGB(255, 96, 230));
	CHECK(way_ > 100);
	shot("ci_deep_way");
	navigate_stop();
	run(1500);
	CHECK(!ui_find(D_GUIDE, 0, &x, &y) && inked(RGB(255, 96, 230)) < 20);
	// the station: its card has a message for it. Another tap, on the sea floor, closes that and says how deep it is there
	CHECK(deep_tap(-1450, -1500) && ui_find(D_MSG, 0, &x, &y));
	shot("cj_deep_station");
	press(D_CLOSE, 0);
	run(300);
	CHECK(!ui_find(D_MSG, 0, &x, &y));
	// one that a DM-32UV hears: where it has been too, while it is picked
	dm_heard_clear();
	for (int k = 0; k < 4; k++)
		deep_heard("ZL3DEF-7", -2900 + 180.0f * (float)k, -1700 + 60.0f * (float)k);
	CHECK(dm_heard_count(NULL) == 1 && deep_tap(-2360, -1520) && ui_find(D_MSG, 0, &x, &y) && ui_find(D_MORE, 0, &x, &y));
	CHECK(inked(RGB(70, 210, 120)) > 60);
	shot("cj_deep_heard");
	dm_heard_clear();
	run(1300);
	CHECK(!ui_find(D_MSG, 0, &x, &y));
	CHECK(deep_rests(9000) && deep_tap(-2050, -1500) && ui_find(8, 0, &x, &y) && ui_find(11, 0, &x, &y) && ui_find(12, 0, &x, &y));
	CHECK(deep_rests(9000));
	shot("ck_deep_spot");
	// a waypoint is made of that place
	const int many = wpts_named(NULL);
	press(12, 0);
	run(1500);
	CHECK(wpts_named(NULL) == many + 1 && !ui_find(12, 0, &x, &y));
	// ... and it is gone to
	CHECK(deep_rests(9000) && deep_tap(-2350, -1700) && ui_find(11, 0, &x, &y));
	press(11, 0);
	run(1500);
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_POINT && !strcmp(v.target.name, "MAP") && sea3d_follows());
	navigate_stop();
	run(1200);
	// one that is picked from its list opens here, for this is the map that was chosen; and one that isn't on it on the flat one
	CHECK(wpts_named("SNAPPER") == 1);
	sea3d_follow(true);
	run(500);
	press(O_TAB, 0);
	run(300);
	scr_map_wpt(wn_w.number);
	run(300);
	CHECK(deep_rests(12000) && !strcmp(map_layer_name(), "Sea floor in 3D") && ui_find(D_NEARER, 0, &x, &y));
	CHECK(hypotf(sea3d_where()->x + 2900, sea3d_where()->y + 600) < 20 && sea3d_where()->dist < 1000);
	shot("cl_deep_from_list");
	// ... and so it does when the map has to be opened first, with a fix that it would go to
	CHECK(wpts_named("REEF") == 1);
	press(O_TAB, 0);
	run(200);
	sea3d_follow(true);
	deep_close();
	run(300);
	CHECK(deep_state() == DEEP_OFF);
	scr_map_wpt(wn_w.number);
	run(300);
	CHECK(deep_rests(12000) && ui_find(D_NEARER, 0, &x, &y) && hypotf(sea3d_where()->x + 1700, sea3d_where()->y + 700) < 20 && !sea3d_follows());
	scr_map_wpt(1);
	run(500);
	CHECK(strcmp(map_layer_name(), "Sea floor in 3D") && ui_find(D_MORE - IN3D_, 0, &x, &y));
	// (one made a moment ago has its card too)
	press(O_TAB, 0);
	run(300);
	CHECK(navigate_mark_at(-392000000, 1755650000, "NEW"));
	for (int t = 0; t < 3000 && !wpts_named("NEW"); t += 24)
		run(24);
	CHECK(wpts_named("NEW") == 1);
	scr_map_wpt(wn_w.number);
	run(300);
	CHECK(ui_find(D_MORE - IN3D_, 0, &x, &y));
	press(M_DEEP_, -1);
	CHECK(deep_rests(9000));
	sea3d_from(-2100, -1000, &la, &lo);
	scr_map_spot(la7(la), la7(lo), "DM-32");
	run(300);
	CHECK(deep_rests(12000) && !strcmp(map_layer_name(), "Sea floor in 3D") && ui_find(8, 0, &x, &y) && ui_find(12, 0, &x, &y));
	shot("cm_deep_named_spot");
	press(7, 0);
	run(300);
	// its menu: what there is to go to, what is on it, how it is drawn; and the ground twice as tall as before, or as tall as it is
	deep_from(-1200, 300, 5200, 0.35f, 1.1f);
	press(1, -1);
	CHECK(ui_find(10002, 7, &x, &y) && !ui_find(10002, 8, &x, &y));
	shot("cn_deep_menu");
	press(10002, 4);				// (the waypoints)
	run(300);
	CHECK(!(P4.map_show & MAPS_WAYPOINTS));
	press(1, -1);
	press(10002, 4);
	run(300);
	CHECK(P4.map_show & MAPS_WAYPOINTS);
	for (int k = 0; k < 2; k++) {
		press(1, -1);
		press(10002, 7);
		run(200);
		CHECK(ui_find(10002, 8, &x, &y) && !ui_find(10002, 9, &x, &y));
		if (!k)
			shot("co_deep_how");
		press(10002, 7);
		run(200);
		CHECK(ui_find(10002, 4, &x, &y) && !ui_find(10002, 5, &x, &y));
		if (!k)
			shot("cp_deep_stretch");
		press(10002, k ? 2 : 4);
		CHECK(deep_rests(9000));
		if (!k) {
			CHECK(fabsf(sea3d_where()->z + 150) < 1 && (sea3d_prefs() >> 16 & 7) == 4);
			shot("cq_deep_tall");
		}
	}
	CHECK(fabsf(sea3d_where()->z + 60) < 1 && !(sea3d_prefs() >> 16 & 7));
	// how high the sea is, from the tides the P4 works out itself: at one of their places that place's own
	{
		const int slipper = tide_find("Slipper Island");
		tide_turn_t t[4];
		float h;
		bool up;
		const uint32_t now = app_time();
		const int n = tide_turns(slipper, now - 8 * 3600, now + 8 * 3600, t, 4);
		int i = 0;
		while (i + 2 < n && t[i + 1].t <= now)
			i++;
		CHECK(n > 1 && t[i].t <= now && t[i + 1].t > now);
		sea3d_spot(tide_place(slipper)->lat / 1e7, tide_place(slipper)->lon / 1e7, &sx, &sy);
		CHECK(s3_radio.sea(sx, sy, &h, &up) && fabsf(h - tide_between(&t[i], &t[i + 1], now)) < 0.02f && up == t[i + 1].high);
	}
	P4.map_show = shown;
	sea3d_follow(false);
	sea3d_cam(&was);
	CHECK(deep_rests(9000));
}
static void test_deep(void)
{
	static uint16_t was[LCD_W * LCD_H];
	const char *real = getenv("DEEP");	// (a card with the whole map, to look at)
	const char *root = real ? real : "/tmp/p4-deep";
	const bool cal = P4.calibrated;
	int x, y;
	CHECK(real || deep_card(root) > 300);
	// without such a map on the card the sheet says where it goes, and Tropo complete has no such row at all
	to_apps();
	ui_app(&app_maps);
	run(100);
	press(O_TAB, 1);
	CHECK(ui_top() == &scr_map && !deep_there());
	map_layers_menu();
	run(100);
	CHECK(ui_find(10002, 3, &x, &y) || ui_find(10002, 4, &x, &y));
	shot("c0_deep_not_there");
	ui_sheet_close();
	deep_look(root);
	CHECK(deep_there());
	ui_app(ui_app_complete());
	run(100);
	map_layers_menu();
	run(100);
	shot("c1_complete_layers");
	ui_sheet_close();
	// it is picked: it opens, reads what is in view, and comes to rest
	double la, lo;
	sea3d_from(-2300, -900, &la, &lo);
	fix(la, lo, t_now(), 3, 0);
	run(1500);
	to_apps();
	ui_app(&app_maps);
	run(100);
	press(O_TAB, 1);
	run(200);
	CHECK(!strcmp(map_layer_name(), "Topo map") || !strcmp(map_layer_name(), "Aerial photos") || !strncmp(map_layer_name(), "Sea floor", 9));
	map_layers_menu();
	run(100);
	shot("c2_layers");
	int row = 0;
	while (row < 12 && ui_find(10002, row, &x, &y) && deep_state() == DEEP_OFF && strcmp(map_layer_name(), "Sea floor in 3D")) {	// (its row: the last of the maps)
		if (row == 3 + (tiles_dark_has() ? 1 : 0))
			tap(x, y);
		row++;
	}
	CHECK(!strcmp(map_layer_name(), "Sea floor in 3D"));
	CHECK(deep_rests(9000));
	CHECK(sea3d_has_me() && sea3d_follows());
	shot("c3_deep_me");
	// how deep it is, from the finest square there is of the place, and which survey says so
	float h = 0;
	int kind = 0;
	for (int k = 0; k < 4 && !real; k++) {
		static const float at[4][2] = { { 1000, -2000 }, { -3000, 500 }, { 1500, 900 }, { 30, -40 } };
		// asked for as the page asks, again and again: while the square under you is on its way, as once a second, the first time does nothing
		for (int again = 0; again < 4; again++) {
			s3_radio.ground(at[k][0], at[k][1], &h, &kind);
			run(60);
		}
		CHECK(s3_radio.ground(at[k][0], at[k][1], &h, &kind));
		CHECK(fabsf(h - deep_card_ground(at[k][0], at[k][1])) < (k == 2 ? 0.4f : 0.12f) && kind == (k == 1 ? S3_GRID : k == 3 ? S3_LAND : S3_SHIP));
	}
	if (!real)
		CHECK(!s3_radio.ground(9000, 9000, &h, &kind));
	// a sounding of more than 50 m, and a top deeper than 60, are written only from right in
	if (!real) {
		const rl_cam_t from = *sea3d_where();
		for (int k = 0; k < 3; k++) {	// (the two tops there are for it: deep_card.c)
			const float way_ = k ? -0.75f : -0.35f, depth = k ? 61.1f : 60.9f;
			float r = 600;
			while (deep_card_ground(r * cosf(way_), r * sinf(way_)) > -depth)
				r += 0.5f;
			deep_from(r * cosf(way_), r * sinf(way_), k == 2 ? 900 : 3000, 0, 0.3f);
			CHECK(sea3d_shows(k ? "Deep Top" : "Low Top") == (k != 1));
		}
		deep_from(2900, -2900, 2600, 0, 0.3f);
		CHECK(!sea3d_labels);
		int numbers = 0;
		for (int k = 0; k < 9; k++) {
			deep_from(2900 + 500 * (float)(k % 3 - 1), -2900 + 500 * (float)(k / 3 - 1), 900, 0, 0.3f);
			numbers += sea3d_labels;
		}
		CHECK(numbers > 5);
		sea3d_cam(&from);
		sea3d_follow(true);
		CHECK(deep_rests(9000));
	}
	// a finger moves it, two turn it; it is drawn small meanwhile and whole when it rests
	memcpy(was, sim_glass(), sizeof(was));
	const rl_cam_t c0 = *sea3d_where();
	drag_at(270, 500, 330, 640, 300);
	CHECK(!sea3d_follows() && deep_rests(6000));
	const rl_cam_t c1 = *sea3d_where();
	CHECK(hypotf(c1.x - c0.x, c1.y - c0.y) > 20 && differ(was, sim_glass()) > 20000);
	pinch_at(270, 560, 150, 300, 300);
	CHECK(deep_rests(6000) && sea3d_where()->dist < c1.dist * 0.8f);
	if (d_way == D_LEFT)
		tap(660, 309);		// (clear of the card there, which has its cross where the other tap falls)
	else
		tap_at(300, 620);
	run(400);
	shot("c4_deep_depth");
	press(7, -1);			// its card, closed
	run(300);
	press(1, -1);			// what it shows
	CHECK(ui_sheet_up());
	shot("c5_deep_layers");
	ui_sheet_close();
	run(100);
	// the way back to a flat map is at the same place, as close; and from there to this one
	const rl_cam_t c2 = *sea3d_where();
	press(1, -1);
	press(10002, 0);
	CHECK(ui_sheet_up());
	shot("c6_deep_other");
	press(10002, 0);
	run(300);
	CHECK(deep_state() == DEEP_OFF && strcmp(map_layer_name(), "Sea floor in 3D"));
	shot("c7_flat_again");
	press(M_DEEP_, -1);
	CHECK(deep_rests(9000));
	const rl_cam_t c3 = *sea3d_where();
	CHECK(hypotf(c3.x - c2.x, c3.y - c2.y) < 0.02f * c2.dist && fabsf(c3.dist / c2.dist - 1) < 0.02f);
	// a waypoint from its page is shown on the flat map; picked again it is the 3D one
	scr_map_wpt(1);
	run(200);
	CHECK(strcmp(map_layer_name(), "Sea floor in 3D"));
	press(M_DEEP_, -1);
	CHECK(deep_rests(9000));
	// a day of a DM-32's track (dmdays.c) is shown on the flat map, all of it; and is on the 3D one from there, until it is taken off
	{
		dm_pt_t *p = malloc(80 * sizeof(*p));
		for (int i = 0; i < 80; i++) {
			double a, b;
			sea3d_from(-2600 + 10.0f * (float)i, -900 + 220 * sinf((float)i * 0.12f), &a, &b);
			p[i] = (dm_pt_t){ (int32_t)(a * 1e7), (int32_t)(b * 1e7), 851000000u + 10u * (uint32_t)i, 2, i == 0 || i == 40 };
		}
		sea3d_follow(true);
		CHECK(deep_rests(9000));
		sea3d_follow(false);
		run(200);
		const rl_cam_t from = *sea3d_where();
		const int trail = s3_trail;
		scr_map_day(p, 80, "The DM-32's track", "Sun 20 Dec");
		run(600);
		CHECK(!strcmp(map_layer_name(), "Sea floor in 3D") && deep_rests(9000) && s3_trail > trail + 200);
		CHECK(ui_find(D_DAY, 0, &x, &y) && ui_find(D_DAY_OFF, 0, &x, &y));
		shot("ce_deep_dm32_day");
		press(1, -1);
		press(10002, 0);
		press(10002, 0);
		run(600);
		press(17, -1);			// (its plate: all of it)
		run(600);
		whole();
		CHECK(strcmp(map_layer_name(), "Sea floor in 3D") && inked(RGB(255, 214, 40)) > 800);
		shot("cd_dm32_day_flat");
		press(M_DEEP_, -1);
		CHECK(deep_rests(9000) && ui_find(D_DAY_OFF, 0, &x, &y));
		press(D_DAY_OFF, 0);
		run(300);
		CHECK(!ui_find(D_DAY, 0, &x, &y));
		sea3d_follow(false);
		sea3d_cam(&from);
		CHECK(deep_rests(9000) && s3_trail <= trail + 50);
	}
	test_deep_marks();
	test_deep_keys();
	rest_deep();
	// held on its side it is drawn that way, and the other screens upright
	P4.calibrated = false;
	sim_pitch = 0;
	sim_roll = 90;
	run(900);
	CHECK(d_way != D_UP && deep_rests(6000));
	shot("c8_deep_side");
	ui_find(O_TAB, 0, &x, &y);
	sim_roll = 0;
	sim_pitch = 70;
	run(900);
	CHECK((d_way == D_UP || P4.turns == TURNS_SIDE) && deep_rests(6000));
	// under way: it goes along
	sea3d_follow(false);
	run(200);
	const rl_cam_t c4 = (press(4, -1), run(3000), *sea3d_where());
	CHECK(sea3d_follows());
	for (int s = 0; s < 12; s++) {
		sea3d_from(-2300, -900 + 6.2f * (float)s, &la, &lo);
		fix(la, lo, t_now(), 3, 12);
		run(1000);
	}
	const rl_cam_t c5 = *sea3d_where();
	CHECK(c5.y - c4.y > 40 && c5.y - c4.y < 110);
	shot("c9_deep_going");
	// there isn't the memory: it says so, and with it there the next try opens it
	sim_room = 4u << 20;
	press(1, -1);
	press(10002, 0);
	press(10002, 0);
	run(200);
	press(M_DEEP_, -1);
	run(300);
	CHECK(deep_state() == DEEP_FAILED && strstr(deep_why(), "memory"));
	shot("ca_deep_no_memory");
	sim_room = 24u << 20;
	press(1, -1);
	CHECK(ui_sheet_up());
	press(10002, 0);
	run(200);
	press(M_DEEP_, -1);
	CHECK(deep_rests(9000));
	// the card comes out and another without the map goes in; and the first again
	deep_look(NULL);
	run(300);
	CHECK(deep_state() == DEEP_FAILED);
	deep_look(root);
	CHECK(deep_rests(9000));
	// it is left: its memory is given back, at once in another app and after a while in its own
	press(O_TAB, 0);
	run(5000);
	CHECK(deep_state() == DEEP_ON);
	to_apps();
	run(4000);
	CHECK(deep_state() == DEEP_OFF);
	ui_app(&app_maps);
	run(100);
	press(O_TAB, 1);
	CHECK(deep_rests(9000));
	// the browser wants the memory that it has: as that is opened this is closed, and the browser begins only then
	{
		web_view_t w = { 0 };
		bool both = false;
		ui_app(&app_web);
		for (int i = 0; i < 300 && w.state != WT_UP; i++) {
			run(20);
			webtask_view(&w);
			both |= w.state == WT_UP && deep_state() != DEEP_OFF;
		}
		CHECK(w.state == WT_UP && !both);
		ui_app(&app_maps);
		run(100);
		press(O_TAB, 1);
		CHECK(deep_rests(9000));
	}
	press(1, -1);
	press(10002, 0);
	press(10002, 0);
	run(200);
	deep_look(NULL);
	P4.calibrated = cal;
	sky.there = false;
	run(1500);
	to_apps();
}

// The DM-32UV on the USB socket
static bool glass_has(uint16_t c, int y0, int y1)	// between these two rows; anywhere on it when it is held sideways
{
	const uint16_t *fb = sim_glass();
	y0 = d_way == D_UP ? y0 : 0;
	y1 = d_way == D_UP ? y1 : LCD_H;
	for (int i = y0 * LCD_W; i < y1 * LCD_W; i++)
		if (fb[i] == c)
			return true;
	return false;
}

// The DM-32's app: pictures both ways, and voice
static void test_dm32_air(void)
{
	static uint8_t rgb[320 * 256 * 3];
	int x, y;
	photo_id_t id;
	dm_tv_t t;
	dm_say_t w;
	// ---- the radio's screen has to be open ----
	press(O_TAB, 2);
	run(1500);
	dm32_tv(&t);
	CHECK(ui_top() == &dm_pics && t.state == DMT_CLOSED);
	shot("m0_dm32_pictures_closed");
	FK.tv_open = true;
	run(2500);
	dm32_tv(&t);
	CHECK(t.state == DMT_OPEN);
	shot("m1_dm32_pictures_listening");
	// ---- one comes ----
	source(1, 320, 240, rgb);
	const int had = photo_heards(NULL), all = photo_count();
	on_air(TV_R36, rgb, 240);
	run(24000);
	dm32_tv(&t);
	CHECK(t.coming && t.rx_mode == TV_R36 && t.rx_line > 100 && t.rx_line < 180);
	shot("m2_dm32_picture_coming");
	run(18000);
	dm32_tv(&t);
	CHECK(!t.coming && photo_heards(&id) == had + 1 && photo_count() == all + 1 && dm_pics_new() == 0);
	CHECK(id.came && strstr(id.name, "-sstv-robot36.jpg"));
	run(400);
	shot("m3_dm32_picture_heard");
	press(3, -1);
	run(600);
	CHECK(ui_depth() == 2 && !strncmp(ui_top()->title, "Photo ", 6));
	photo_t p;
	CHECK(photo_get(photo_find(&id), &p) && p.ok && p.i.w == 320 && p.i.h == 240 && !strcmp(p.i.who, "SSTV"));
	shot("m4_dm32_picture_open");
	press(O_BACK, -1);
	// ---- another while something else is up: said over that, counted on the tab, opened from there ----
	press(O_TAB, 0);
	on_air(TV_R36, rgb, 240);
	const int buzz = sim_buzzes;
	for (int i = 0; i < 40 && !ui_toast_text()[0]; i++)
		run(100);
	CHECK(strstr(ui_toast_text(), "hears a picture"));
	shot("m5_dm32_picture_begins");
	run(38000);
	CHECK(photo_heards(NULL) == had + 2 && dm_pics_new() == 1 && sim_buzzes == buzz + 1);
	shot("m6_dm32_picture_came");
	press(O_BANNER, -1);
	run(500);
	CHECK(ui_depth() == 2 && !strncmp(ui_top()->title, "Photo ", 6) && dm_pics_new() == 0);
	press(O_BACK, -1);
	// ---- what the radio itself sends isn't kept as heard ----
	FK.tv_air_sent = true;
	on_air(TV_R36, rgb, 240);
	run(42000);
	CHECK(photo_heards(NULL) == had + 2);
	FK.tv_air_sent = false;

	// ---- a photo is sent: chosen, its mode changed, and followed to its end ----
	press(O_TAB, 2);
	run(300);
	press(1, -1);
	run(600);
	CHECK(ui_depth() == 2);
	shot("m7_dm32_choose_photo");
	press(1, 2);
	run(900);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Slow scan TV by DM-32"));
	shot("m8_dm32_send_picture");
	press(1, -1);
	CHECK(ui_sheet_up());
	shot("m9_dm32_modes");
	press(10002, TV_PD50);
	run(900);
	press(2, -1);
	run(1000);
	dm32_tv(&t);
	CHECK(dmx_going(t.tx) && FK.tv_mode == TV_PD50 && !strcmp(FK.tv_call, "ZL1TST-7"));
	run(20000);
	dm32_tv(&t);
	CHECK(t.tx == DMX_SENDING && t.tx_line > 60);
	shot("n0_dm32_sending_picture");
	press(O_BACK, -1);		// left while it goes: it goes on, and there is a way back to it
	press(O_BACK, -1);
	run(300);
	CHECK(ui_top() == &dm_pics && ui_find(4, -1, &x, &y));
	shot("n1_dm32_pictures_sending");
	press(4, -1);
	run(900);
	CHECK(ui_depth() == 2);
	for (int i = 0; i < 100 && (dm32_tv(&t), dmx_going(t.tx)); i++)
		run(500);
	CHECK(t.tx == DMX_SENT && FK.tv_tx == 3 && FK.tv_grey == 0);
	run(600);
	shot("n2_dm32_picture_sent");
	press(2, -1);			// again; and stopped
	run(9000);
	press(3, -1);
	run(900);
	dm32_tv(&t);
	CHECK(t.tx == DMX_STOPPED && FK.tv_tx == 4);
	shot("n3_dm32_picture_stopped");
	press(O_BACK, -1);
	// a test picture, without a photo: each of them, in a small mode and in the biggest; and one goes out
	for (int k = 0; k < 4; k++) {
		static const int in[4] = { TV_M1, TV_PD50, TV_R36, TV_PD120 };
		char name[40];
		run(300);
		reach(5, -1);
		run(300);
		if (!k)
			shot("n3a_dm32_test_pictures");
		press(O_SHEET, k);
		run(400);
		CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Slow scan TV by DM-32"));
		press(1, -1);
		run(300);
		if (k == 3)			// (the sharpest are at the end of that list)
			drag_at(270, 1000, 270, 500, 200);
		run(500);
		press(O_SHEET, in[k]);
		run(600);
		snprintf(name, sizeof(name), "n3%c_dm32_test_picture", 'b' + k);
		shot(name);
		if (k == 1) {
			press(2, -1);
			run(12000);
			dm32_tv(&t);
			CHECK(t.tx == DMX_SENDING && FK.tv_mode == TV_PD50 && t.tx_line > 0);
			press(3, -1);
			run(900);
		}
		press(O_BACK, -1);
	}
	// from a photo's own page: which radio is to send it is asked
	photo_get(1, &p);
	scr_photo_open(&p.id);
	run(300);
	press(2, -1);
	CHECK(ui_sheet_up());
	shot("n4_photo_sstv_by");
	press(10002, 1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Slow scan TV by DM-32"));
	press(O_BACK, -1);
	press(O_BACK, -1);
	FK.tv_open = false;
	run(2500);

	// ---- voice: held, said, let go of ----
	press(O_TAB, 4);
	press(5, -1);
	run(500);
	dm32_say(&w);
	CHECK(ui_depth() == 2 && w.known && w.can && !strcmp(w.call, "ZL1TST"));
	shot("n5_dm32_voice");
	static int16_t mic[2 * 16000 * 8];
	babble(mic, 16000 * 8, 16000, 2);
	sim_mic = mic;
	sim_mic_pairs = 16000 * 8;
	CHECK(ui_find(1, -1, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(30);
	voice_status_t st;
	for (int i = 0; i < 400; i++) {
		voice_step();
		voice_status(&st);
		if (st.rec_ms >= 5000)
			break;
	}
	run(120);
	CHECK(st.state == VS_REC);
	shot("n6_dm32_voice_talking");
	finger(0, false, (float)x, (float)y, 0);
	run(30);
	while (voice_step()) {}
	run(3000);
	dm32_say(&w);
	CHECK(w.tx == DMX_SENDING && w.total_s >= 4 && w.total_s <= 5 && FK.say_total > 3000u * 4u);
	shot("n7_dm32_voice_on_air");
	run(9000);
	dm32_say(&w);
	CHECK(w.tx == DMX_SENT && FK.say_state == 4 && FK.say_silent == 0);
	shot("n8_dm32_voice_sent");
	// ... by the key with the microphone, and stopped by a press while it goes
	sim_mic_pairs = 16000 * 8;
	sim_kb_on(true);
	run(200);
	sim_kb_key(65, true);
	run(30);
	for (int i = 0; i < 400; i++) {
		voice_step();
		voice_status(&st);
		if (st.rec_ms >= 3000)
			break;
	}
	sim_kb_key(65, false);
	run(30);
	while (voice_step()) {}
	run(2000);
	dm32_say(&w);
	CHECK(w.tx == DMX_SENDING);
	sim_kb_key(65, true);
	run(30);
	sim_kb_key(65, false);
	run(900);
	dm32_say(&w);
	CHECK(w.tx == DMX_STOPPED && FK.say_state == 5);
	sim_kb_on(false);
	run(2700);
	shot("n9_dm32_voice_stopped");
	// a channel with a short time-out: only that much is recorded, and it goes by itself when that is full
	FK.say_out_s = 12;
	run(4000);
	sim_mic_pairs = 16000 * 8;
	CHECK(ui_find(1, -1, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(30);
	for (int i = 0; i < 900; i++) {
		voice_step();
		voice_status(&st);
		if (st.state != VS_REC)
			break;
	}
	CHECK(st.max_ms == 6000);
	while (voice_step()) {}
	run(2000);
	dm32_say(&w);
	CHECK(w.tx == DMX_SENDING && w.total_s <= 6);
	shot("n9a_dm32_voice_time_out");
	finger(0, false, (float)x, (float)y, 0);
	run(12000);
	dm32_say(&w);
	CHECK(w.tx == DMX_SENT);
	FK.say_out_s = 8;
	run(4000);
	press(1, -1);
	CHECK(strstr(ui_toast_text(), "too short"));
	run(2700);
	FK.say_out_s = 0;
	// a channel it can't go out on: said before anybody talks
	FK.say_can = 7;
	run(4000);
	shot("o0_dm32_voice_not_fm");
	press(1, -1);
	CHECK(strstr(ui_toast_text(), "FM"));
	FK.say_can = 0;
	run(4000);
	// left in the middle of a word: that isn't sent
	const int number = FK.say_number;
	sim_mic_pairs = 16000 * 8;
	ui_find(1, -1, &x, &y);
	finger(0, true, (float)x, (float)y, 0);
	run(30);
	for (int i = 0; i < 60; i++)
		voice_step();
	int tx, ty;
	CHECK(ui_find(O_TAB, 0, &tx, &ty));
	finger(1, true, (float)tx, (float)ty, 0);	// (by another finger)
	finger(1, false, (float)tx, (float)ty, 60);
	run(110);
	CHECK(ui_depth() == 1 && ui_tab_now() == 0);
	finger(0, false, (float)x, (float)y, 0);
	while (voice_step()) {}
	run(2000);
	CHECK(FK.say_number == number);
	sim_mic = NULL;
	sim_mic_pairs = 0;
	FK.tv_air = NULL;
}

static bool kept(const char *name)	// it is on the card
{
	char b[200];
	snprintf(b, sizeof(b), "%s/%s", hw_sd_root(), name);
	return !access(b, F_OK);
}

// Its track by the day: copied, looked at, put on the map, written to a file, deleted
static void test_dm32_days(void)
{
	int x, y, n;
	trk_day_t d;
	press(O_TAB, 3);
	run(1500);
	shot("p0_dm32_gps_days");
	reach(5, -1);
	run(4000);
	CHECK(ui_depth() == 2 && trk_state() == TRKS_OPEN && trk_days() == 2 && kept("dm32/303132333435363738393a3b/20261227.trk"));
	shot("p1_dm32_days");
	// a day of it: its drawing, how far and how high; the one before it and back; on the map
	CHECK(trk_day(0, &d));
	press(1, (int)d.day);
	run(700);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Sun 27 December") && d.n == 534);
	shot("p2_dm32_day");
	reach(3, -1);
	run(700);
	CHECK(!strcmp(ui_top()->title, "Sat 26 December"));
	shot("p3_dm32_day_before");
	reach(4, -1);
	run(700);
	CHECK(!strcmp(ui_top()->title, "Sun 27 December"));
	press(1, -1);
	run(900);
	CHECK(ui_top() == &scr_map && map_day(&n) && n == 534);
	whole();
	const uint16_t line = RGB(255, 214, 40);
	CHECK(inked(line) > 1500 && ui_find(17, -1, &x, &y) && ui_find(18, -1, &x, &y));
	shot("p4_dm32_day_on_map");
	press(3, -1);			// (moved out, and all of it again at a tap on its name)
	run(600);
	press(17, -1);
	run(900);
	whole();
	CHECK(inked(line) > 1500);
	press(18, -1);			// off the map
	run(600);
	whole();
	CHECK(!map_day(&n) && inked(line) == 0 && !ui_find(17, -1, &x, &y));
	press(15, -1);
	CHECK(ui_depth() == 3);
	// ... as a file
	press(2, -1);
	for (int i = 0; i < 20 && !ui_toast_text()[0]; i++)
		run(100);
	CHECK(strstr(ui_toast_text(), "dm32-2026-12-27.gpx is in inbox/") && kept("inbox/dm32-2026-12-27.gpx"));
	shot("p5_dm32_day_gpx");
	run(2700);
	press(O_BACK, -1);
	// more comes while the page is up: a long walk, another day
	fake_walk(FK.time + 100000, FK.lat, FK.lon, 3000);
	for (int i = 0; i < 200; i++) {
		dm_trk_t t;
		run(100);
		dm32_trk(&t);
		if (t.copying && t.left < 2300 && t.left > 1200)
			break;
	}
	shot("p6_dm32_days_copying");
	run(12000);
	CHECK(trk_days() >= 3);
	// some of them deleted together: picked, asked, gone from here, then from the radio
	const int had = trk_days();
	press(UI_ACT0, -1);
	run(200);
	CHECK(!strncmp(ui_top()->title, "Pick days", 9));
	trk_day(0, &d);
	press(1, (int)d.day);
	trk_day(1, &d);
	press(1, (int)d.day);
	shot("p7_dm32_days_picked");
	press(3, -1);
	CHECK(ui_sheet_up());
	shot("p8_dm32_days_delete");
	press(O_YES, -1);
	run(900);
	CHECK(trk_days() == had - 2 && trk_undeleted() == 2);
	shot("p9_dm32_days_deleted");
	run(9000);
	CHECK(trk_undeleted() == 0 && FK.forgot == 1);
	// picking left without deleting any: by Cancel, by Back
	press(UI_ACT0, -1);
	press(4, -1);
	CHECK(!strncmp(ui_top()->title, "Its track", 9));
	press(UI_ACT0, -1);
	press(O_BACK, -1);
	CHECK(ui_depth() == 2 && !strncmp(ui_top()->title, "Its track", 9));
	// one from its own page, with a radio whose firmware can't
	char *f = strstr(FK.features, "NAV_FORGET,");
	memmove(f, f + 11, strlen(f + 11) + 1);
	sim_usb = USB_NONE;
	run(1500);
	shot("q6_dm32_days_radio_away");
	sim_usb = USB_SERIAL;
	run(9000);
	trk_day(0, &d);
	press(1, (int)d.day);
	run(500);
	press(UI_ACT0, -1);
	CHECK(ui_sheet_up());
	press(O_YES, -1);
	run(3000);
	CHECK(ui_depth() == 2 && trk_find(d.day) < 0 && trk_undeleted() == 1);
	shot("q7_dm32_days_cant");
	press(O_BACK, -1);
	fake_track_clear();
}

// ---- Satellites: made up, on orbits like theirs, so that each passes when it is wanted to ----------------------------
static void two_lines(char l1[80], char l2[80], uint32_t norad, double day, double incl, double node, double ma, double motion)
{
	snprintf(l1, 80, "1 %05uU 98067A   26%012.8f  .00001000  00000-0  10000-3 0  999", (unsigned)norad, day);
	snprintf(l2, 80, "2 %05u %8.4f %8.4f 0005000   0.0000 %8.4f %11.8f12345", (unsigned)norad, incl, node, ma, motion);
	for (int k = 0; k < 2; k++) {
		char *l = k ? l2 : l1;
		int sum = 0;
		for (int i = 0; i < 68; i++)
			sum += l[i] >= '0' && l[i] <= '9' ? l[i] - '0' : l[i] == '-';
		l[68] = (char)('0' + sum % 10);
		l[69] = 0;
	}
}

// ... one that is this high at its top, so many seconds from now
static void passing(char l1[80], char l2[80], uint32_t norad, double incl, double motion, double in_s, float high)
{
	const double day = floor((sats_now() - 1767225600.0) / 86400.0) + 0.5, t = sats_now() + in_s;	// (elements of the noon before)
	sat_place_t at;
	double best = 1e9, node = 0, ma = 0;
	sat_place(&at, FK.lat / 1e7, FK.lon / 1e7, 300);
	for (double step = 4, n0 = 0, m0 = 0, wide = 360; step > 0.01; n0 = node - step, m0 = ma - step, wide = 2 * step, step /= 4)
		for (double n = n0; n < n0 + wide; n += step)
			for (double m = m0; m < m0 + wide; m += step) {
				sat_rec_t r;
				sat_look_t l;
				two_lines(l1, l2, norad, day, incl, fmod(n + 720, 360), fmod(m + 720, 360), motion);
				if (!sat_read(l1, l2, &r) || !sat_look(&r, &at, t, &l))
					continue;
				const double off = fabs((double)(l.el - high)) + 20 * fabs((double)l.rate);
				if (off < best)
					best = off, node = n, ma = m;
			}
	two_lines(l1, l2, norad, day, incl, fmod(node + 720, 360), fmod(ma + 720, 360), motion);
}

static void clock_on(int s)		// later, for everybody
{
	gps_says(true, sky.lat, sky.lon, t_now() + s, sky.alt, sky.knots);
	gps_poll();
	navigate_poll(hw_ms());
	FK.time = app_time();
	run(2500);
}

static void sats_ready(void)		// the passes that are looked at have been worked out
{
	for (int i = 0; i < 100 && (i < 3 || sats_waiting()); i++)
		run(100);
	run(1200);
}

static void go_to_sat(int sat)		// its page, from the list, wherever it is in that
{
	ui_scroll_to(0);
	run(300);
	reach(10, sat);
	run(300);
}

static void test_dm32_sats(void)
{
	static char t[20000], l1[80], l2[80];
	int x, y, n = 0;
	dm_sats_t q;
	sat_pass_t p;
	const uint32_t was_time = FK.time;
	const uint8_t was_night = S.night;
	press(O_TAB, 4);
	run(200);
	shot("r0_dm32_more");
	// none yet: what they are for is said, and how to put them in
	press(6, -1);
	run(1500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Satellites") && ui_find(15, -1, &x, &y));
	shot("r1_dm32_sats_none");
	press(15, -1);
	run(300);
	shot("r2_dm32_elements_none");
	press(O_BACK, -1);
	// a file of them on the card, as AMSAT's comes: read at once when it is asked for
	static const struct { const char *name; uint32_t norad; double incl, motion, in_s; float high; } o[] = {
		{ "SO-50", 27607, 64.55, 14.76, 900, 52 }, { "ISS", 25544, 51.64, 15.5, 5200, 71 }, { "AO-91", 43017, 97.7, 14.8, 9000, 33 },
		{ "AO-123", 61781, 97.4, 15.2, 12800, 84 }, { "PO-101", 43678, 97.9, 14.9, 20000, 24 }, { "RS95S", 67291, 97.5, 15.1, 26000, 61 },
		{ "CAS-3H", 40908, 97.5, 15.1, 31000, 47 }, { "TEVEL2-1", 63217, 97.4, 15.2, 34000, 40 }, { "RS-44", 44909, 82.5, 12.8, 15000, 66 },
		{ "FO-29", 24278, 98.6, 13.53, 22000, 44 }, { "AO-07", 7530, 101.99, 12.536, 28000, 37 }, { "JO-97", 43803, 97.6, 15.0, 36000, 55 },
		{ "SONATE-2", 59112, 97.5, 15.1, 40000, 29 }, { "XW-4", 54816, 42.0, 15.6, 8000, 45 },
	};
	n += sprintf(t, "SB KEPS @ AMSAT $ORB26354.N\r\n2Line Orbital Elements 26354.AMSAT\r\n\r\n");
	for (size_t i = 0; i < sizeof(o) / sizeof(o[0]); i++) {
		passing(l1, l2, o[i].norad, o[i].incl, o[i].motion, o[i].in_s, o[i].high);
		n += sprintf(t + n, "%s\r\n%s\r\n%s\r\n", o[i].name, l1, l2);
	}
	two_lines(l1, l2, 40931, floor((sats_now() - 1767225600.0) / 86400.0), 6.0, 100, 100, 14.77);
	n += sprintf(t + n, "IO-86\r\n%s\r\n%s\r\n", l1, l2);
	two_lines(l1, l2, 43700, floor((sats_now() - 1767225600.0) / 86400.0), 0.02, 100, 100, 1.0027);
	n += sprintf(t + n, "QO-100\r\n%s\r\n%s\r\n/EX\r\n", l1, l2);
	char path[200];
	snprintf(path, sizeof(path), "%s/sat", hw_sd_root());
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%s/sat/daily-bulletin.txt", hw_sd_root());
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(t, 1, (size_t)n, f) == (size_t)n);
	fclose(f);
	press(15, -1);
	run(600);
	sats_state_t st;
	sats_state(&st);
	CHECK(st.sets == 16 && st.card == SATS_CARD_READ && st.fed.changed == 16);
	shot("r3_dm32_elements");
	reach(3, -1);
	CHECK(ui_sheet_up());
	shot("r4_dm32_lowest_pass");
	press(O_SHEET, 2);
	press(O_BACK, -1);
	sats_ready();
	CHECK(sats_next(sats_of(27607), &p) == SN_PASS && fabs(p.tca - sats_now() - 900) < 60 && fabsf(p.top - 52) < 10);
	shot("r5_dm32_sats");
	CHECK(ui_find(10, sats_of(27607), &x, &y));
	int yi;
	CHECK(!ui_find(10, sats_of(25544), &x, &yi) || yi > y);		// (the first to come is the first in the list)
	for (int i = 0; i < 2; i++) {
		press(5 - 3 * i, -1);		// all of them; the linear ones
		sats_ready();
		shot(i ? "r7_dm32_sats_linear" : "r6_dm32_sats_all");
	}
	press(1, -1);
	sats_ready();
	// one of them: its pass across the sky, what it has on the air, what Doppler does, the passes of two days
	go_to_sat(sats_of(27607));
	sats_ready();
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "SO-50"));
	shot("r8_dm32_so50");
	drag_at(270, 1000, 270, 300, 500);
	run(1500);
	shot("r9_dm32_so50_2");
	drag_at(270, 1000, 270, 250, 500);
	run(1500);
	shot("ra_dm32_so50_3");
	reach(4, 2);				// another of its passes is shown
	run(400);
	shot("rb_dm32_so50_other_pass");
	// off the ten and on it again
	reach(3, 0);
	run(200);
	CHECK(strstr(ui_toast_text(), "off the radio's ten"));
	press(3, 0);
	run(200);
	CHECK(strstr(ui_toast_text(), "Added"));
	run(2700);
	// frequencies of your own for it, and back to the list's
	reach(5, -1);
	run(200);
	CHECK(ui_depth() == 4);
	shot("rc_dm32_own_frequencies");
	press(3, -1);
	run(200);
	press(1, 7);
	press(1, 4);
	press(2, -1);
	press(1, 4);
	shot("rd_dm32_own_tone");
	press(7, -1);
	run(200);
	press(1, -1);
	run(200);
	number_in("145.86");
	press(2, -1);
	run(200);
	number_in("436.8");
	shot("rdb_dm32_own_set");
	press(O_BACK, -1);
	press(O_BACK, -1);
	// the ten: none of them in the radio; loaded, all of them are
	press(12, -1);
	run(400);
	CHECK(ui_depth() == 3 && FK.nsat == 0);
	shot("re_dm32_ten");
	reach(1, -1);
	CHECK(ui_sheet_up());
	shot("rf_dm32_ten_load");
	press(O_YES, -1);
	dm32_sats(&q);
	CHECK(q.load == DMSL_GOING);
	shot("rg_dm32_ten_going");
	run(3000);
	dm32_sats(&q);
	CHECK(q.load == DMSL_DONE && FK.nsat == 7 && q.n == 7);
	int so = 0;
	while (so < FK.nsat - 1 && FK.sat[so].norad != 27607)
		so++;
	CHECK(FK.sat[so].tone == 744 && FK.sat[so].tx_hz == 145860000 && FK.sat[so].rx_hz == 436800000);
	drag_at(270, 400, 270, 900, 300);
	run(1000);
	shot("rh_dm32_ten_loaded");
	press(O_BACK, -1);
	// ... which is asked to have the list's again
	go_to_sat(sats_of(27607));
	run(1200);
	reach(5, -1);
	run(200);
	press(4, -1);
	run(200);
	press(O_BACK, -1);
	press(O_BACK, -1);
	press(12, -1);
	run(400);
	reach(1, -1);
	if (ui_sheet_up())
		press(O_YES, -1);
	run(3500);
	CHECK(FK.nsat == 7 && FK.sat[so].norad == 27607 && FK.sat[so].tone == 670 && FK.sat[so].tx_hz == 145850000 && FK.sat[so].rx_hz == 436795000);
	press(O_BACK, -1);
	// the radio is told to follow one, before it is up; and to stop
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	go_to_sat(sats_of(27607));
	run(1200);
	reach(1, -1);
	run(3000);
	dm32_sats(&q);
	CHECK(q.tracking && q.norad == 27607 && q.status == DMSAT_BELOW && FK.sat_on && FK.rx_hz == 436795000 && FK.tx_hz == 145850000);
	run(3000);
	shot("ri_dm32_following_below");
	clock_on(900);				// ... until it is at its top
	run(2500);
	dm32_sats(&q);
	CHECK(q.status == DMSAT_VISIBLE);
	for (int i = 0; i < 4; i++)
		drag_at(270, 400, 270, 1000, 200);
	run(1500);
	shot("rj_dm32_following_up");
	reach(2, -1);
	run(3000);
	dm32_sats(&q);
	CHECK(!q.tracking && q.ask == DMSA_STOPPED && FK.rx_hz == rx && FK.tx_hz == tx);
	press(O_BACK, -1);
	// by itself: asked first. The one that is up is gone to at once, and its owner's Stop is the end of that pass
	press(11, -1);
	CHECK(ui_sheet_up());
	shot("rk_dm32_by_itself");
	press(O_YES, -1);
	for (int i = 0; i < 80; i++) {
		run(100);
		dm32_sats(&q);
		if (q.tracking)
			break;
	}
	run(200);
	CHECK(q.tracking && q.norad == 27607 && q.ask_self && ui_find(O_BANNER, -1, &x, &y));
	shot("rl_dm32_by_itself_went");
	run(4000);
	shot("rm_dm32_sats_following");
	ui_scroll_to(0);
	run(200);
	press(14, -1);
	run(6000);
	dm32_sats(&q);
	CHECK(!q.tracking && FK.rx_hz == rx);
	shot("rn_dm32_pass_stopped");
	clock_on(700);				// it has set. The next is the space station's: gone to as it rises, and left as it sets
	run(3000);
	dm32_sats(&q);
	CHECK(!q.tracking);
	const int iss = sats_of(25544);
	CHECK(sats_next(iss, &p) == SN_PASS && p.aos > sats_now());
	press(O_APPS, 0);			// (from another app as well, with the port left on)
	run(500);
	press(1, 1);
	run(500);
	press(6, -1);
	run(200);
	press(O_APPS, 0);
	run(500);
	press(1, 0);
	run(500);
	CHECK(!dm32_app_up() && dm32_app_linked());
	clock_on((int)(p.aos - sats_now()) - 20);
	dm32_sats(&q);
	CHECK(!q.tracking);
	for (int i = 0; i < 80 && !q.tracking; i++) {	// (the clock, put by the radio's, which stands still here for each second, may go at half its pace)
		FK.time = app_time();
		run(1000);
		dm32_sats(&q);
	}
	run(600);				// (it says so in the turn after the one it began in)
	CHECK(q.tracking && q.norad == 25544 && sats_now() >= p.aos && sats_now() < p.aos + 20 && ui_find(O_BANNER, -1, &x, &y));
	shot("ro_dm32_iss_is_up");
	press(O_BANNER, -1);
	run(1500);
	CHECK(dm32_app_up() && !strcmp(ui_top()->title, "Satellites"));
	shot("rp_dm32_iss_from_banner");
	clock_on((int)(p.los - sats_now()) + 5);
	for (int i = 0; i < 30 && q.tracking; i++) {
		FK.time = app_time();
		run(1000);
		dm32_sats(&q);
	}
	CHECK(!q.tracking && FK.rx_hz == rx && FK.tx_hz == tx && sats_now() > p.los);
	// one that is picked on the radio itself shows here too, and Back on the radio ends it
	press(11, -1);				// (not by itself any more)
	run(300);
	FK.sat_ask = 2 + 1;
	FK.sat_ask_ms = FK.ms;
	run(6000);
	dm32_sats(&q);
	CHECK(q.tracking);
	fake_sat_back();
	run(6000);
	dm32_sats(&q);
	CHECK(!q.tracking);
	// it says no: why is there to read
	FK.sat_deaf = true;
	sats_ready();
	go_to_sat(sats_of(43017));
	run(1000);
	reach(1, -1);
	run(9000);
	shot("rq_dm32_not_followed");
	FK.sat_deaf = false;
	press(O_BACK, -1);
	// in red, for the night
	S.night = 1;
	d_theme(true);
	go_to_sat(sats_of(61781));
	sats_ready();
	shot("rr_dm32_ao123_night");
	S.night = was_night;
	d_theme(was_night);
	press(O_BACK, -1);
	// one that never comes this far south, one that stands still, one that isn't in the list
	ui_scroll_to(0);
	run(200);
	press(5, -1);
	sats_ready();
	for (int i = 0; i < 80 && (!ui_find(10, sats_of(54816), &x, &y) || y > ui_low() - 30); i++) {
		drag_at(270, 1000, 270, 300, 160);
		run(400);
	}
	run(1500);
	shot("rs_dm32_sats_all_end");
	press(10, sats_of(54816));
	run(1500);
	CHECK(!strcmp(ui_top()->title, "XW-4"));
	shot("rs_dm32_elements_only");
	press(O_BACK, -1);
	ui_scroll_to(0);
	run(200);
	press(1, -1);
	sats_ready();
	reach(10, sats_named("IO-86"));
	run(1500);
	shot("rt_dm32_no_pass");
	press(O_BACK, -1);
	press(O_BACK, -1);
	CHECK(ui_depth() == 1);
	press(O_TAB, 0);
	press(6, -1);				// the port as it was: off once the app is left
	press(O_TAB, 4);
	FK.time = was_time;
	FK.nsat = 0;
}

// ---- Packet radio: with a station at the other end that runs the same engine, over the made-up radio's channel ----------
static pk_t far_;
static pb_t far_box;
static struct { int n; uint8_t b[PK_FRAME_MAX]; } far_q[40];
static int far_n;
static bool far_send(void *c, const uint8_t *f, int n)
{
	(void)c;
	CHECK(far_n < 40);
	far_q[far_n].n = n;
	memcpy(far_q[far_n++].b, f, (size_t)n);
	return true;
}
static uint32_t far_ms(void *c) { (void)c; return sim_ms; }
static uint32_t far_rnd(void *c) { (void)c; return 7; }
static uint32_t far_utc(void *c) { (void)c; return app_time(); }
static void far_when(void *c, char *b, size_t n, uint32_t utc) { (void)c; (void)utc; snprintf(b, n, "21/12 09:40"); }
static void far_line(void *c, int kind, const char *peer, const char *t, int n, bool more, bool open) { (void)c; (void)kind; (void)peer; (void)t; (void)n; (void)more; (void)open; }
static void far_frame(void *c, bool ours, const pk_frame_t *f, const uint8_t *raw, int n) { (void)c; (void)ours; (void)f; (void)raw; (void)n; }
static void far_none(void *c, const pk_frame_t *f) { (void)c; (void)f; }
static void far_moved(void *c) { (void)c; }
static pm_t far_memo;			// ... which has voice memos as well
static int far_memos, far_lose;		// how many it has put together; and one of its frames is lost: the so manieth
static pm_heard_t far_got;
static void far_memo_heard(void *c, const pm_heard_t *h) { (void)c; far_memos++; far_got = *h; }
static void far_hears(const uint8_t *f, int n)
{
	pk_frame_t fr;
	if (!pk_decode(f, n, &fr) || !pk_is_ui(&fr) || !pm_is(fr.info, fr.len))
		pk_receive(&far_, f, n);
	else if (!far_lose || --far_lose)
		pm_receive(&far_memo, &fr);
}
static void both(int ms)		// the P4 and that station, for so long
{
	for (int t = 0; t < ms; t += 100) {
		run(100);
		fake_pkt_time();
		pk_tick(&far_);
		pm_tick(&far_memo);
		if (far_n && t % 400 == 0) {
			pm_gone(&far_memo, far_q[0].b, far_q[0].n, NULL);
			fake_pkt_hear(far_q[0].b, far_q[0].n);
			memmove(&far_q[0], &far_q[1], sizeof(far_q[0]) * (size_t)--far_n);
		}
	}
}
static void on_channel(const char *src, const char *dst, const char *via, const char *text)	// a packet somebody else sends
{
	pk_frame_t f = { .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = (const uint8_t *)text, .len = (uint16_t)strlen(text) };
	uint8_t b[PK_FRAME_MAX];
	char way[64];
	ax25_addr_parse(src, strlen(src), &f.src);
	ax25_addr_parse(dst, strlen(dst), &f.dst);
	snprintf(way, sizeof(way), "%.*s", (int)strcspn(via, "*"), via);
	CHECK(pk_path(way, f.digi, &f.ndigi));
	for (int i = 0; i < f.ndigi; i++)
		f.digi[i].h = strchr(via, '*') != NULL;
	fake_pkt_hear(b, pk_encode(&f, b, sizeof(b)));
	run(700);
}
static void placed(char out[120], const char *form, double north, double east)	// ... with where that is, so many km from the P4
{
	const double la = fabs(sky.lat) - north / 111.2, lo = sky.lon + east / (111.2 * cos(sky.lat * 0.01745));
	char a[16], b[16];
	snprintf(a, sizeof(a), "%02d%05.2fS", (int)la, (la - (int)la) * 60);
	snprintf(b, sizeof(b), "%03d%05.2fE", (int)lo, (lo - (int)lo) * 60);
	snprintf(out, 120, form, a, b);
}
static void press_key_done(void)	// the editor's last key
{
	int x, y;
	CHECK(ui_find_key('\n', &x, &y));
	tap(x, y);
}
static void type_line(const char *t)	// into the terminal
{
	press(1, -1);
	run(200);
	type(t);
	press_key_done();
	run(200);
}

static void test_dm32_packet(void)
{
	static const pk_io_t io = { .send = far_send, .ms = far_ms, .rnd = far_rnd, .utc = far_utc, .when = far_when, .line = far_line, .frame = far_frame,
				    .heard = far_none, .ui = far_none, .moved = far_moved };
	static const pm_io_t memos = { .send = far_send, .ms = far_ms, .heard = far_memo_heard, .moved = far_moved };
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	int x, y;
	pm_init(&far_memo, &memos, 77);
	pm_call(&far_memo, "ZL2BBS");
	pk_init(&far_, &io, &far_box);
	pk_call(&far_, "ZL2BBS");
	pk_power(&far_, true);
	FK.pkt_air = far_hears;
	press(O_TAB, 4);
	run(200);
	press(7, -1);
	run(1500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Packet radio") && !FK.pkt_on);
	shot("s0_dm32_packet_off");
	// on: on a repeater's channel it only hears; on one of its own it sends as well
	press(1, 0);
	run(2500);
	CHECK(FK.pkt_on);
	shot("s1_dm32_packet_repeater");
	FK.rx_hz = FK.tx_hz = 144650000;
	run(3500);
	shot("s2_dm32_packet_on");
	// the stations on it
	press(3, -1);
	run(500);
	shot("s3_dm32_heard_none");
	char t[8][120];
	placed(t[0], "!%s/%s#PHG5360 Digipeater on the hill", 3.1, -2.2);
	placed(t[1], "!%s/%s>088/036Off to the coast", -2.6, 0.4);
	placed(t[2], "!%s/%s>085/036Off to the coast", -2.4, 1.8);
	placed(t[3], "=%s/%s[214/003/A=000459On foot", 1.2, 2.9);
	placed(t[4], "!%s/%s_220/004g010t065h55b10132", -4.4, -1.6);
	placed(t[5], ";ZL0RPT   *211930z%s/%sr146.900MHz T067 -060", 5.0, 1.1);
	placed(t[6], "}ZL0NET-9>APRS,TCPIP,ZL0GTE-10*:!%s/%sbThrough the internet", 0.4, -3.8);
	on_channel("ZL2DIG-3", "APRS", "", t[0]);
	on_channel("ZL2TDK-9", "APRS", "", t[1]);
	run(3000);
	on_channel("ZL2TDK-9", "APRS", "", t[2]);
	on_channel("ZL3DEF-7", "APRS", "ZL2DIG-3*,WIDE2-1", t[3]);
	on_channel("ZL0WXR", "APRS", "ZL2DIG-3*", t[4]);
	on_channel("ZL2DIG-3", "APRS", "", t[5]);
	on_channel("ZL0GTE-10", "APRS", "", t[6]);
	on_channel("ZL2TDK-7", "APRS", "", ">Listening on 146.5");
	on_channel("ZL1ABC-9", "CQ", "", "Evening all. Anyone going up on Sunday?");
	run(2500);
	CHECK(dm_heard_count(&x) == 9 && x == 6);
	shot("s4_dm32_heard");
	reach(1, 7);				// (they stand as they were heard, the last one first)
	run(400);
	shot("s5_dm32_heard_one");
	CHECK(ui_depth() == 4);
	press(5, -1);
	run(2500);
	CHECK(ui_top() == &scr_map);
	shot("s6_dm32_heard_map_one");
	CHECK(ui_find(O_BACK, -1, &x, &y) || ui_find(15, -1, &x, &y));
	tap(x, y);
	run(300);
	press(O_BACK, -1);
	run(300);
	press(UI_ACT0, -1);
	run(2500);
	shot("s7_dm32_heard_map");
	CHECK(ui_find(15, -1, &x, &y));
	tap(x, y);
	run(300);
	press(O_BACK, -1);
	run(300);
	// the terminal: said to everyone; then to a mailbox, and what is in it
	press(2, -1);
	run(500);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Terminal"));
	shot("s8_dm32_terminal");
	type_line("I am, at eight");
	both(4000);
	pb_add(&far_box, app_time(), "ZL2BBS", "ZL1TST", "Sunday", "Up the track from the north end at eight.\nBring water: there is none at the top, and the last of the tank at the hut has gone.", 126);
	pb_add(&far_box, app_time(), "ZL3DEF", "ZL1TST-7", "Map", "The new one is on the card I left with ZL2TDK", 45);
	press(2, -1);
	run(300);
	type("ZL2BBS-1");
	shot("s9_dm32_connect");
	press_key_done();
	both(9000);
	CHECK(far_.link[1].state == PK_UP);
	shot("sa_dm32_connected");
	type_line("L");
	both(7000);
	type_line("R 1");
	both(12000);
	CHECK(far_box.m[0].read);
	shot("sb_dm32_mailbox_read");
	press(UI_ACT0, -1);
	run(300);
	shot("sc_dm32_terminal_menu");
	press(O_SHEET, 1);			// as a text file
	run(1500);
	CHECK(strstr(ui_toast_text(), "is in inbox/ on the card"));
	run(3500);
	press(UI_ACT0, -1);
	run(300);
	press(O_SHEET, 0);			// disconnected
	both(6000);
	CHECK(far_.link[1].state == PK_OFF);
	press(O_BACK, -1);
	// somebody in ours, while another page is up
	CHECK(!pk_connect(&far_, "ZL1TST-1", ""));
	both(12000);
	CHECK(far_.link[0].state == PK_UP);
	CHECK(!pk_say(&far_, "S ZL1TST"));
	both(7000);
	CHECK(!pk_say(&far_, "Sunday"));
	both(7000);
	CHECK(!pk_say(&far_, "Make it nine. The road is closed until then.") && !pk_say(&far_, "/ex"));
	for (int i = 0; i < 90 && !dm_pkt_new(); i++)
		both(100);
	run(500);
	CHECK(dm_pkt_new() == 1 && ui_find(O_BANNER, -1, &x, &y));
	shot("sd_dm32_mailbox_banner");
	press(O_BANNER, -1);
	run(500);
	CHECK(!strcmp(ui_top()->title, "Mailbox"));
	shot("se_dm32_mailbox");
	press(1, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Message") && dm_pkt_new() == 0);
	shot("sf_dm32_mailbox_message");
	press(3, -1);
	run(300);
	press_key_done();			// (its subject as it is)
	run(300);
	type("Nine it is");
	press_key_done();
	run(500);
	CHECK(strstr(ui_toast_text(), "It waits in the mailbox for ZL2BBS"));
	press(O_BACK, -1);
	run(300);
	CHECK(!pk_say(&far_, "L"));
	both(8000);
	CHECK(!pk_say(&far_, "B"));
	both(9000);
	CHECK(far_.link[0].state == PK_OFF);
	press(O_BACK, -1);
	run(2500);
	// each packet as it went by, and the setup
	reach(4, -1);
	run(500);
	shot("sg_dm32_monitor");
	press(O_BACK, -1);
	reach(6, -1);
	run(400);
	shot("sh_dm32_packet_setup");
	press(1, -1);
	run(300);
	CHECK(ui_sheet_up());
	press(O_SHEET, 1);			// (the mailbox's number: not that one)
	run(300);
	CHECK(strstr(ui_toast_text(), "The mailbox has that number"));
	reach(4, -1);
	run(300);
	type("CQ ZL2DIG-3");
	press_key_done();
	run(300);
	// apps on the Wi-Fi: off at first, and then only while there is a Wi-Fi
	net_view_t w;
	net_view(&w);
	const int mode = w.mode;
	net_mode(NET_OFF);
	run(3000);
	reach(7, -1);
	run(300);
	CHECK(!kiss_up());
	ui_scroll_to(5000);
	run(200);
	shot("sh1_dm32_packet_apps_no_wifi");
	net_mode(NET_HOTSPOT);
	for (int i = 0; i < 300 && !kiss_up(); i++)
		run(100);
	CHECK(kiss_up() && !kiss_count());
	press(O_BACK, -1);
	run(300);
	// the radio is told at once when it is turned off
	ui_scroll_to(0);
	run(200);
	press(1, 0);
	run(700);
	CHECK(!FK.pkt_on);
	run(3000);
	// ... but an app has it on for itself: it gets what is heard, and what it sends goes out, and is in the monitor
	sim_kiss_apps = 2;
	run(4000);
	CHECK(FK.pkt_on && dm32_pkt_wanted());
	shot("sh2_dm32_packet_for_apps");
	reach(6, -1);
	run(300);
	ui_scroll_to(5000);
	run(200);
	shot("sh3_dm32_packet_apps");
	press(O_BACK, -1);
	const int had = sim_kiss_heard, sent = (int)FK.pkt_sent;
	CHECK(!pk_say(&far_, "hello out there"));
	both(3000);
	CHECK(sim_kiss_heard > had);
	uint8_t f[80];
	pk_frame_t g = { .control = PK_UI, .pid = 0xF0, .info = (const uint8_t *)">from an app", .len = 12, .command = true };
	CHECK(ax25_addr_parse("APRS", 4, &g.dst) && ax25_addr_parse("ZL1TST-5", 8, &g.src));
	const int n = pk_encode(&g, f, sizeof(f));
	CHECK(n > 0 && sim_kiss_out(f, n));
	both(4000);
	CHECK((int)FK.pkt_sent == sent + 1);
	reach(4, -1);
	run(500);
	shot("sh4_dm32_monitor_app");
	press(O_BACK, -1);
	run(300);
	sim_kiss_apps = 0;			// they are gone: so is packet
	run(2500);
	CHECK(!FK.pkt_on && !dm32_pkt_wanted());
	reach(6, -1);
	run(300);
	reach(7, -1);
	run(300);
	CHECK(!kiss_up());
	press(O_BACK, -1);
	run(300);
	net_mode(mode);
	run(3000);
	press(O_BACK, -1);
	FK.rx_hz = rx;
	FK.tx_hz = tx;
	FK.pkt_air = NULL;
}

// ---- Voice memos as packets: one said here, a piece of it asked for again, and one that comes ---------------------------
static void say_into(int id, int ms, const char *shot_)	// that button is held for so long, with somebody talking
{
	static int16_t mic[16000 * 8 * 2];
	voice_status_t st;
	int x, y;
	babble(mic, 16000 * 8, 16000, 2);
	sim_mic = mic;
	sim_mic_pairs = 16000 * 8;
	CHECK(ui_find(id, -1, &x, &y));
	finger(0, true, (float)x, (float)y, 0);
	run(30);
	for (int i = 0; i < 1000; i++) {
		voice_step();
		voice_status(&st);
		if ((int)st.rec_ms >= ms)
			break;
	}
	run(120);
	voice_status(&st);
	CHECK(st.state == VS_REC);
	shot(shot_);
	finger(0, false, (float)x, (float)y, 0);
	run(30);
	while (voice_step())
		;
	run(100);
}

static void test_dm32_memo(void)
{
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	int x, y;
	pk_drop(&far_, "");
	FK.pkt_air = far_hears;
	FK.rx_hz = FK.tx_hz = 144650000;
	far_memos = 0;
	run(5000);
	reach(8, -1);
	run(500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Voice memos"));
	shot("t0_dm32_memos_none");
	press(1, -1);
	press(O_SHEET, 1);
	run(200);
	type("ZL2BBS");
	press_key_done();
	run(300);
	far_lose = 3;
	say_into(4, 5200, "t1_dm32_memo_talking");
	both(3000);
	CHECK(FK.pkt_on && dm32_pkt_wanted());	// (it came on for this)
	shot("t2_dm32_memo_sending");
	for (int i = 0; i < 600 && !far_memos; i++)
		both(100);
	CHECK(far_memos == 1 && far_got.to_us && !far_got.missing_ms && !far_got.damaged && far_got.ms > 4000 && !strcmp(far_got.from, "ZL1TST-7"));
	run(300);
	shot("t3_dm32_memo_again");
	both(24000);
	shot("t4_dm32_memo_sent");
	CHECK(!dm32_pkt_wanted() && !FK.pkt_on);
	press(O_BACK, -1);
	// one that comes, with packet on and another page up
	reach(7, -1);
	press(1, 0);
	run(2500);
	static uint8_t bits[PM_BYTES];
	for (int i = 0; i < 7 * 200; i++)	// (somebody's voice, for all this knows)
		bits[i] = (uint8_t)(i * 37 + i / 7);
	CHECK(!pm_send(&far_memo, "ZL1TST-7", "", PM_CLEAR, bits, 7 * 200));
	far_lose = 0;
	for (int i = 0; i < 300 && !dm_memo_new(); i++)
		both(100);
	run(500);
	CHECK(dm_memo_new() == 1 && ui_find(O_BANNER, -1, &x, &y));
	shot("t5_dm32_memo_banner");
	press(O_BANNER, -1);
	run(500);
	CHECK(!strcmp(ui_top()->title, "Voice memos"));
	shot("t6_dm32_memos");
	press(3, 2);				// played
	for (int i = 0; i < 40; i++)
		voice_step();
	run(200);
	voice_status_t st;
	voice_status(&st);
	CHECK(st.state == VS_PLAY && dm_memo_new() == 0);
	shot("t7_dm32_memo_plays");
	press(3, 2);				// and stopped
	while (voice_step())
		;
	run(300);
	CHECK(ui_find(3, 1, &x, &y));
	hold(x, y, 700);
	run(300);
	CHECK(ui_sheet_up());
	shot("t8_dm32_memo_hold");
	press(O_SHEET, 1);			// the one said here goes
	run(1500);
	CHECK(!ui_find(3, 1, &x, &y) && ui_find(3, 2, &x, &y));
	press(O_BACK, -1);
	ui_scroll_to(0);
	run(300);
	press(1, 0);
	run(700);
	CHECK(!FK.pkt_on);
	run(2500);
	press(O_BACK, -1);
	FK.rx_hz = rx;
	FK.tx_hz = tx;
	FK.pkt_air = NULL;
}

// ---- Messages, photos and files as data ----------------------------------------------------------------------------
// The other station on DMR: another engine, whose radio is the fake's callback. What it is to send or keep it has in memory
static dg_t yon;
static dd_box_t yon_box;
static struct { int n; uint8_t b[DG_PAYLOAD]; } yon_q[6];
static int yon_n, yon_files;
static uint8_t yon_got[60000], yon_file[DG_FILE];
static size_t yon_got_n;
static int yon_file_n;
static char yon_k;
static uint32_t yon_at;
static uint32_t yon_ms(void) { return sim_ms; }
static uint32_t yon_utc(void) { return app_time(); }
static void yon_hears(uint32_t dst, const uint8_t *b, int n, bool confirmed)
{
	CHECK(dst == 5300102 && confirmed);
	if (yon_n < 6) {
		yon_q[yon_n].n = n;
		memcpy(yon_q[yon_n++].b, b, (size_t)n);
	}
}
static void yonder(int ms)		// the P4 and that station, for so long
{
	static dg_out_t o;
	for (int t = 0; t < ms; t += 100) {
		run(100);
		fake_data_time();
		for (int i = 0; i < yon_n; i++)
			dg_receive(&yon, FD.own_id, DG_PORT, DG_PORT, yon_q[i].b, yon_q[i].n);
		yon_n = 0;
		dg_tick(&yon);
		if (dg_wants(&yon))
			dg_file(&yon, dg_wants(&yon), yon_k, yon_file, yon_file_n);
		const int i = dg_came(&yon);
		if (i >= 0) {
			size_t n = yon.in[i].size;
			uint8_t *own = yon.in[i].k == 'Z' ? pack_open(yon.in[i].b, n, NULL, 0, sizeof(yon_got), &n) : NULL;
			CHECK(yon.in[i].k != 'Z' || own);
			memcpy(yon_got, own ? own : yon.in[i].b, n);
			free(own);
			yon_got_n = n;
			yon_files++;
			dg_kept(&yon, i, "", (uint32_t)n, 0, 0, NULL);
		}
		if (!ms_ahead(sim_ms, yon_at) && dg_next(&yon, &o)) {
			dg_handed(&yon, &o.ref, o.n);
			fake_dg_hear(5300102, o.b, o.n);
			dg_ended(&yon, &o.ref, DG_DELIVERED, 0);
			yon_at = sim_ms + 2200u;
		}
	}
}
static dd_msg_t *yon_says(int kind, const char *text)
{
	dd_msg_t *m = dd_add(&yon_box, DDW_DMR, true, kind, DDS_QUEUED, app_time(), sim_ms);
	m->peer = FD.own_id;
	snprintf(m->text, sizeof(m->text), "%s", text);
	return m;
}
static size_t a_picture(uint8_t *out, size_t max, int w, int h, int quality)	// a hill under a sky, as WebP
{
	uint8_t *rgb = malloc((size_t)(w * h * 3));
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const float hill = (float)h * (0.55f - 0.28f * expf(-powf(((float)x / (float)w - 0.6f) * 3.2f, 2)) + 0.02f * sinf((float)x * 0.09f));
			uint8_t *p = rgb + (y * w + x) * 3;
			const int g = (x * 7 + y * 13) % 11;
			p[0] = (uint8_t)((float)y < hill ? 110 + y / 3 : 60 + g);
			p[1] = (uint8_t)((float)y < hill ? 160 + y / 4 : 110 + g * 2);
			p[2] = (uint8_t)((float)y < hill ? 220 : 50 + g);
		}
	size_t n = 0;
	uint8_t *b = webp_pack(rgb, w, h, quality, true, NULL, 0, &n);
	CHECK(b && n < max);
	memcpy(out, b, n);
	free(b);
	free(rgb);
	return n;
}
// The link's other station: it acknowledges what is sent to it, but for so many blocks
static int kin_lose, kin_bursts;
static uint8_t kin_got[LK_MESSAGE + 200];
static int kin_n;
static void kin_hears(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage)
{
	(void)flags;
	(void)blen;
	int bm = 0;
	kin_bursts++;
	for (int i = 0; i < nblk; i++) {
		const uint8_t *s = stage + i * 112;
		const int off = s[3] | s[4] << 8 | s[5] << 16;
		if (kin_lose > 0) {
			kin_lose--;
			continue;
		}
		bm |= 1 << i;
		kin_n = s[6] | s[7] << 8 | s[8] << 16;
		memcpy(kin_got + off, s + 10, s[9]);
	}
	if (kind == 1 && !strcmp(dst, "ZL2TDK-7"))
		fake_lk_header(3, 6, 0, 0, no, 0, bm, "ZL2TDK-7", FK.call);
}
static void talk_write(const char *t)
{
	press(1, -1);
	run(200);
	type(t);
	press_key_done();
	run(200);
}

static void test_dm32_data(void)
{
	static const dg_io_t io = { yon_ms, yon_utc, NULL };
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	char call[12], mode[8], path[200];
	int x, y;
	memcpy(call, FK.call, sizeof(call));
	memcpy(mode, FK.mode, sizeof(mode));
	memset(&yon_box, 0, sizeof(yon_box));
	dg_init(&yon, &io, &yon_box, 500);
	dg_radio(&yon, "ZL1TST", 5300102, 4, 10);
	dg_on(&yon, true);
	FD.dg_air = yon_hears;
	FD.lk_air = kin_hears;
	run(5000);
	ui_scroll_to(0);
	run(300);
	shot("u0_dm32_more");
	// ---- DMR data: off, on a channel that can't, on one that can ----
	reach(9, 0);
	run(2500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "DMR data") && !FD.dg_on);
	shot("u1_dm32_dmr_off");
	FD.dg_deny = 1;
	press(1, 0);
	run(2500);
	CHECK(FD.dg_on);
	shot("u2_dm32_dmr_fm");
	FD.dg_deny = 0;
	snprintf(FK.mode, sizeof(FK.mode), "dmr");
	FK.rx_hz = FK.tx_hz = 433550000;
	run(3000);
	shot("u3_dm32_dmr_on");
	// whom it is for: a number, and what to call it
	press(3, -1);
	run(300);
	type("5300102");
	shot("u4_dm32_dmr_id");
	press_key_done();
	run(300);
	type("Hut");
	press_key_done();
	run(500);
	press(2, -1);
	run(500);
	CHECK(ui_depth() == 3);
	shot("u5_dm32_talk_none");
	// a message there and one back
	talk_write("At the bridge. River is low");
	shot("u6_dm32_talk_going");
	yonder(12000);
	CHECK(yon_box.n == 1 && !strcmp(yon_box.m[0].text, "At the bridge. River is low"));
	(void)yon_says(DDK_TEXT, "Good. T\xC4\x81wh\xC4\xAB is on the stove, and the forecast has the rain holding off until after four.");
	yonder(8000);
	CHECK(dm_data_new() == 0);			// (it is on the screen: it has been seen)
	shot("u7_dm32_talk");
	// a photo: which, how big. It is made to fit, and goes a piece at a time
	press(2, -1);
	run(900);
	press(1, 0);
	run(500);
	CHECK(ui_sheet_up());
	shot("u8_dm32_photo_size");
	press(O_SHEET, 1);
	run(400);
	CHECK(ui_depth() == 3);
	yonder(16000);
	shot("u9_dm32_photo_going");
	for (int i = 0; i < 200 && !yon_files; i++)
		yonder(1000);
	int w, h;
	CHECK(yon_files == 1 && yon_got_n <= 8000 && yon_got_n > 1000 && webp_head(yon_got, yon_got_n, &w, &h) && w >= 320 && h >= 180);
	yonder(5000);
	shot("ua_dm32_photo_there");
	CHECK(ui_find(4, -1, &x, &y));
	// one that comes, with something else on the screen: it is told of, and is among the photos
	press(O_BACK, -1);
	press(O_BACK, -1);
	yon_file_n = (int)a_picture(yon_file, sizeof(yon_file), 480, 270, 40);
	yon_k = 'P';
	const int photos = photo_count();
	(void)yon_says(DDK_PHOTO, "20261228-181500.webp");
	for (int i = 0; i < 100 && !ui_find(O_BANNER, -1, &x, &y); i++)
		yonder(500);
	CHECK(ui_find(O_BANNER, -1, &x, &y) && dm_data_new() == 1);
	shot("ub_dm32_photo_banner");
	press(O_BANNER, -1);
	run(1500);
	CHECK(dm_data_new() == 0 && photo_count() == photos + 1);
	shot("uc_dm32_photo_came");
	CHECK(ui_find(4, -1, &x, &y));
	press(4, -1);					// (the last of them)
	run(400);
	CHECK(ui_sheet_up());
	shot("ud_dm32_photo_sheet");
	press(O_SHEET, 0);				// looked at
	run(1500);
	CHECK(!ui_sheet_up() && !strncmp(ui_top()->title, "Photo ", 6));
	shot("ue_dm32_photo_open");
	press(1, -1);					// ... and from there it can go this way too
	run(300);
	CHECK(ui_sheet_up());
	shot("ue_dm32_photo_ways");
	press(O_SHEET, 1);
	run(300);
	CHECK(ui_sheet_up());
	press(O_SHEET, 0);
	run(500);
	CHECK(!strcmp(ui_top()->title, "DMR data"));
	for (int i = 0; i < 100 && yon_files < 2; i++)
		yonder(1000);
	CHECK(yon_files == 2 && yon_got_n < 4000);
	yonder(3000);
	// ours, as it went
	press(4, -1);
	run(400);
	press(O_SHEET, 0);
	run(1500);
	CHECK(!strcmp(ui_top()->title, "As it went"));
	shot("uf_dm32_photo_as_it_went");
	press(O_BACK, -1);
	run(400);
	// a file: a day of the radio's track, which packs well
	snprintf(path, sizeof(path), "%s/inbox/a walk.gpx", sim_sd);
	FILE *f = fopen(path, "wb");
	for (int i = 0; f && i < 900; i++)
		fprintf(f, "<trkpt lat=\"-37.%06d\" lon=\"175.%06d\"><ele>%d</ele></trkpt>\n", 600000 + i * 37 % 999, 160000 + i * 53 % 999, 200 + i % 90);
	if (f)
		fclose(f);
	press(3, -1);
	run(700);
	shot("ug_dm32_files");
	static inbox_ent_t in[60];
	int at = -1, k = 0;
	for (int i = 0, n = inbox_list(sim_sd, in, 60); i < n; i++) {
		at = !strcmp(in[i].name, "a walk.gpx") ? k : at;
		k += !photo_is(in[i].name);
	}
	CHECK(at >= 0);
	reach(1, at);
	run(300);
	CHECK(ui_sheet_up());
	shot("uh_dm32_file_ask");
	press(O_YES, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "DMR data"));
	for (int i = 0; i < 100 && yon_files < 3; i++)
		yonder(1000);
	CHECK(yon_files == 3 && yon_got_n > 50000 && !memcmp(yon_got, "<trkpt lat=", 11));
	yonder(3000);
	shot("ui_dm32_file_sent");
	// nobody there: it isn't delivered, and is sent again
	FD.dg_away = -1;
	talk_write("Are you there");
	yonder(20000);
	shot("uj_dm32_not_delivered");
	press(4, -1);
	run(400);
	shot("uk_dm32_not_delivered_why");
	FD.dg_away = 0;
	press(O_SHEET, 0);
	yonder(12000);
	CHECK(!strcmp(yon_box.m[yon_box.n - 1].text, "Are you there"));
	shot("ul_dm32_sent_again");
	// refused as it is handed over: the radio has just been turned to a repeater's channel
	const int had = yon_box.n;
	FD.dg_no = 2;
	talk_write("Not on this one");
	yonder(5000);
	CHECK(yon_box.n == had && !FD.dg_no);
	shot("ulb_dm32_refused");
	press(4, -1);
	run(400);
	CHECK(ui_sheet_up());
	shot("ulc_dm32_refused_why");
	ui_sheet_close();
	yonder(3000);
	press(O_BACK, -1);
	reach(9, 0);
	run(500);
	// the link is tried
	press(4, -1);
	run(700);
	shot("um_dm32_test");
	press(1, -1);
	yonder(9000);
	shot("un_dm32_test_works");
	press(2, -1);
	yonder(15000);
	shot("uo_dm32_test_speed");
	yonder(60000);
	shot("up_dm32_test_speed_done");
	press(O_BACK, -1);
	press(1, 0);
	run(700);
	CHECK(!FD.dg_on);
	press(O_BACK, -1);
	// ---- the 70 cm link ----
	snprintf(FK.mode, sizeof(FK.mode), "fm");
	FD.lk_on_channel = false;
	reach(9, 1);
	run(2500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "70 cm link") && !FD.lk_on);
	shot("v0_dm32_link_off");
	press(1, 0);
	run(2500);
	CHECK(FD.lk_on);
	shot("v1_dm32_link_off_channel");
	press(6, -1);
	run(300);
	shot("v2_dm32_link_channel");
	press(O_SHEET, 1);
	run(3000);
	CHECK(FD.lk_hz == 432575000);
	FK.rx_hz = FK.tx_hz = 432575000;
	FD.lk_on_channel = true;
	run(3000);
	shot("v3_dm32_link_on");
	press(5, -1);
	run(300);
	shot("v4_dm32_link_nobody");
	fake_lk_header(2, 6, 1, 60, 3, 0, 0, "ZL2TDK-7", "QST");
	fake_lk_header(2, 0, 1, 60, 4, 0, 0, "ZL2DIG-3", "QST");
	run(1500);
	shot("v5_dm32_link_heard");
	press(1, 1);					// written to
	run(500);
	CHECK(!strcmp(ui_top()->title, "70 cm link") && ui_depth() == 4);
	talk_write("Kia ora. Anyone on the ridge");
	run(6000);
	CHECK(kin_n == 28 && !memcmp(kin_got, "Kia ora. Anyone on the ridge", 28));
	static const char back[] = "On it now. It blows a bit, and you can see all the way to the coast from the trig, so I am going to stay here a while.";
	(void)fake_lk_burst("ZL2TDK-7", FK.call, 9, 77, LKP_TEXT, (const uint8_t *)back, (int)strlen(back), 0, 2, 0);
	run(2000);
	CHECK(dm_data_new() == 0);
	kin_lose = 5;
	press(2, -1);
	run(900);
	press(1, 0);
	run(500);
	shot("v6_dm32_link_photo_size");
	press(O_SHEET, 0);
	run(16000);
	shot("v7_dm32_link_photo_going");
	run(50000);
	CHECK(kin_n > 600 && kin_n < 2500 && kin_got[0] == 1 && !kin_lose);
	shot("v8_dm32_link_talk");
	// to everyone: a text, and no photo
	press(UI_ACT0, -1);
	run(300);
	press(O_SHEET, 0);
	run(300);
	shot("v9_dm32_link_who");
	press(O_SHEET, 0);
	run(300);
	press(2, -1);
	run(300);
	CHECK(strstr(ui_toast_text(), "one station"));
	run(4000);
	talk_write("Net at eight");
	run(6000);
	shot("va_dm32_link_everyone");
	{				// refused: the radio's callsign has just been taken out of it
		const int had = kin_n;
		FD.lk_no = true;
		talk_write("Whose is this");
		run(5000);
		CHECK(kin_n == had && !FD.lk_no);
		shot("vab_dm32_link_refused");
	}
	press(O_BACK, -1);
	press(O_BACK, -1);
	press(1, 0);
	run(700);
	CHECK(!FD.lk_on);
	press(O_BACK, -1);
	FD.dg_air = NULL;
	FD.lk_air = NULL;
	memcpy(FK.mode, mode, sizeof(FK.mode));
	memcpy(FK.call, call, sizeof(FK.call));
	FK.rx_hz = rx;
	FK.tx_hz = tx;
	run(2500);
}

// ---- Mail: with a home station made up from the format alone at the other end (fake_home.c), by each of the three ways -----------------
static fh_t hm;
static int hm_way, hm_lose, hm_frames;	// one of our frames is lost: the so manieth
static bool hm_wild;			// (in the random runs it may be sent to others)
static uint32_t hm_at;
static struct { uint8_t b[400]; int have, need, no; char src[11]; } hm_in;	// the link's: a frame as its blocks come
static void hm_heard(const uint8_t *f, int n)
{
	hm_frames++;
	if (!hm_lose || --hm_lose)
		fh_hear(&hm, f, n);
	hm_at = sim_ms + 2000u;
}
static void hm_packet(const uint8_t *f, int n) { hm_heard(f, n); }
static void hm_dgram(uint32_t dst, const uint8_t *b, int n, bool confirmed)
{
	const uint8_t *nl = memchr(b, '\n', (size_t)n);
	CHECK(dst == 5300102 && !confirmed && nl && !memcmp(b, "ZL1TST TP1 E\n", 13));
	if (nl)
		hm_heard(nl + 1, n - (int)(nl + 1 - b));
}
static void hm_burst(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage)
{
	(void)flags;
	(void)blen;
	CHECK(kind == 1 && (hm_wild || !strcmp(dst, "ZL1TST-10")));
	for (int i = 0; i < nblk; i++) {
		const uint8_t *t = stage + i * 112;
		const int off = t[3] | t[4] << 8, all = t[6] | t[7] << 8;
		CHECK(t[2] == 2 && off + t[9] <= (int)sizeof(hm_in.b));
		if (hm_in.no != t[1] || hm_in.need != all)
			hm_in.have = 0;
		hm_in.no = t[1];
		hm_in.need = all;
		memcpy(hm_in.b + off, t + 10, t[9]);
		hm_in.have += t[9];
	}
	fake_lk_header(3, 0, 0, 0, no, 0, (1 << nblk) - 1, "ZL1TST-10", "ZL1TST-7");
	if (hm_in.have == hm_in.need) {
		hm_heard(hm_in.b, hm_in.need);
		hm_in.have = 0;
	}
}
static void home_for(int ms)		// the P4 and its home station, for so long
{
	static uint8_t f[300], d[400];
	static int no = 40;
	for (int t = 0; t < ms; t += 100) {
		run(100);
		fake_pkt_time();
		fake_data_time();
		if (ms_ahead(sim_ms, hm_at))
			continue;
		const int n = fh_say(&hm, f);
		if (!n)
			continue;
		hm_at = sim_ms + (hm_way == ML_70CM ? 4000u : 1900u);
		if (hm_way == ML_FM) {
			fake_pkt_hear(f, n);
		} else if (hm_way == ML_DMR) {
			memcpy(d, "ZL1TST TP1 E\n", 13);
			memcpy(d + 13, f, (size_t)n);
			fake_dg_hear(5300102, d, 13 + n);
		} else {
			no++;
			(void)fake_lk_burst("ZL1TST-10", FK.call, no, no, 2, f, n, 0, n <= 100 ? 1 : (n + 99) / 100, 0);
		}
	}
}
static bool home_until(bool (*is)(void), int ms)
{
	for (int t = 0; t < ms && !is(); t += 200)
		home_for(200);
	return is();
}
static ml_state_t mail_is(void)
{
	ml_state_t st;
	uint32_t utc;
	mail_state(&st, &utc);
	return st;
}
static bool mail_over(void) { return !mail_asking() && mail_is().state >= MLS_DONE; }
static bool mail_goes(void) { return mail_is().state == MLS_GOING; }
static bool mail_calls(void) { return mail_is().state == MLS_CALLING; }
static bool draft_done(void) { return !mail_draft_busy(); }
static void type_any(const char *t)	// any mark there is, and new lines
{
	int x, y;
	for (; *t; t++) {
		const int c = *t == '\n' ? '\r' : *t;
		char one_[2] = { *t, 0 };
		if (c != '\r' && !ui_find_key(c, &x, &y) && !ui_find_key(c >= 'a' && c <= 'z' ? c - 32 : c >= 'A' && c <= 'Z' ? c + 32 : c, &x, &y)) {
			CHECK(ui_find_key(15, &x, &y));
			tap(x, y);
		}
		if (c == '\r') {
			CHECK(ui_find_key(c, &x, &y));
			tap(x, y);
		} else {
			type(one_);
		}
	}
}
static void home_mail(uint16_t num, const char *from, const char *subject, const char *text, int photo, bool gpx, uint32_t more)
{
	static mf_t e;
	static uint8_t pic[20000];
	uint8_t *z = NULL;
	memset(&e, 0, sizeof(e));
	snprintf(e.from, sizeof(e.from), "%s", from);
	snprintf(e.subject, sizeof(e.subject), "%s", subject);
	e.text = text;
	e.date = app_time() + MF_UNIX - 4000;
	e.more = more;
	if (photo) {
		e.att[e.natt].photo = true;
		snprintf(e.att[e.natt].name, sizeof(e.att[0].name), "the hut.webp");
		e.att[e.natt].b = pic;
		e.att[e.natt++].n = (uint32_t)a_picture(pic, sizeof(pic), 440, 248, photo);
	}
	if (gpx) {
		static char g[9000];
		int k = 0;
		for (int i = 0; i < 120; i++)
			k += snprintf(g + k, sizeof(g) - (size_t)k, "<trkpt lat=\"-37.%05d\" lon=\"175.%05d\"/>\n", 42000 + i * 37, 13000 + i * 11);
		snprintf(e.att[e.natt].name, sizeof(e.att[0].name), "way in.gpx");
		z = mf_pack_file((const uint8_t *)g, (size_t)k, &e.att[e.natt].n);
		e.att[e.natt++].b = z;
	}
	uint32_t n = 0;
	uint8_t *b = mf_pack(&e, &n);
	CHECK(b != NULL);
	char who[40];
	snprintf(who, sizeof(who), "%.*s", (int)strcspn(from, "<") - 1, from);
	fh_put(&hm, num, b, n, who, subject);
	free(b);
	free(z);
}
static void check_in(void)
{
	press(8, -1);				// Check in now
	run(200);
}

bool host_kv_file(const char *path, const char *key, bool put_back);
static bool copy_file(const char *from, const char *to)
{
	static uint8_t b[200000];
	FILE *f = fopen(from, "rb"), *g = f ? fopen(to, "wb") : NULL;
	const size_t n = g ? fread(b, 1, sizeof(b), f) : 0;
	const bool ok = n > 0 && n < sizeof(b) && fwrite(b, 1, n, g) == n;
	if (f)
		fclose(f);
	return g && !fclose(g) && ok;
}

static void test_dm32_mail(void)
{
	const uint32_t rx = FK.rx_hz, tx = FK.tx_hz;
	char mode[8];
	int x, y, unread = 0;
	mail_t m;
	memcpy(mode, FK.mode, sizeof(mode));
	{
		char path[200];
		snprintf(path, sizeof(path), "%s/inbox/way home.gpx", sim_sd);
		FILE *f = fopen(path, "wb");
		for (int i = 0; f && i < 90; i++)
			fprintf(f, "<trkpt lat=\"-37.%05d\" lon=\"175.%05d\"/>\n", 41000 + i * 53, 12000 + i * 29);
		CHECK(f && !fclose(f));
	}
	fh_init(&hm, "ZL1TST-10", "ZL1TST-7");
	hm_way = ML_FM;
	FK.pkt_air = hm_packet;
	FD.dg_air = hm_dgram;
	FD.lk_air = hm_burst;
	// ---- not set up; in the field: whose home station it is ----
	reach(10, -1);
	run(600);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Mail") && !mail_cfg()->role);
	shot("x0_dm32_mail_off");
	press(1, -1);
	run(400);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Mail setup") && mail_cfg()->role == MLR_FIELD && mail_missing());
	shot("x1_dm32_mail_setup");
	press(2, -1);
	run(200);
	type("ZL1TST-10");
	press_key_done();
	run(400);
	CHECK(!strcmp(mail_cfg()->home, "ZL1TST-10") && !mail_missing());
	press(5, -1);				// by which way
	run(300);
	shot("x2_dm32_mail_ways");
	press(O_SHEET, 0);
	press(6, -1);				// through a relay: when it has to; and which
	run(200);
	press(O_SHEET, 1);
	run(200);
	press(7, -1);
	run(200);
	type("ZL1TST-2");
	press_key_done();
	run(300);
	reach(9, -1);				// at what power
	run(300);
	shot("x3_dm32_mail_power");
	press(O_SHEET, 2);
	run(1500);
	CHECK(mail_cfg()->level == 1 && mail_cfg()->through == MLT_AUTO && !mail_missing());
	shot("x4_dm32_mail_set");
	press(6, -1);
	run(200);
	press(O_SHEET, 0);
	run(200);
	press(O_BACK, -1);
	run(400);
	CHECK(ui_depth() == 2 && ui_find(8, -1, &x, &y) && ui_find(9, -1, &x, &y));
	shot("x5_dm32_mail_none");
	// ---- one is written: to whom, what about, two lines of it; a photo, at another size after; a file ----
	press(9, -1);
	run(300);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Write"));
	press(1, -1);
	run(200);
	type_any("sam@example.com, kim.h@example.co.nz");
	shot("x6_dm32_mail_to");
	press_key_done();
	press(2, -1);
	run(200);
	type("At the hut");
	press_key_done();
	press(3, -1);
	run(200);
	type_any("Hi both,\nAll good here. The river was low & we were over it by ten.\n\nBack on sunday, about 4.");
	run(200);
	shot("x7_dm32_mail_text");
	press(O_BACK, -1);			// (going back keeps it, as OK does)
	run(300);
	CHECK(!strcmp(mail_draft()->text, "Hi both,\nAll good here. The river was low & we were over it by ten.\n\nBack on sunday, about 4."));
	CHECK(!strcmp(mail_draft()->to, "sam@example.com, kim.h@example.co.nz") && mail_draft()->bytes > 90 && mail_draft()->bytes < 260);
	press(5, -1);
	run(900);
	press(1, 3);
	run(400);
	CHECK(ui_sheet_up());
	shot("x8_dm32_mail_photo_size");
	press(O_SHEET, 2);
	CHECK(home_until(draft_done, 20000));
	run(400);
	CHECK(ui_depth() == 3 && mail_draft()->natt == 1 && mail_draft()->att[0].n > 2000 && mail_draft()->att[0].n <= 6000 && mf_air_ms(mail_draft()->bytes) <= 60000);
	const uint32_t big = mail_draft()->att[0].n;
	press(4, 0);
	run(200);
	press(O_SHEET, 0);
	run(200);
	press(O_SHEET, 0);
	CHECK(home_until(draft_done, 20000));
	run(300);
	CHECK(mail_draft()->natt == 1 && mail_draft()->att[0].n <= 2600 && mail_draft()->att[0].n < big);
	for (int k = 0; k < 2; k++) {		// one that is too big even when it is packed, and one that isn't
		static inbox_ent_t in[60];
		int at = -1, c = 0;
		press(6, -1);
		run(700);
		for (int i = 0, n = inbox_list(sim_sd, in, 60); i < n; i++) {
			at = !strcmp(in[i].name, k ? "way home.gpx" : "a walk.gpx") ? c : at;
			c += !photo_is(in[i].name);
		}
		CHECK(at >= 0);
		reach(1, at);
		CHECK(home_until(draft_done, 20000));
		run(300);
		CHECK(ui_depth() == 3 && mail_draft()->natt == 1 + k);
		CHECK(k || strstr(ui_toast_text(), "5 KB is the most"));
		run(5000);			// (what is said of it may stand over what is pressed next)
	}
	CHECK(mail_draft()->att[1].n < 1500 && mail_draft()->att[1].orig == 90 * 41);
	shot("x9_dm32_mail_written");
	press(8, -1);				// into the outbox
	for (int i = 0; i < 40 && ui_depth() > 2; i++)
		run(100);
	run(400);
	CHECK(ui_depth() == 2 && mail_count(MB_OUT, NULL) == 1 && !mail_draft()->there && mail_at(MB_OUT, 0, &m) && !strcmp(m.who, "sam@example.com") && m.others == 1 && m.photo && m.file);
	shot("xa_dm32_mail_outbox");
	// ---- a check-in: not on this channel; on the right one, with some of it lost on the way, both ways' mail ----
	check_in();
	CHECK(mail_asking() || mail_over());
	CHECK(home_until(mail_over, 20000) && mail_is().state == MLS_FAILED);
	run(500);
	shot("xb_dm32_mail_other_channel");
	home_mail(501, "Kim Hill <kim.h@example.co.nz>", "Kia ora", "Kia ora! Fine here. The forecast has the wind going round to the south on Saturday, so take the low track home.\n\nK", 42, false, 0);
	home_mail(502, "Sam <sam@example.com>", "Re: The key", "It is under the third stone.", 0, true, 830);
	for (int i = 0; i < 6; i++)
		home_mail((uint16_t)(510 + i), "The club <club@example.org>", i ? "Minutes" : "Winter roster", "A long list of names, and who does what and when.", i == 5 ? 30 : 0, false, 0);
	hm.held = 3;
	FK.rx_hz = FK.tx_hz = 144650000;
	snprintf(FK.mode, sizeof(FK.mode), "fm");
	const int was_power = FK.aprs_power;
	hm_lose = 4;
	run(2500);
	check_in();
	CHECK(home_until(mail_calls, 15000));
	run(400);
	CHECK(FK.pkt_on);
	shot("xc_dm32_mail_calling");
	CHECK(home_until(mail_goes, 60000));
	CHECK(FK.aprs_power == 2);		// (mail's 1 W is on the radio)
	home_for(9000);
	shot("xd_dm32_mail_going");
	CHECK(home_until(mail_over, 400000) && mail_is().state == MLS_DONE);
	run(900);
	CHECK(hm.ngot == 1 && hm.byes == 1 && mail_count(MB_OUT, NULL) == 0 && mail_count(MB_SENT, NULL) == 1);
	CHECK(mail_count(MB_IN, &unread) == 6 && unread == 6 && dm_mail_new() == 6);
	CHECK(ui_find(O_BANNER, -1, &x, &y));
	{					// (the start screen says so too)
		char line[64];
		bool hot;
		dm32_app_line(line, sizeof(line), &hot);
		CHECK(hot && !strcmp(line, "6 new emails"));
	}
	{					// what is at home is what was written here
		mf_t e;
		const char *why = mf_open(hm.got[0].b, hm.got[0].n, &e);
		CHECK(!why && !strcmp(e.to, "sam@example.com, kim.h@example.co.nz") && !strcmp(e.subject, "At the hut") && !strncmp(e.text, "Hi both,\nAll good", 17));
		CHECK(!why && e.natt == 2 && e.att[0].photo && !e.att[1].photo && !strcmp(e.att[1].name, "way home.gpx") && e.approve && !strcmp(e.from, "ZL1TST-7"));
		size_t k = 0;
		uint8_t *g = why ? NULL : mf_open_file(e.att[1].b, e.att[1].n, 1 << 20, &k);
		CHECK(g && k == 90 * 41 && !memcmp(g, "<trkpt lat=", 11));
		free(g);
		if (!why)
			free((void *)e.text);
	}
	run(9000);				// (the banner goes)
	home_for(6000);
	CHECK(!FK.pkt_on && FK.aprs_power == was_power);	// the radio is itself again
	ui_scroll_to(0);
	run(300);
	shot("xe_dm32_mail_inbox");
	ui_scroll_to(520);
	run(300);
	shot("xf_dm32_mail_inbox_down");
	// ---- one with a photo in it; a tap opens that ----
	CHECK(mail_at(MB_IN, 5, &m) && m.num == 501 && m.photo);
	reach(3, (int)m.id);
	for (int i = 0; i < 30 && !mail_view(); i++)
		run(100);
	run(300);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Kim Hill") && dm_mail_new() == 5);
	shot("xg_dm32_mail_one");
	press(3, 0);
	run(1500);
	CHECK(!strncmp(ui_top()->title, "Photo ", 6));
	press(O_BACK, -1);
	run(300);
	// ... and is answered
	reach(1, -1);
	run(400);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Write") && !strcmp(mail_draft()->to, "kim.h@example.co.nz") && !strcmp(mail_draft()->subject, "Re: Kia ora"));
	press(3, -1);
	run(200);
	type("Thanks. The low track it is.");
	press_key_done();
	run(300);
	shot("xh_dm32_mail_answer");
	press(8, -1);
	for (int i = 0; i < 40 && ui_depth() > 2; i++)
		run(100);
	CHECK(mail_count(MB_OUT, NULL) == 1);
	// ---- the rest of a long one, and one that waits at home, first ----
	CHECK(mail_at(MB_IN, 4, &m) && m.num == 502 && m.more == 830 && m.file);
	reach(3, (int)m.id);
	run(900);
	reach(2, -1);
	run(300);
	CHECK(mail_rest_asked(502));
	ui_scroll_to(0);
	run(300);
	shot("xi_dm32_mail_rest");
	press(O_BACK, -1);
	run(300);
	reach(4, 515);
	run(300);
	CHECK(mail_wanted(515));
	shot("xj_dm32_mail_first");
	// ---- the next, over DMR data: the setting, and the home station's radio is DMR data's other one ----
	snprintf(hm.results, sizeof(hm.results), "[%u,\"mailed\",\"\"]", hm.got[0].num);
	for (int k = 0; k < 2; k++) {
		mail_cfg_t c = *mail_cfg();
		c.way = k ? ML_70CM : ML_DMR;
		c.level = 0;
		CHECK(!mail_cfg_set(&c));
		hm_way = c.way;
		snprintf(FK.mode, sizeof(FK.mode), k ? "fm" : "dmr");
		FK.rx_hz = FK.tx_hz = k ? 432575000 : 433550000;
		FD.dg_deny = 0;
		FD.lk_on_channel = true;
		run(2500);
		const int before = FK.level;
		if (k) {
			mail_draft_new("pat@example.com", "Another");
			mail_draft_text("Over the link this time.");
			CHECK(!mail_draft_send());
			run(1500);
		}
		check_in();
		CHECK(home_until(mail_goes, 60000));
		CHECK(k ? FD.lk_on && FK.aprs_power == 1 : FD.dg_on && FK.level == 0);
		shot(k ? "xl_dm32_mail_by_link" : "xk_dm32_mail_by_dmr");
		CHECK(home_until(mail_over, 400000) && mail_is().state == MLS_DONE);
		CHECK(hm.ngot == 2 + k && mail_count(MB_OUT, NULL) == 0);
		home_for(12000);
		CHECK(!FD.dg_on && !FD.lk_on && FK.level == before && FK.aprs_power == was_power);
		if (!k)
			CHECK(strstr(hm.hello, "\"want\":[515]") && strstr(hm.hello, "\"rest\":[502]") && mail_at(MB_SENT, 1, &m) && m.state == MS_MAILED);
	}
	ui_scroll_to(9999);
	run(300);
	shot("xm_dm32_mail_gone");
	{
		mail_cfg_t c = *mail_cfg();
		c.way = ML_FM;
		c.level = -1;
		CHECK(!mail_cfg_set(&c));
	}
	hm_way = ML_FM;
	FK.rx_hz = FK.tx_hz = 144650000;
	run(6000);
	// (the P4 is switched off, later, before its list is written with the last one in it: test_again)
	CHECK(copy_file("/tmp/dm32mail.bin", "/tmp/dm32mail.was"));
	home_mail(530, "Pat <pat@example.com>", "The last one", "It has been written down by itself, whatever the list says.", 0, true, 0);
	check_in();
	CHECK(home_until(mail_over, 200000) && mail_is().state == MLS_DONE && mail_at(MB_IN, 0, &m) && m.num == 530);
	home_for(6000);
	// ---- nobody answers; and it is stopped ----
	hm.deaf = true;
	check_in();
	CHECK(home_until(mail_over, 200000) && mail_is().state == MLS_FAILED && strstr(mail_is().why, "No answer"));
	ui_scroll_to(0);
	run(500);
	shot("xn_dm32_mail_no_answer");
	check_in();
	CHECK(home_until(mail_calls, 15000));
	press(10, -1);
	run(600);
	CHECK(mail_is().state == MLS_STOPPED);
	hm.deaf = false;
	// ---- a relay: a field station's frames go on to the home, and back ----
	press(UI_ACT0, -1);
	run(200);
	press(1, -1);
	run(200);
	press(O_SHEET, 2);
	run(300);
	press(O_YES, -1);
	run(6000);
	CHECK(mail_cfg()->role == MLR_RELAY && FK.pkt_on);
	shot("xo_dm32_mail_relay_set");
	press(O_BACK, -1);
	run(400);
	shot("xp_dm32_mail_relay");
	{
		static uint8_t f[ML_FRAME];
		pk_frame_t g = { .command = true, .control = PK_UI, .pid = AX25_PID_NONE, .info = (const uint8_t *)"MAIL\1H\0\5\0\0\0\1x", .len = 13, .ndigi = 1 };
		ax25_addr_parse("ZL1TST-7", 8, &g.src);
		ax25_addr_parse("ZL1TST-10", 9, &g.dst);
		ax25_addr_parse("ZL1TST-2", 8, &g.digi[0]);
		hm_frames = 0;
		fake_pkt_hear(f, pk_encode(&g, f, sizeof(f)));
		home_for(4000);
		CHECK(hm_frames == 1 && mail_is().state == MLS_PASSING);
		shot("xq_dm32_mail_passing");
		press(10, -1);
		run(500);
	}
	press(UI_ACT0, -1);
	run(200);
	press(1, -1);
	run(200);
	press(O_SHEET, 1);			// and in the field again
	run(500);
	press(O_BACK, -1);
	run(300);
	CHECK(mail_cfg()->role == MLR_FIELD);
	home_for(8000);
	CHECK(!FK.pkt_on);
	// ---- one that isn't finished stays as it is ----
	press(9, -1);
	run(300);
	shot("xr_dm32_mail_write");
	press(3, -1);
	run(200);
	shot("xs_dm32_mail_text");
	type("Half of it");
	press(O_BACK, -1);
	run(300);
	press(O_BACK, -1);
	run(3000);
	CHECK(ui_depth() == 2 && !strcmp(mail_draft()->text, "Half of it"));
	reach(5, -1);				// (it has a row of its own, further down)
	run(300);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Write"));
	press(O_BACK, -1);
	press(O_BACK, -1);
	run(300);
	CHECK(host_kv_file("/tmp/p4mail.bin", "dmmail", false));	// (its settings, for the next start)
	CHECK(mail_count(MB_IN, &unread) == 9 && unread == 7 && mail_count(MB_OUT, NULL) == 0 && mail_count(MB_SENT, NULL) == 3);
	fh_free(&hm);
	FK.pkt_air = NULL;
	FD.dg_air = NULL;
	FD.lk_air = NULL;
	FK.rx_hz = rx;
	FK.tx_hz = tx;
	memcpy(FK.mode, mode, sizeof(mode));
	run(3000);
}

// ---- The codeplug: read, backed up, edited, and written, against the made-up radio's (fake_cps.c) ------------------------------------
static void type_num(const char *t)
{
	for (; *t; t++)
		*t == '.' ? press(2, -1) : press(1, *t - '0');
	press(7, -1);
	run(250);
}
static bool job_over(void) { return !cps_job()->going; }
static bool job_for(int ms)
{
	for (int t = 0; t < ms && !job_over(); t += 100)
		run(100);
	return job_over();
}
static bool in_radio(int n, cp_chan_t *c)	// a channel as the radio has it
{
	static uint8_t img[CP_SIZE];
	for (int i = 0; i < CP_BLOCKS; i++)
		memcpy(img + (uint32_t)i * CP_BLOCK, FC.img + cp_addr(i), CP_BLOCK);
	return cp_chan(img, n, c);
}
static void test_dm32_codeplug(void)
{
	int x, y;
	cp_chan_t c;
	cb_t b;
	reach(11, -1);
	for (int i = 0; i < 200 && !cps_now()->live; i++)	// (it is read by itself, a moment after the radio was found)
		run(100);
	run(500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Codeplug") && cps_now()->there && cps_now()->live && !cps_now()->d.all);
	CHECK(cps_now()->r.channels == 9 && cps_now()->r.zones == 2 && cps_now()->r.contacts == 4 && cps_now()->r.lists == 1 && cb_count() == 1 && cb_at(0, &b) && b.reason == CBR_FOUND && b.channels == 9);
	shot("y0_dm32_codeplug");
	// ---- channels ----
	press(2, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Channels") && ui_find(1, 1, &x, &y));
	shot("y1_dm32_cp_channels");
	press(1, 3);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Channel"));
	shot("y2_dm32_cp_channel");
	press(1, -1);
	run(200);
	type(" up");
	press_key_done();
	run(200);
	press(3, -1);
	run(300);
	shot("y3_dm32_cp_offset");
	press(O_SHEET, 2);
	run(200);
	CHECK(cp_chan(cps_img(), 3, &c) && !strcmp(c.name, "Repeater 675 up") && c.tx == 147350000 && cps_now()->d.ch.changed == 1 && cps_now()->d.all == 1);
	reach(6, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Tone sent"));
	shot("y4_dm32_cp_tones");
	reach(1, 9);				// 88.5
	run(300);
	CHECK(!strcmp(ui_top()->title, "Channel") && cp_chan(cps_img(), 3, &c) && c.tx_tone == 0x0885);
	reach(15, -1);				// how long it may send
	run(200);
	press(O_SHEET, 6);
	run(200);
	reach(17, -1);				// not in scans
	run(200);
	CHECK(cp_chan(cps_img(), 3, &c) && c.tot == 180 && c.skip);
	press(O_BACK, -1);
	// one for DMR, with somebody and a group to it
	reach(1, 6);
	run(300);
	ui_scroll_to(9999);
	run(200);
	shot("y5_dm32_cp_dmr");
	reach(12, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Which contact?"));
	shot("y6_dm32_cp_who");
	press(1, 3);
	run(300);
	CHECK(cp_chan(cps_img(), 6, &c) && c.contact == 3 && c.dmr);
	press(O_BACK, -1);
	// a new one: it isn't there until it could be
	press(UI_ACT0, -1);
	run(300);
	shot("y7_dm32_cp_new");
	press(1, -1);
	run(200);
	type("Hut");
	press_key_done();
	run(200);
	CHECK(cps_now()->r.channels == 9);
	press(2, -1);
	run(200);
	type_num("146.525");
	CHECK(cps_now()->r.channels == 10 && cp_chan(cps_img(), 10, &c) && c.rx == 146525000 && c.tx == 146525000 && !strcmp(c.name, "Hut"));
	press(2, -1);				// what it sends on goes with it
	run(200);
	type_num("156.8");
	CHECK(cp_chan(cps_img(), 10, &c) && c.rx == 156800000 && c.tx == 156800000);
	press(2, -1);
	run(200);
	type_num("230");			// (the radio can't send there)
	run(200);
	CHECK(cp_chan(cps_img(), 10, &c) && c.rx == 156800000);
	shot("y8_dm32_cp_cannot");
	press(16, -1);				// ... so it only listens there
	run(200);
	CHECK(cp_chan(cps_img(), 10, &c) && c.rx == 230000000 && c.rx_only);
	press(O_BACK, -1);
	// looked for by a part of the name
	press(UI_ACT1, -1);
	run(200);
	type("sim");
	press_key_done();
	run(300);
	CHECK(ui_find(1, 1, &x, &y) && ui_find(1, 7, &x, &y) && !ui_find(1, 3, &x, &y));
	shot("y9_dm32_cp_find");
	press(990, -1);
	run(200);
	press(O_BACK, -1);
	// ---- zones ----
	press(3, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Zones"));
	shot("ya_dm32_cp_zones");
	press(1, 1);
	run(300);
	shot("yb_dm32_cp_zone");
	reach(4, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Which channels?"));
	reach(1, 10);				// one more; and one less
	run(200);
	reach(1, 8);
	run(200);
	ui_scroll_to(0);
	run(200);
	shot("yc_dm32_cp_pick");
	press(O_BACK, -1);
	run(300);
	static cp_zone_t z;
	CHECK(cp_zone(cps_img(), 1, &z) && z.n == 5 && z.ch[4] == 10 && z.ch[0] == 4 && z.ch[3] == 7);
	reach(3, 4);				// up a place
	run(200);
	press(O_SHEET, 1);
	run(200);
	CHECK(cp_zone(cps_img(), 1, &z) && z.ch[3] == 10 && z.ch[4] == 7);
	ui_scroll_to(0);
	press(2, -1);				// and the zone before the other
	run(200);
	press(O_SHEET, 0);
	run(200);
	CHECK(cp_zone(cps_img(), 0, &z) && !strcmp(z.name, "Tramping") && cp_zone(cps_img(), 1, &z) && !strcmp(z.name, "At home"));
	press(O_BACK, -1);
	press(O_BACK, -1);
	// ---- contacts, and RX groups ----
	press(4, -1);
	run(300);
	shot("yd_dm32_cp_contacts");
	press(UI_ACT0, -1);
	run(200);
	press(1, -1);
	run(200);
	type("South Island");
	press_key_done();
	run(200);
	press(3, -1);
	run(200);
	type_num("5302");
	CHECK(cps_now()->r.contacts == 5);
	shot("ye_dm32_cp_contact");
	press(O_BACK, -1);
	press(O_BACK, -1);
	press(5, -1);
	run(300);
	press(1, 1);
	run(300);
	press(3, -1);
	run(300);
	press(1, 5);
	run(200);
	press(O_BACK, -1);
	run(300);
	shot("yf_dm32_cp_group");
	press(O_BACK, -1);
	press(O_BACK, -1);
	press(1, -1);
	run(200);
	shot("yg_dm32_cp_radio");
	press(O_BACK, -1);
	run(2500);
	CHECK(ui_depth() == 2 && cps_now()->d.all == 7 && cb_count() == 1 && FC.commits == 0);
	shot("yh_dm32_cp_changes");
	// ---- into the radio ----
	press(7, -1);
	run(300);
	shot("yi_dm32_cp_ask");
	press(O_YES, -1);
	for (int i = 0; i < 200 && !(cps_job()->of && cps_job()->done); i++)
		run(20);
	shot("yj_dm32_cp_writing");
	CHECK(job_for(60000) && cps_job()->ok && FC.commits == 1 && !cps_now()->d.all && cb_count() == 2 && cb_at(0, &b) && b.reason == CBR_AFTER);
	CHECK(in_radio(3, &c) && !strcmp(c.name, "Repeater 675 up") && in_radio(10, &c) && c.rx_only && in_radio(1, &c));
	run(300);
	shot("yk_dm32_cp_written");
	// ---- somebody has been at the radio's keys meanwhile: that is said, and nothing is written until it is wanted all the same ----
	press(2, -1);
	run(200);
	press(1, 1);
	run(200);
	press(1, -1);
	run(200);
	type_any("!");
	press_key_done();
	run(200);
	press(O_BACK, -1);
	press(O_BACK, -1);
	{
		static uint8_t img[CP_SIZE];
		for (int i = 0; i < CP_BLOCKS; i++)
			memcpy(img + (uint32_t)i * CP_BLOCK, FC.img + cp_addr(i), CP_BLOCK);
		CHECK(cp_chan(img, 2, &c));
		snprintf(c.name, sizeof(c.name), "At its keys");
		cp_chan_put(img, 2, &c);
		for (int i = 0; i < CP_BLOCKS; i++)
			memcpy(FC.img + cp_addr(i), img + (uint32_t)i * CP_BLOCK, CP_BLOCK);
	}
	CHECK(cps_now()->d.all == 1);
	press(7, -1);
	run(200);
	press(O_YES, -1);
	CHECK(job_for(60000) && !cps_job()->ok && cps_job()->ask && FC.commits == 1 && cps_now()->d.all == 1 && cb_count() == 3);
	run(300);
	shot("yl_dm32_cp_changed_there");
	press(9, -1);
	CHECK(job_for(60000) && cps_job()->ok && FC.commits == 2 && in_radio(1, &c) && !strcmp(c.name, "VHF simplex!") && cb_count() == 4);
	CHECK(in_radio(2, &c) && !strcmp(c.name, "At its keys"));	// (that stays)
	run(300);
	// ---- a backup goes back whole ----
	ui_scroll_to(9999);
	run(200);
	press(6, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Backups"));
	shot("ym_dm32_cp_backups");
	CHECK(cb_at(3, &b) && b.reason == CBR_FOUND);
	press(1, (int)b.id);
	run(300);
	shot("yn_dm32_cp_backup");
	press(1, -1);
	run(300);
	shot("yo_dm32_cp_restore");
	press(O_YES, -1);
	run(200);
	CHECK(ui_depth() == 2 && job_for(60000) && cps_job()->ok && in_radio(1, &c) && !strcmp(c.name, "VHF simplex") && in_radio(2, &c) && !strcmp(c.name, "UHF simplex") && !in_radio(10, &c));
	CHECK(cps_now()->r.channels == 9 && !cps_now()->d.all && FC.commits == 3);
	// ---- as a file for an editor on a computer, and back from there: as changes, until they are written ----
	ui_scroll_to(9999);
	run(200);
	press(14, -1);
	for (int i = 0; i < 50 && !strstr(ui_toast_text(), "inbox/"); i++)
		run(100);
	CHECK(strstr(ui_toast_text(), "It is inbox/ZL1TST-"));
	run(5000);
	press(6, -1);
	run(200);
	CHECK(cb_at(1, &b) && b.channels == 10);
	press(1, (int)b.id);
	run(200);
	press(2, -1);				// one of the others, to look at
	for (int i = 0; i < 50 && !cps_now()->d.all; i++)
		run(100);
	CHECK(ui_depth() == 2 && cps_now()->r.channels == 10 && cps_now()->d.all >= 5 && FC.commits == 3);
	ui_scroll_to(9999);
	run(200);
	press(13, -1);
	run(200);
	press(O_YES, -1);
	run(700);
	CHECK(!strcmp(ui_top()->title, "Which file?"));
	{
		static inbox_ent_t in[60];
		int at = -1, k = 0;
		for (int i = 0, n = inbox_list(sim_sd, in, 60); i < n; i++) {
			at = !strncmp(in[i].name, "ZL1TST-", 7) ? k : at;
			k += !photo_is(in[i].name);
		}
		CHECK(at >= 0);
		shot("yp_dm32_cp_file");
		reach(1, at);
	}
	run(2500);
	CHECK(ui_depth() == 2 && !cps_now()->file && cps_now()->r.channels == 9 && !cps_now()->d.all && strstr(ui_toast_text(), "nothing in it"));	// (it is the radio's)
	run(5000);
	// ---- the radio is off the cable: what it had is here, and can be changed; and is there when the P4 is switched on again ----
	sim_usb = USB_NONE;
	run(3000);
	ui_scroll_to(0);
	press(1, -1);
	run(200);
	press(1, -1);
	run(200);
	type("X");
	press_key_done();
	run(200);
	press(O_BACK, -1);
	run(5000);
	CHECK(cps_now()->d.radio && cps_now()->d.all == 1 && !cps_now()->live);
	shot("yq_dm32_cp_no_radio");
	sim_usb = USB_SERIAL;
	press(O_BACK, -1);
	run(4000);
}

// ---- Tropo for the radio: builds fetched, taken from files, put on it; cut short, and gone on with --------------------------------------
#define FROM_THERE "https://github.com/cheeseoverdose/tropo/releases/latest/download/"
typedef struct { uint8_t *img; uint32_t n; char git[9], bin[40], js[44], says[900], sums[300]; } made_t;
static made_t made[6];
static void hex32(char *t, const void *b, size_t n)
{
	uint8_t s[32];
	sha256_t h;
	sha256_begin(&h);
	sha256_add(&h, b, n);
	sha256_end(&h, s);
	for (int i = 0; i < 32; i++)
		sprintf(t + 2 * i, "%02x", s[i]);
}
static made_t *make_build(int k, const char *git, uint32_t n, uint32_t when, const char *subject)	// ... as a release has it
{
	made_t *m = &made[k];
	char a[65], b[65], bin[40], js[44];
	free(m->img);
	m->img = malloc(n);
	m->n = n;
	fake_stub_image(m->img, n, git, 40u + (uint32_t)k);
	snprintf(m->git, sizeof(m->git), "%s", git);
	snprintf(bin, sizeof(bin), "tropo-dm32-%.7s.bin", git);
	snprintf(js, sizeof(js), "tropo-dm32-%.7s.json", git);
	memcpy(m->bin, bin, sizeof(bin));
	memcpy(m->js, js, sizeof(js));
	hex32(a, m->img, n);
	snprintf(m->says, sizeof(m->says), "{\n \"format\": \"rfoundry-release/1\",\n \"board\": \"dm32\",\n \"version\": \"tropo-20261228-%.7s\",\n \"git\": \"%s\",\n"
		 " \"image\": {\"file\": \"%s\", \"size\": %u, \"sha256\": \"%s\", \"base\": 50380800},\n \"codec\": {\"included\": false, \"slot\": 51281920},\n"
		 " \"tropo\": {\"tag\": \"tropo-20261228-%.7s\", \"subject\": \"%s\", \"committed\": %u}\n}\n", git, git, bin, (unsigned)n, a, git, subject, (unsigned)when);
	hex32(b, m->says, strlen(m->says));
	snprintf(m->sums, sizeof(m->sums), "%s  codeplug-editor-%.7s.tar.gz\n%s  %s\n%s  %s\n", b, git, a, bin, b, js);
	return m;
}
static void release(const made_t *m)		// it is the newest there
{
	static made_t *was;
	if (was) {
		char url[200];
		snprintf(url, sizeof(url), FROM_THERE "%s", was->bin);
		sim_web_put(url, NULL, 0);
		snprintf(url, sizeof(url), FROM_THERE "%s", was->js);
		sim_web_put(url, NULL, 0);
	}
	was = (made_t *)m;
	if (!m)
		return;
	char url[200];
	sim_web_put(FROM_THERE "SHA256SUMS", m->sums, strlen(m->sums));
	snprintf(url, sizeof(url), FROM_THERE "%s", m->bin);
	sim_web_put(url, m->img, m->n);
	snprintf(url, sizeof(url), FROM_THERE "%s", m->js);
	sim_web_put(url, m->says, strlen(m->says));
}
static void in_inbox(const char *name, const void *b, size_t n)
{
	char p[300];
	snprintf(p, sizeof(p), "%s/inbox", sim_sd);
	mkdir(p, 0775);
	snprintf(p, sizeof(p), "%s/inbox/%s", sim_sd, name);
	FILE *f = fopen(p, "wb");
	CHECK(f && fwrite(b, 1, n, f) == n);
	if (f)
		fclose(f);
}
static bool fw_for(int ms)			// until it is over
{
	for (; ms > 0 && fw_job()->going; ms -= 100)
		run(100);
	run(300);
	return !fw_job()->going;
}
static bool fw_step_is(const char *step, int done, int ms)	// until it is at that
{
	for (; ms > 0 && fw_job()->going && !(strstr(fw_job()->step, step) && fw_job()->done >= done); ms -= 12)
		run(12);
	return fw_job()->going && strstr(fw_job()->step, step);
}
static void pick_file(const char *name)
{
	static inbox_ent_t in[80];
	int at = -1, k = 0;
	for (int i = 0, n = inbox_list(sim_sd, in, 80); i < n; i++) {
		at = !strcmp(in[i].name, name) ? k : at;
		k += !photo_is(in[i].name);
	}
	CHECK(at >= 0);
	reach(1, at);
}
static void reach_more(int id)			// the app's last tab, and a page from it
{
	press(O_TAB, 4);
	run(200);
	reach(id, -1);
	run(300);
}
static void test_dm32_firmware(void)
{
	int x, y;
	fb_t f;
	char git[9];
	dm_fw_t r;
	net_view_t nv;
	bool newest;
	reach_more(12);
	run(400);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Firmware") && !fb_count() && !fw_can() && !fw_looked(&newest) && !strcmp(dm_now()->firmware, "bde55720"));
	shot("z0_dm32_firmware");
	// ---- fetched: without Wi-Fi it says so; then the newest there is ----
	net_view(&nv);
	const int mode = nv.mode;
	net_mode(NET_OFF);
	run(2500);
	make_build(0, "7ec4012a", 517123, 1798441200, "GPS: the North Island\xE2\x80\x99s names, bigger");
	make_build(1, "90c2d11b", 498700, 1798452000, "Satellites: Doppler every second");
	release(&made[0]);
	reach(2, -1);
	run(200);
	CHECK(!fw_job()->going && strstr(ui_toast_text(), "isn't on the internet"));
	run(4000);
	sim_nets[0] = (wifi_net_t){ "Hut", -66, WA_OPEN };
	sim_nnets = 1;
	net_mode(NET_WIFI);
	net_join("Hut", "");
	for (int i = 0; i < 300 && !net_up(); i++)
		run(100);
	CHECK(net_up());
	reach(2, -1);
	run(24);
	CHECK(fw_job()->going && fw_job()->what == FJ_FETCH && ui_find(5, -1, &x, &y));
	CHECK(fw_step_is("Fetching", 200, 20000));
	shot("z1_dm32_fw_fetching");
	CHECK(fw_for(60000) && fw_job()->ok && strstr(fw_job()->say, "7ec4012a") && fb_count() == 1 && fb_at(0, &f) && !strcmp(f.git, "7ec4012a") && !f.file && f.bytes == 517123);
	CHECK(fw_looked(&newest) && newest);
	shot("z2_dm32_fw_newer");
	reach(2, -1);				// once more: there is nothing newer
	CHECK(fw_for(20000) && fw_job()->ok && strstr(fw_job()->say, "nothing newer") && fb_count() == 1);
	// what comes can be wrong: another radio's, spoilt, cut off, too big, nonsense
	{
		char *p;
		for (int k = 0; k < 7; k++) {
			made[5] = made[1];
			made[5].img = malloc(made[5].n);
			memcpy(made[5].img, made[1].img, made[5].n);
			char a[65];
			if (k == 0 && (p = strstr(made[5].says, "dm32\"")))
				memcpy(p, "gd88", 4);
			if (k == 1)
				made[5].img[100000] ^= 1;
			if (k == 2 && (p = strstr(made[5].says, "\"included\": false")))
				memcpy(p + 12, "true ", 5);
			if (k == 3)
				snprintf(made[5].sums, sizeof(made[5].sums), "<html>No</html>");
			if (k == 0 || k == 2 || k == 4) {	// (with the right checks all the same)
				hex32(a, made[5].says, strlen(made[5].says));
				p = strstr(made[5].sums, made[5].js);
				if (p && k != 4)
					memcpy(p - 66, a, 64);
				else if (p)
					p[-10] ^= 1;
			}
			release(&made[5]);
			sim_web_cut = k == 5 ? 90000 : 0;
			if (k == 6)
				release(NULL), sim_web_put(FROM_THERE "SHA256SUMS", made[1].sums, strlen(made[1].sums));
			CHECK(!fw_fetch() && fw_for(200000) && fw_job()->ok == (k == 5));
			if (k != 5)
				CHECK(fb_count() == 1 && fw_job()->say[0]);
			if (k == 1)
				shot("z3_dm32_fw_spoilt");
			free(made[5].img);
			made[5].img = NULL;
			if (k == 5) {			// (cut off once it is fetched again, and there)
				CHECK(fb_count() == 2 && fb_at(0, &f) && !strcmp(f.git, "90c2d11b"));
				fb_delete("90c2d11b");
				run(1000);
				CHECK(fb_count() == 1);
			}
		}
		release(&made[1]);
		sim_web_stands = true;			// nothing more comes: it is stopped
		CHECK(!fw_fetch());
		run(1000);
		CHECK(fw_job()->going && ui_find(5, -1, &x, &y));
		press(5, -1);
		CHECK(fw_for(3000) && !fw_job()->ok && strstr(fw_job()->say, "Stopped"));
		sim_web_stands = false;
	}
	net_forget("Hut");
	net_mode(mode);
	run(4000);
	sim_nnets = sim_joins = 0;
	// ---- out of inbox/: with what goes with it ----
	in_inbox(made[1].bin, made[1].img, made[1].n);
	reach(3, -1);
	run(700);
	CHECK(!strcmp(ui_top()->title, "Which build?"));
	shot("z4_dm32_fw_file");
	pick_file(made[1].bin);
	CHECK(fw_for(9000) && !fw_job()->ok && strstr(fw_job()->say, ".json") && fb_count() == 1);
	run(300);
	ui_scroll_to(0);
	shot("z4_dm32_fw_no_json");
	in_inbox(made[1].js, made[1].says, strlen(made[1].says));
	reach(3, -1);
	run(700);
	pick_file(made[1].bin);
	CHECK(fw_for(9000) && fw_job()->ok && fb_count() == 2 && fb_at(0, &f) && !strcmp(f.git, "90c2d11b") && f.file && ui_depth() == 2);
	ui_scroll_to(0);
	run(200);
	shot("z5_dm32_fw_two");
	// ---- the older one is put on it, from the list ----
	reach(4, 1);
	run(300);
	shot("z6_dm32_fw_build");
	press(O_SHEET, 0);
	run(300);
	shot("z7_dm32_fw_ask");
	press(O_YES, -1);
	run(24);
	CHECK(fw_job()->going && fw_job()->what == FJ_INSTALL);
	const int backups = cb_count();
	bool kept = false;			// (that is over in no time when the radio's was just being looked at, and is as it was)
	for (int i = 0; i < 400 && fw_job()->going && !kept && !strstr(fw_job()->step, "Making"); i++) {
		kept = strstr(fw_job()->step, "codeplug") != NULL;
		if (!kept)
			run(24);
	}
	if (kept)
		shot("z8_dm32_fw_backup");
	CHECK(fw_step_is("Making", 3, 60000) && fw_holds());
	run(100);
	shot("z9_dm32_fw_loading");
	CHECK(fw_step_is("Writing", 40, 60000) && dm_now()->state != DM_READY && !ui_find(5, -1, &x, &y) && fw_half(git) && !strcmp(git, "7ec4012a"));
	run(200);
	shot("za_dm32_fw_writing");
	// the page is left, and the app: it goes on, and the port stays on until it is over
	press(O_TAB, 0);
	run(700);
	shot("zb_dm32_fw_meanwhile");
	press(O_TAB, 1);
	run(500);
	apps_open();
	run(1500);
	CHECK(!dm32_app_up() && dm32_app_linked() && sim_usb_on && fw_job()->going);
	shot("zc_apps_meanwhile");
	CHECK(fw_for(200000) && fw_job()->ok && !fw_job()->warn && !strcmp(FK.git, "7ec4012a") && fake_stub_whole() && !FS.wrong && !FS.hasty && FS.starts == 1);
	run(3000);
	CHECK(!dm32_app_linked() && !sim_usb_on && !fw_half(git));
	press(1, 1);
	run(6000);
	CHECK(dm32_app_ready() && !strcmp(dm_now()->firmware, "7ec4012a"));
	CHECK(cb_count() >= backups);
	reach_more(12);
	run(300);
	CHECK(fw_job()->ok && strstr(fw_job()->say, "The radio runs 7ec4012a now"));
	shot("zd_dm32_fw_done");
	// ---- the newest, by its button; stopped before anything is written; then whole ----
	reach(1, -1);
	run(200);
	press(O_YES, -1);
	CHECK(fw_step_is("Making", 2, 60000));
	press(5, -1);
	CHECK(fw_for(60000) && !fw_job()->ok && strstr(fw_job()->say, "Stopped") && !strcmp(FK.git, "7ec4012a"));
	run(3000);
	// (its codeplug is as the newest backup already: none more is kept)
	FK.bat_pct = 12;
	run(70000);
	reach(1, -1);
	run(200);
	CHECK(!fw_job()->going && strstr(ui_toast_text(), "Charge the radio first"));
	FK.bat_pct = 76;
	run(70000);
	// ---- cut short: the cable is out for longer than it waits. The radio waits, and says so wherever a radio is looked for ----
	reach(1, -1);
	run(200);
	press(O_YES, -1);
	CHECK(fw_step_is("Writing", 30, 90000));
	sim_usb = USB_NONE;
	run(20000);
	CHECK(fw_job()->going && fw_job()->quiet);
	shot("ze_dm32_fw_quiet");
	CHECK(fw_for(200000) && !fw_job()->ok && FS.in);
	run(200);
	shot("zf_dm32_fw_cut");
	sim_usb = USB_SERIAL;
	run(12000);
	CHECK(fw_waits() && fw_half(git) && !strcmp(git, "90c2d11b") && dm_now()->state != DM_READY);
	press(O_BACK, -1);
	reach_more(12);
	run(300);
	shot("zg_dm32_fw_waits");
	press(O_TAB, 0);
	run(300);
	shot("zh_dm32_waits");
	reach_more(12);
	run(300);
	press(7, -1);
	run(300);
	shot("zi_dm32_fw_go_on");
	press(O_YES, -1);
	CHECK(fw_for(200000) && fw_job()->ok && !strcmp(FK.git, "90c2d11b") && fake_stub_whole() && !FS.wrong && !FS.hasty && !fw_half(git) && !fw_waits());
	run(300);
	shot("zj_dm32_fw_newest");
	// ---- an old Tropo that can't give its codeplug, and one that can't be left ----
	press(O_BACK, -1);
	{
		char *p = strstr(FK.features, "CPS_FAST,");
		CHECK(p != NULL);
		if (p)
			memcpy(p, "CPS_SLOW", 8);
		sim_usb = USB_NONE;
		run(1500);
		sim_usb = USB_SERIAL;
		run(9000);
		CHECK(dm32_app_ready() && !dm32_cps_can());
		reach_more(12);
		run(300);
		CHECK(!fw_install("7ec4012a") && fw_for(200000) && fw_job()->ok && !strcmp(FK.git, "7ec4012a"));
		FS.none = true;
		CHECK(!fw_install("90c2d11b") && fw_for(60000) && !fw_job()->ok && strstr(fw_job()->say, "update mode"));
		run(300);
		ui_scroll_to(0);
		shot("zk_dm32_fw_cannot");
		FS.none = false;
		p = strstr(FK.features, "CPS_SLOW,");
		if (p)
			memcpy(p, "CPS_FAST", 8);
	}
	// ---- three stay ----
	for (int k = 2; k < 5; k++) {
		const char *const g[3] = { "aaaa1111", "bbbb2222", "cccc3333" };
		make_build(k, g[k - 2], 70000, 1798460000u + 60u * (uint32_t)k, "Another");
		in_inbox(made[k].bin, made[k].img, made[k].n);
		in_inbox(made[k].js, made[k].says, strlen(made[k].says));
		CHECK(!fw_take(made[k].bin) && fw_for(9000) && fw_job()->ok && fb_count() <= FB_KEEP);
	}
	CHECK(fb_count() == 3 && fb_get("7ec4012a", NULL) && fb_get("cccc3333", NULL) && fb_get("bbbb2222", NULL) && !fb_get("90c2d11b", NULL));	// (the radio's own stays)
	reach(4, 1);
	run(200);
	press(O_SHEET, 1);
	run(200);
	press(O_YES, -1);
	run(1500);
	CHECK(fb_count() == 2 && !fb_get("bbbb2222", NULL));
	// ---- and the P4 is switched off in the middle of one: what is left is gone on with after that (more in --again) ----
	CHECK(!fw_install("cccc3333") && fw_step_is("Writing", 5, 90000));
	sim_usb = USB_NONE;
	CHECK(fw_for(200000) && !fw_job()->ok);
	dm32_fw(&r);
	CHECK(FS.in && fw_half(git) && !strcmp(git, "cccc3333") && r.left == DMFL_WAITS);
	CHECK(host_kv_file("/tmp/p4fw.bin", "dmfw", false));	// (for the next start)
	sim_usb = USB_SERIAL;
	run(12000);
	CHECK(fw_waits());
	reach(8, -1);
	run(300);
	shot("zl_dm32_fw_as_it_is");
	press(O_NO, -1);
	run(200);
	reach(7, -1);
	run(200);
	press(O_YES, -1);
	CHECK(fw_for(200000) && fw_job()->ok && !strcmp(FK.git, "cccc3333") && fake_stub_whole() && !FS.wrong && !FS.hasty);
	snprintf(FK.git, sizeof(FK.git), "bde55720");
	press(O_BACK, -1);
	release(NULL);
	for (int k = 0; k < 6; k++) {
		free(made[k].img);
		made[k].img = NULL;
	}
}

// ---- Its contour map: fetched, loaded, cut short and gone on with, taken off --------------------------------------------------------------
static uint8_t *a_topo(uint32_t n, uint32_t s)		// a small one, as Tropo's tools/gen_topo.py makes them: from malloc
{
	uint8_t *b = malloc(n);
	for (uint32_t i = 0; i < n; i++) {
		s = s * 1103515245u + 12345u;
		b[i] = (uint8_t)(i % 7 ? i >> 6 : s >> 16);
	}
	memset(b, 0, 64);
	memcpy(b, "TNTP\x01\x0A", 6);
	b[20] = b[21] = 3;
	dl_p32(b + 24, n);
	dl_p32(b + 32, 0x9000);
	memcpy(b + 0x9000, "TNTP still here.", 16);
	dl_p32(b + 40, cp_crc(b, 64 + 36));
	dl_p32(b + 28, cp_crc(b, n));
	return b;
}
static bool topo_for(int ms)			// until it is over
{
	for (; ms > 0 && (dm_topo_busy() || ui_find(5, -1, &(int){ 0 }, &(int){ 0 })); ms -= 100)
		run(100);
	run(400);
	return !dm_topo_busy();
}
static void test_dm32_topo(void)
{
	static const char *const url = "https://raw.githubusercontent.com/cheeseoverdose/tropo-pi/main/pi/maps/north-island.topo";
	const uint32_t n = 40 * 4096 - 900;
	uint8_t *const m = a_topo(n, 3), *const old = a_topo(n, 4);
	char p[300];
	int x, y;
	dm_topo_t t;
	net_view_t nv;
	snprintf(p, sizeof(p), "%s/maps/north-island.topo", sim_sd);
	remove(p);
	reach_more(13);
	run(700);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Contour map") && !dm_topo_busy() && ui_find(2, -1, &x, &y) && !ui_find(30, -1, &x, &y));
	shot("zm_dm32_topo_none");
	// fetched: what comes may be spoilt, and is the right one then
	net_view(&nv);
	sim_nets[0] = (wifi_net_t){ "Hut", -66, WA_OPEN };
	sim_nnets = 1;
	net_mode(NET_WIFI);
	net_join("Hut", "");
	for (int i = 0; i < 300 && !net_up(); i++)
		run(100);
	m[70000] ^= 1;
	sim_web_put(url, m, n);
	reach(2, -1);
	CHECK(topo_for(60000));
	run(3000);
	shot("zn_dm32_topo_spoilt");
	CHECK(!ui_find(30, -1, &x, &y) && access(p, F_OK));
	m[70000] ^= 1;
	reach(2, -1);
	CHECK(topo_for(60000));
	run(3000);
	CHECK(ui_find(30, -1, &x, &y) && ui_find(31, -1, &x, &y) && !access(p, F_OK));
	// again: the new one takes the old one's place (a FAT card's rename doesn't do that by itself). It hangs up once on the way; Tropo for
	// the radio isn't fetched at the same time, and can be after it
	sim_web_cut = 60000;
	reach(2, -1);
	run(100);
	const char *const no = fw_fetch();
	CHECK(dm_topo_fetches() && webtask_lent() && no && strstr(no, "contour map"));
	CHECK(topo_for(60000));
	run(3000);
	CHECK(!dm_topo_fetches() && !webtask_lent() && ui_find(30, -1, &x, &y) && !access(p, F_OK) && !sim_web_cut);
	// the browser was used just before, and is closed while it comes: that is nothing to it
	{
		web_view_t w;
		ui_app(&app_web);
		run(1500);
		webtask_view(&w);
		CHECK(w.state == WT_UP);
		ui_app(&app_dm32);
		run(500);
		if (strcmp(ui_top()->title, "Contour map"))
			reach_more(13);
		run(500);
		remove(p);
		reach(2, -1);
		run(60);
		CHECK(dm_topo_fetches() && webtask_lent());
		CHECK(web_make_room());
		webtask_view(&w);
		CHECK(w.state == WT_OFF && dm_topo_fetches() && webtask_lent() && !web_make_room());
		CHECK(topo_for(60000));
		run(3000);
		CHECK(!dm_topo_fetches() && !webtask_lent() && ui_find(30, -1, &x, &y) && !access(p, F_OK));
	}
	// stopped on the way: the one that is there stays
	sim_web_stands = true;
	reach(2, -1);
	run(300);
	shot("zna_dm32_topo_fetching");
	reach(5, -1);
	CHECK(topo_for(5000) && !webtask_lent());
	sim_web_stands = false;
	shot("znb_dm32_topo_stopped");
	run(1000);
	CHECK(ui_find(30, -1, &x, &y) && !access(p, F_OK));
	sim_web_put(url, NULL, 0);
	net_forget("Hut");
	net_mode(nv.mode);
	run(3000);
	sim_nnets = sim_joins = 0;
	// what does the radio have? Then it is loaded; other things go on meanwhile, and the page and the app can be left
	reach(30, -1);
	CHECK(topo_for(60000));
	dm32_topo(&t);
	CHECK(t.state == DMTPS_DONE && t.on_radio == DMTPM_NONE && t.blocks == 40);
	shot("zo_dm32_topo_looked");
	reach(31, -1);
	run(200);
	shot("zp_dm32_topo_ask");
	press(O_YES, -1);
	for (int i = 0; i < 4000 && (dm32_topo(&t), !(t.blocks && t.done >= 12 && t.done < 40)); i++)
		run(24);
	run(100);
	shot("zq_dm32_topo_loading");
	CHECK(dm_topo_busy() && cps_can() && fw_can());
	press(O_TAB, 4);
	run(300);
	shot("zr_dm32_more_topo");
	press(O_TAB, 0);
	run(1500);
	CHECK(dm32_app_ready() && dm_topo_busy());
	apps_open();
	run(3000);
	CHECK(!dm32_app_up() && dm32_app_linked() && sim_usb_on && dm_topo_busy());
	// the cable comes out; then it goes on from there
	sim_usb = USB_NONE;
	run(4000);
	dm32_topo(&t);
	CHECK(!dm_topo_busy() && t.state == DMTPS_FAILED && !dm32_app_linked() && memcmp(FC.img + 0xB0000, "TNTP", 4));
	CHECK(t.on_radio == DMTPM_PART && t.have >= 12 && t.have < 40);
	sim_usb = USB_SERIAL;
	press(1, 1);
	run(9000);
	reach_more(13);
	run(700);
	shot("zs_dm32_topo_cut");
	const int blocks = FC.blocks;
	reach(31, -1);
	run(200);
	press(O_YES, -1);
	CHECK(topo_for(200000));
	dm32_topo(&t);
	CHECK(t.state == DMTPS_DONE && t.on_radio == DMTPM_WHOLE && !memcmp(FC.img + 0xB0000, m, n) && FC.blocks - blocks < 32);
	ui_scroll_to(0);
	run(200);
	shot("zt_dm32_topo_done");
	// another map in the radio, and callsigns that need the room: not without being asked
	memcpy(FC.img + 0xB0000, old, n);
	memcpy(FC.img + 0x50000, "IdC\0\x01", 5);
	dl_p32(FC.img + 0x50008, 212345);
	dl_p32(FC.img + 0x5000C, 0x200000);
	reach(31, -1);
	run(200);
	press(O_YES, -1);
	CHECK(topo_for(200000));
	dm32_topo(&t);
	CHECK(t.state == DMTPS_FAILED && t.database && !memcmp(FC.img + 0xB0000, old, n));
	ui_scroll_to(0);
	run(200);
	shot("zu_dm32_topo_database");
	press(6, -1);
	run(200);
	press(O_YES, -1);
	CHECK(topo_for(200000) && !memcmp(FC.img + 0xB0000, m, n));
	reach(4, -1);
	run(200);
	press(O_YES, -1);
	CHECK(topo_for(60000));
	dm32_topo(&t);
	CHECK(t.state == DMTPS_DONE && t.on_radio == DMTPM_NONE && memcmp(FC.img + 0xB0000, "TNTP", 4));
	memset(FC.img + 0x50000, 0xFF, 64);
	run(200);
	ui_scroll_to(0);
	run(200);
	shot("zv_dm32_topo_off");
	// stopped (only the map's head is gone from it: without the rest it would be over at once)
	memset(FC.img + 0xB0000, 0xFF, n);
	reach(31, -1);
	run(200);
	press(O_YES, -1);
	for (int i = 0; i < 4000 && (dm32_topo(&t), !(t.state == DMTPS_GOES && t.blocks && t.done >= 1)); i++)
		run(24);
	reach(5, -1);
	CHECK(topo_for(5000));
	dm32_topo(&t);
	CHECK(t.state == DMTPS_FAILED && strstr(t.why, "Stopped"));
	press(O_BACK, -1);
	free(m);
	free(old);
}

// ---- In its update mode: a radio that doesn't start is given all of it, its codec too --------------------------------------------------------
static bool keys_until(bool (*so)(void), int ms)	// somebody has the radio in his hands meanwhile, and does what the page says
{
	static int again = -1;
	static uint32_t at;
	for (; ms > 0 && !so(); ms -= 24) {
		run(24);
		const int k = fw_keys();
		if (k < 0)
			again = -1;
		else if (k != again) {
			again = k;
			FK.on = FS.loader = false;
			at = FK.ms + 4000;
		}
		if (at && FK.ms >= at && sim_usb == USB_SERIAL) {
			at = 0;
			fake_loader_on();
		}
	}
	return so();
}
static bool so_over(void) { return !fw_job()->going; }
static bool so_writes(void) { return fw_job()->step && strstr(fw_job()->step, "Writing") && fw_job()->done > 300; }
static bool so_wipes(void) { return fw_job()->step && strstr(fw_job()->step, "Making room"); }
static bool so_again(void) { return fw_keys() > 0; }
static void test_dm32_keys(void)
{
	int x, y;
	uint32_t n;
	fw_codec_t c;
	fb_t f;
	char git[9];
	reach_more(12);
	run(700);
	// what the installations before this one have left: a copy of the radio's codec
	CHECK(fw_codec(&c) && c.radio && c.tag == 49 && c.n == 95748);
	reach(9, -1);
	run(500);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "In its update mode") && ui_find(12, -1, &x, &y) && ui_find(10, -1, &x, &y));
	shot("zw_dm32_keys");
	reach(10, -1);
	run(300);
	CHECK(fb_at(1, &f));
	press(O_SHEET, 1);
	run(300);
	// the radio doesn't start: something is wrong in its program
	fake_stub_whole();
	FS.flash[FS_APP + 0x5000] ^= 4;
	FK.on = FK.tropo = false;
	run(9000);
	reach(12, -1);
	run(300);
	shot("zwa_dm32_keys_ask");
	press(O_YES, -1);
	run(9000);
	CHECK(fw_job()->going && fw_job()->what == FJ_UPDATE && !fw_keys() && ui_find(5, -1, &x, &y) && fw_holds());
	shot("zwb_dm32_keys_waits");
	press(5, -1);				// stopped: nothing has changed
	CHECK(fw_for(9000) && !fw_job()->ok && strstr(fw_job()->say, "Stopped") && !FS.wiped && !fw_half(git));
	reach(12, -1);
	run(300);
	press(O_YES, -1);
	CHECK(keys_until(so_wipes, 60000) && fw_half(git) && !strcmp(git, f.git));
	shot("zwc_dm32_keys_wipes");
	CHECK(keys_until(so_writes, 90000) && !ui_find(5, -1, &x, &y));
	shot("zwd_dm32_keys_writes");
	press(O_TAB, 0);
	run(500);
	shot("zwe_dm32_keys_meanwhile");
	// the cable comes out: it has to be done once more, and the page says so
	sim_usb = USB_NONE;
	run(3000);
	press(O_TAB, 4);
	run(500);
	sim_usb = USB_SERIAL;
	run(3000);
	CHECK(so_again());
	shot("zwf_dm32_keys_more");
	reach(12, -1);
	run(300);
	reach(9, -1);
	run(300);
	ui_scroll_to(0);
	run(200);
	shot("zwg_dm32_keys_again");
	press(O_TAB, 0);
	run(300);
	shot("zwh_dm32_keys_radio");
	// given up: the radio has no whole program now, and that is said wherever a radio is looked for, after the P4's next start too
	fw_stop();
	run(700);
	CHECK(!fw_job()->going && fw_empty() && fw_half(git));
	dm_fw_start();				// (what is kept says so too)
	CHECK(fw_empty() && fw_half(git));
	shot("zwi_dm32_empty");
	reach_more(12);
	run(500);
	shot("zwj_dm32_fw_empty");
	press(9, -1);
	run(500);
	reach(12, -1);
	run(300);
	press(O_YES, -1);
	CHECK(keys_until(so_over, 400000) && fw_job()->ok && !fw_job()->warn && strstr(fw_job()->say, f.git) && strstr(fw_job()->say, "dm32-049") && strstr(fw_job()->say, "is right"));
	CHECK(!strcmp(FK.git, f.git) && fake_loader_whole() && !fw_empty() && !fw_half(git) && !strcmp(fake_stub_codec(), "dm32-049"));
	ui_scroll_to(0);
	run(300);
	shot("zwk_dm32_keys_done");
	// its maker's file: one that isn't, one that isn't known, and one that is. A radio without a codec says so, and is given that one
	n = 700000;
	uint8_t *const b = calloc(1, n);
	memcpy(b, "MZ", 2);
	in_inbox("setup.bin", b, n);
	reach(11, -1);
	run(700);
	CHECK(!strcmp(ui_top()->title, "Which file?"));
	shot("zwl_dm32_codec_file");
	pick_file("setup.bin");
	CHECK(fw_for(9000) && !fw_job()->ok && strstr(fw_job()->say, "isn't a firmware file") && fw_codec(&c) && c.radio);
	memcpy(b, "BFUV32-V2", 9);
	in_inbox("DM32.01.01.077.bin", b, n);
	reach(11, -1);
	run(700);
	pick_file("DM32.01.01.077.bin");
	CHECK(fw_for(9000) && !fw_job()->ok && strstr(fw_job()->say, "not one that Tropo knows"));
	run(200);
	ui_scroll_to(0);
	shot("zwm_dm32_codec_unknown");
	free(b);
	const uint8_t *const m = fake_maker_file(47, 12, &n);
	in_inbox("DM32.01.01.047.bin", m, n);
	reach(11, -1);
	run(700);
	pick_file("DM32.01.01.047.bin");
	CHECK(fw_for(9000) && fw_job()->ok && fw_codec(&c) && !c.radio && c.tag == 47 && strstr(c.name, "047"));
	run(200);
	ui_scroll_to(0);
	shot("zwn_dm32_codec_there");
	press(O_BACK, -1);
	memset(FS.flash + FS_CODEC, 0xFF, 4096);
	sim_usb = USB_NONE;
	run(1500);
	sim_usb = USB_SERIAL;
	run(9000);
	CHECK(dm32_app_ready() && !dm_now()->codec[0]);
	ui_scroll_to(0);
	run(200);
	shot("zwo_dm32_no_codec");
	reach(9, -1);
	run(500);
	reach(12, -1);
	run(300);
	shot("zwp_dm32_keys_ask_ready");
	press(O_YES, -1);
	CHECK(keys_until(so_over, 400000) && fw_job()->ok && !fw_job()->warn && !strcmp(fake_stub_codec(), "dm32-047") && !strcmp(dm_now()->codec, "dm32-047"));
	press(O_BACK, -1);
	press(O_BACK, -1);
	hrc_also = NULL;
}

// ... and in the random runs: builds that come and go, on a cable that loses things, with a radio that is switched off in the middle
static void wild_topo(void)			// ... and its contour map
{
	static const char *const url = "https://raw.githubusercontent.com/cheeseoverdose/tropo-pi/main/pi/maps/north-island.topo";
	static uint8_t *m;
	static uint32_t n;
	char p[300];
	snprintf(p, sizeof(p), "%s/maps/north-island.topo", sim_sd);
	switch (rnd(9)) {
	case 0: case 1: case 2:			// onto its page, with the radio there or not
		ui_app(&app_dm32);
		if (rnd(4)) {
			FK.on = FK.tropo = true;
			sim_usb = USB_SERIAL;
		}
		run(rnd(2) ? 9000 : 300);
		dm_show(dm_topo_open);
		break;
	case 3: case 4: {			// the file on the card: another one, a spoilt one, half of one, or none
		free(m);
		n = 0xA000u + rnd(rnd(4) ? 0x20000u : 0x200000u);
		m = a_topo(n, rnd(4));
		if (rnd(6) == 0)
			m[rnd(n)] ^= 8;
		sim_web_put(url, rnd(5) ? m : NULL, n);
		remove(p);
		FILE *f = rnd(4) ? fopen(p, "wb") : NULL;
		if (f) {
			fwrite(m, 1, rnd(6) ? n : rnd(n), f);
			fclose(f);
		}
		break;
	}
	case 5:					// what the radio has: nothing, some of it, another one, and callsigns beside it
		if (!FC.img)
			break;
		if (rnd(3) == 0)
			memset(FC.img + 0xB0000, 0xFF, 0x640000);
		if (m && n < 0x640000 && rnd(3) == 0)
			memcpy(FC.img + 0xB0000, m, rnd(2) ? n : rnd(n));
		memset(FC.img + 0x50000, 0xFF, 64);
		if (rnd(3) == 0) {
			memcpy(FC.img + 0x50000, "IdC\0\x01", 5);
			dl_p32(FC.img + 0x50008, rnd(300000));
			dl_p32(FC.img + 0x5000C, rnd(2) ? 0x20000 : 0x200000);
		} else if (rnd(3) == 0) {
			memcpy(FC.img + 0x50000, "IdN", 3);
			FC.img[0x50003] = (uint8_t)(0x4B + rnd(60));
			dl_p32(FC.img + 0x50008, rnd(60000));
		}
		break;
	case 6:					// what is on it is pressed, whatever it is
	case 7:
		if (ui_top() && !strcmp(ui_top()->title, "Contour map")) {
			static const int id[] = { 2, 30, 31, 31, 31, 4, 5, 6 };
			const int k = id[rnd(8)];
			int x, y;
			ui_scroll_to(0);
			run(60);
			if (ui_find(k, -1, &x, &y)) {
				press(k, -1);
				run(100);
				if (ui_find(O_YES, -1, &x, &y))
					press(O_YES, -1);
				run((int)rnd(rnd(3) ? 60000 : 2000));
			}
		}
		break;
	default:
		sim_web_cut = rnd(5) ? 0 : 1 + (int)rnd(100000);
		sim_web_stands = rnd(9) == 0;
		break;
	}
}
static void wild_fw(void)
{
	static made_t *m;
	char g[9];
	fb_t b;
	switch (rnd(13)) {
	case 0: case 1: case 2:			// onto its page, with the radio there or not
		ui_app(&app_dm32);
		if (rnd(3)) {
			FK.on = FK.tropo = true;
			FS.deaf = false;
			sim_usb = USB_SERIAL;
		}
		run(rnd(2) ? 9000 : 300);
		dm_show(dm_fw_open);
		break;
	case 3: case 4:				// a build in inbox/, or what somebody takes for one
		snprintf(g, sizeof(g), "%08x", (unsigned)(0x10000000u + rnd(0xE000000u)));
		m = make_build((int)rnd(3), g, 0x10000u + rnd(rnd(2) ? 0x6000u : 0xCC000u), 1798441200u + rnd(900000), rnd(3) ? "Something new, and rather more of it than fits on one line here" : "");
		if (rnd(6) == 0)
			m->img[rnd(m->n)] ^= 4;
		if (rnd(6) == 0)
			m->says[rnd((unsigned)strlen(m->says))] = (char)(1 + rnd(255));
		in_inbox(m->bin, m->img, rnd(9) ? m->n : rnd(m->n));
		in_inbox(m->js, m->says, strlen(m->says));
		(void)fw_take(m->bin);
		run((int)rnd(2000));
		break;
	case 5:					// ... or it is the newest there is
		if (m && m->img)
			release(rnd(9) ? m : NULL);
		sim_web_cut = rnd(5) ? 0 : 1 + (int)rnd(600000);
		sim_web_stands = rnd(9) == 0;
		(void)fw_fetch();
		run((int)rnd(rnd(2) ? 5000 : 200));
		break;
	case 6: case 7:
		if (fb_count() && fb_at((int)rnd((unsigned)fb_count()), &b)) {
			if (rnd(3)) {
				(void)fw_install(b.git);
			} else {			// in its update mode, with somebody who does as he is told, or doesn't
				FS.lost = FS.spoilt = rnd(3) ? 0 : (int)rnd(5);
				(void)fw_update(b.git);
				run((int)rnd(9000));
				if (rnd(4))
					fake_loader_on();
				FS.twice = (int)rnd(3);
				FS.shut = rnd(9) == 0;
				FS.who = rnd(9) ? NULL : "BF1801-V1";
			}
		}
		run((int)rnd(rnd(3) ? 30000 : 3000));
		break;
	case 8:
		FS.lost = rnd(3) ? 0 : (int)rnd(300);
		FS.spoilt = rnd(3) ? 0 : (int)rnd(300);
		FS.bad_writes = rnd(4) ? 0 : (int)rnd(5);
		FS.no = (uint8_t)(rnd(9) ? 0 : 0x0B + rnd(5));
		FS.none = rnd(12) == 0;
		FS.drops = rnd(9) == 0;
		FS.busy = rnd(5) ? 0 : (int)rnd(40);
		FS.dark = rnd(20) == 0;
		FS.echo = rnd(20) == 0;
		FS.deaf = rnd(9) == 0;
		break;
	case 9:
		if (fw_keys() >= 0 && rnd(3))
			fake_loader_on();
		else if (rnd(4) == 0)
			(void)fw_codec_take(m ? m->bin : "none.bin");
		else
			rnd(2) ? fw_stop() : (void)fw_restart();
		run((int)rnd(rnd(3) ? 3000 : 60000));
		break;
	case 10:				// it is switched off and on: the small program is gone, and so may be the big one
		FS.in = FS.dark = FS.deaf = FS.none = FS.loader = false;
		if (rnd(4) == 0)
			FS.in = true;		// (or it waits, and nobody knows since when)
		FK.on = FK.tropo = true;
		run((int)rnd(9000));
		break;
	case 11:
		if (fb_count() && fb_at((int)rnd((unsigned)fb_count()), &b))
			fb_delete(b.git);
		break;
	default: dm32_fw_look(rnd(2)); fw_said(); break;
	}
}
// ... and in the random runs: its pages, with somebody at the radio's keys, the radio in every state, and jobs begun at any moment
static void wild_cps(void)
{
	switch (rnd(12)) {
	case 0: case 1: case 2: case 3:		// onto its pages, with the radio there or not
		ui_app(&app_dm32);
		if (rnd(3)) {
			FK.on = FK.tropo = true;
			sim_usb = USB_SERIAL;
		}
		run(rnd(2) ? 9000 : 300);
		dm_show(dm_cps_open);
		break;
	case 4:					// at the radio's keys
		if (FC.img) {
			static uint8_t img[CP_SIZE];
			cp_chan_t c;
			for (int i = 0; i < CP_BLOCKS; i++)
				memcpy(img + (uint32_t)i * CP_BLOCK, FC.img + cp_addr(i), CP_BLOCK);
			cp_chan_new(&c);
			snprintf(c.name, sizeof(c.name), "Keys %u", rnd(1000));
			c.rx = c.tx = 144000000u + rnd(400000) * 10u;
			rnd(3) ? cp_chan_put(img, 1 + (int)rnd(40), &c) : cp_chan_delete(img, 1 + (int)rnd(40));
			for (int i = 0; i < CP_BLOCKS; i++)
				memcpy(FC.img + cp_addr(i), img + (uint32_t)i * CP_BLOCK, CP_BLOCK);
			if (rnd(9) == 0)	// ... or it is any bytes at all
				for (int i = 0; i < 3000; i++)
					FC.img[cp_addr((int)rnd(CP_BLOCKS)) + rnd(4096)] = (uint8_t)rnd(256);
		}
		break;
	case 5:
		FC.no_staging = rnd(4) == 0;
		FC.locked = rnd(8) == 0;
		FC.waiting = rnd(8) == 0;
		FC.bad_end = rnd(4) ? 0 : 1 + (int)rnd(5);
		FC.slow = (int)rnd(6);
		FC.cut = rnd(12) == 0;
		break;
	case 6: (void)cps_read(); run((int)rnd(3000)); break;
	case 7: case 8: (void)cps_write(rnd(2)); run((int)rnd(rnd(2) ? 9000 : 700)); break;
	case 9: {
		cb_t b;
		if (cb_count() && cb_at((int)rnd((unsigned)cb_count()), &b))
			rnd(3) ? cps_from_backup(b.id) : rnd(4) ? (void)cps_restore(b.id) : cb_delete(b.id);
		run((int)rnd(4000));
		break;
	}
	case 10: cps_stop(); break;
	default: rnd(2) ? cps_to_file(0) : cps_discard(); break;
	}
}

// Mail in the random runs: how it is set up, what waits at home, a check-in with a home station that hears most of it
static void wild_hm_pkt(const uint8_t *f, int n)
{
	if (rnd(12))
		hm_heard(f, n);
}
static void wild_hm_dg(uint32_t dst, const uint8_t *b, int n, bool confirmed)
{
	const uint8_t *nl = memchr(b, '\n', (size_t)n);
	if (!nl || nl - b < 6 || memcmp(nl - 5, "TP1 E", 5))
		wild_dg(dst, b, n, confirmed);
	else if (rnd(12))
		hm_heard(nl + 1, n - (int)(nl + 1 - b));
}
static void wild_hm_lk(int kind, int no, int flags, int nblk, int blen, const char *dst, const uint8_t *stage)
{
	if (kind != 1 || !nblk || stage[2] != 2)
		wild_lk(kind, no, flags, nblk, blen, dst, stage);
	else if (rnd(12))
		hm_burst(kind, no, flags, nblk, blen, dst, stage);
}
static void wild_mail(int what)
{
	static bool begun;
	static uint16_t num = 700;
	static uint8_t seen[300];
	static int nseen;
	if (!mail_cfg()->version)
		return;				// (the DM-32's app hasn't been opened yet)
	if (!begun)
		fh_init(&hm, "ZL1TST-10", "ZL1TST-7");
	begun = hm_wild = true;
	FK.pkt_air = wild_hm_pkt;
	FD.dg_air = wild_hm_dg;
	FD.lk_air = wild_hm_lk;
	hm_way = mail_cfg()->role == MLR_RELAY ? ML_FM : mail_cfg()->way;
	switch (what) {
	case 0: {				// set up in some way
		mail_cfg_t c = *mail_cfg();
		c.role = rnd(6) ? MLR_FIELD : (uint8_t)rnd(3);
		c.way = (uint8_t)rnd(3);
		c.through = (uint8_t)rnd(3);
		c.level = (int8_t)((int)rnd(6) - 1);
		c.ssid = rnd(9) ? 7 : (uint8_t)rnd(16);
		c.hz = rnd(9) ? 144650000 : 146500000;
		snprintf(c.home, sizeof(c.home), "%s", rnd(9) ? "ZL1TST-10" : rnd(2) ? "" : "ZL9XYZ-10");
		snprintf(c.relay, sizeof(c.relay), "%s", rnd(9) ? "ZL1TST-2" : "");
		(void)mail_cfg_set(&c);
		break;
	}
	case 1:					// the radio where that is, most of the time
		FK.on = FK.tropo = FD.has_dg = FD.has_lk = true;
		sim_usb = USB_SERIAL;
		snprintf(FK.call, sizeof(FK.call), rnd(9) ? "ZL1TST" : "ZL9XYZ");
		snprintf(FK.mode, sizeof(FK.mode), hm_way == ML_DMR ? "dmr" : "fm");
		FK.rx_hz = FK.tx_hz = !rnd(9) ? 146500000 : hm_way == ML_DMR ? 433550000 : hm_way == ML_70CM ? 432575000 : 144650000;
		FD.dg_deny = 0;
		FD.lk_on_channel = true;
		FD.own_id = 5300101;
		FD.dg_budget = 150000;
		break;
	case 2:					// one more waits at home, and then another
		for (int i = (int)rnd(3); i >= 0 && hm.nwait < FH_MAILS; i--)
			home_mail(num++, rnd(2) ? "Kim Hill <kim.h@example.co.nz>" : "=?no?= \xC4\x81 \"quoted\" <a-very-long-name-indeed@some.very.long.example.org>",
				  rnd(4) ? "Re: \xC4\x81 thing\xE2\x80\xA6 and more" : "", rnd(3) ? "Some lines of it,\nand of it,\n\nto the end." : "", rnd(3) ? 0 : 10 + (int)rnd(20), rnd(3) == 0,
				  rnd(2) ? 0 : rnd(90000));
		hm.held = (int)rnd(3);
		hm.deaf = rnd(12) == 0;
		snprintf(hm.results, sizeof(hm.results), rnd(2) ? "[%u,\"mailed\",\"\"]" : "[%u,\"failed\",\"no such person at \\u0101ll\"]", 1 + rnd(20));
		break;
	case 3:					// a check-in, for some of its time or all of it
		(void)mail_checkin();
		home_for((int)rnd(rnd(3) ? 90000 : 9000));
		break;
	case 4:					// onto its pages
		ui_app(&app_dm32);
		run(300);
		dm_mail_show();
		break;
	case 5: {				// one is written, with something in it, and goes into the outbox
		static photo_t pic;
		static inbox_ent_t in[60];
		mail_draft_new(rnd(3) ? "sam@example.com" : "kim.h@example.co.nz, not one", rnd(3) ? "What it is about" : "");
		mail_draft_text(rnd(3) ? "Two lines\nof it" : "");
		if (rnd(2) && photo_get((int)rnd(5), &pic))
			mail_draft_photo(&pic.id, (int)rnd(3), -1);
		const int k = inbox_list(sim_sd, in, 60);
		run(3000);
		if (rnd(2) && k)
			mail_draft_file(in[rnd((unsigned)k)].name);
		run(1000);
		if (rnd(3))
			(void)mail_draft_send();
		run(rnd(2) ? 1500 : 50);
		break;
	}
	default: {				// its frames, damaged
		if (!nseen || rnd(2)) {
			const int n = fh_say(&hm, seen);
			nseen = n ? n : nseen;
		}
		for (int i = (int)rnd(6); i >= 0 && nseen > 20; i--) {
			static uint8_t f[300], d[320];
			memcpy(f, seen, sizeof(f));
			for (int x = (int)rnd(4); x > 0; x--)
				f[14 + rnd((unsigned)nseen - 14)] = (uint8_t)rnd(256);
			memcpy(d, "ZL1TST TP1 E\n", 13);
			memcpy(d + 13, f, (size_t)nseen);
			if (hm_way == ML_FM)
				fake_pkt_hear(f, nseen);
			else if (hm_way == ML_DMR)
				fake_dg_hear(5300102, d, 13 + nseen);
			else
				(void)fake_lk_burst("ZL1TST-10", FK.call, (int)rnd(99), (int)rnd(99), 2, f, nseen, 0, nseen <= 100 ? 1 : (nseen + 99) / 100, (int)rnd(2) * (int)rnd(4));
			run(300);
		}
		break;
	}
	}
}

static void test_dm32(void)
{
	int x, y;
	dm_view_t v;
	fake_reset();
	sim_usb = USB_NONE;
	S.radio_on = true;
	sim_ma = -180;			// on its own battery
	sim_pct = 71;
	// until its app is opened the USB port isn't running at all
	CHECK(!radio_parked() && !dm32_app_up() && !dm32_app_linked() && !sim_usb_on && sim_usb_starts == 0);
	press(1, PK_DM32);
	run(600);
	CHECK(ui_app_now() == &app_dm32 && dm32_app_up() && !dm32_app_ready() && dm32_app_linked() && sim_usb_on);
	// with nothing connected the P4's own radio stays on
	CHECK(!radio_parked() && R.state != RADIO_OFF && S.radio_on);
	// no cable: said, with why a cable may not be seen, under the switch at the top of the first page
	dm32_view(&v);
	CHECK(v.state == DM_NO_CABLE && FK.requests == 0);
	shot("b0_dm32_no_cable_battery");
	CHECK(glass_has(th.warn, UI_BODY_Y, 900));
	CHECK(ui_find(6, -1, &x, &y) && y < 320);	// the switch for leaving the port on: first on the page
	// ... and fed from outside it says what the socket needs, not that it has none
	sim_ma = 300;
	run(1200);
	shot("b1_dm32_no_cable");
	// something that isn't a cable
	sim_usb = USB_OTHER;
	run(1500);
	dm32_view(&v);
	CHECK(v.state == DM_NOT_SERIAL && !radio_parked());
	shot("b2_dm32_not_a_cable");
	// the cable, and the radio off: the cable is enough for the P4's own radio to be held off
	sim_usb = USB_SERIAL;
	FK.on = false;
	run(3000);
	dm32_view(&v);
	CHECK(v.state == DM_NO_ANSWER && !dm32_app_ready() && radio_parked() && R.state == RADIO_OFF && S.radio_on);
	shot("b3_dm32_no_answer");
	// switched on: found
	FK.on = true;
	run(9000);
	dm32_view(&v);
	CHECK(v.state == DM_READY && dm32_app_ready() && v.radio.known && v.nav.known);
	shot("b4_dm32_radio");
	// sending, and receiving: the page follows
	snprintf(FK.state, sizeof(FK.state), "tx");
	run(3000);
	shot("b5_dm32_tx");
	snprintf(FK.state, sizeof(FK.state), "idle");
	// its own radio's page: held off, which is how it starts, and why
	reach(50, -1);
	CHECK(ui_depth() == 2 && !ui_sheet_up() && radio_parked() && radio_guarded());
	shot("b6_dm32_own_radio");
	CHECK(!glass_has(th.warn, UI_BODY_Y, 400));
	// the switch asks before it lets the radio listen: said no to, nothing changes
	CHECK(press(1, -1) && ui_sheet_up() && radio_parked());
	shot("b6a_dm32_own_radio_ask");
	press(O_NO, -1);
	run(300);
	CHECK(!ui_sheet_up() && radio_parked() && R.state == RADIO_OFF);
	// said yes to: it listens with this app up, and the page says it isn't protected
	press(1, -1);
	press(O_YES, -1);
	run(1500);
	CHECK(!ui_sheet_up() && !radio_parked() && !radio_guarded() && R.state != RADIO_OFF && dm32_app_up());
	shot("b6b_dm32_own_radio_listening");
	CHECK(glass_has(th.warn, UI_BODY_Y, 400));
	press(O_BACK, -1);
	run(300);
	shot("b6c_dm32_listening");	// ... and so does the first page, and the bar at the top has the radio back
	// it stays that way: out of the app and in again, and after the P4 is switched off and on
	{
		uint8_t kept[8] = { 0 };
		CHECK(hw_kv_get("dm32", kept, 6) && kept[4] == 1);
	}
	press(O_APPS, -1);
	run(300);
	CHECK(!dm32_app_up() && !radio_parked());
	press(1, 1);
	run(600);
	CHECK(dm32_app_up() && !radio_parked() && R.state != RADIO_OFF);
	// turned off in Settings it is off its antenna all the same
	S.radio_on = false;
	run(1500);
	CHECK(radio_guarded() && !radio_parked());
	shot("b6d_dm32_own_radio_off");
	S.radio_on = true;
	run(1500);
	CHECK(!radio_guarded());
	// protected again: at once, with no question
	reach(50, -1);
	CHECK(press(1, -1) && !ui_sheet_up());
	run(1500);
	CHECK(radio_parked() && radio_guarded() && R.state == RADIO_OFF);
	{
		uint8_t kept[8] = { 0 };
		CHECK(hw_kv_get("dm32", kept, 6) && kept[4] == 0);
	}
	// the cable comes out: held off for 30 s more, the page saying how long. Back within that, it never came on
	sim_usb = USB_NONE;
	run(3000);
	CHECK(radio_parked() && radio_guarded() && R.state == RADIO_OFF);
	shot("b6e_dm32_own_radio_holding");
	run(20000);
	sim_usb = USB_SERIAL;
	run(20000);
	CHECK(radio_parked());
	// out for good: on again half a minute later, and not before
	sim_usb = USB_NONE;
	run(28000);
	CHECK(radio_parked());
	run(3500);
	CHECK(!radio_parked() && R.state != RADIO_OFF);
	shot("b6f_dm32_own_radio_none");
	CHECK(!glass_has(th.warn, UI_BODY_Y, 400));
	// with the protection off a cable changes nothing, and no hold follows it
	press(1, -1);
	press(O_YES, -1);
	run(600);
	sim_usb = USB_SERIAL;
	run(4000);
	CHECK(!radio_parked() && glass_has(th.warn, UI_BODY_Y, 400));
	sim_usb = USB_NONE;
	run(2000);
	CHECK(!radio_parked());
	press(1, -1);			// protected again, and the cable back in: found, and held off
	run(300);
	sim_usb = USB_SERIAL;
	run(9000);
	CHECK(radio_parked() && dm32_app_ready());
	press(O_BACK, -1);
	run(100);
	reach(5, -1);			// the cable
	CHECK(ui_depth() == 2);
	shot("b7_dm32_cable");
	press(O_BACK, -1);

	// ---- its GPS ----
	press(O_TAB, 3);
	run(1500);
	shot("b8_dm32_gps");
	press(1, -1);			// on the map: over this app, with the way back, the radio's place marked and named
	CHECK(ui_top() == &scr_map && ui_depth() == 2 && ui_find(15, -1, &x, &y));
	run(600);
	shot("b9_dm32_on_map");
	press(15, -1);
	CHECK(ui_depth() == 1 && ui_tab_now() == 3);
	press(2, -1);			// go to it: the pointer
	nav_view_t nv;
	here(&nv);
	CHECK(nv.target.kind != NAV_TARGET_NONE && !strcmp(nv.target.name, "DM-32") && nv.target.lat == FK.lat);
	CHECK(ui_depth() == 2);
	press(O_BACK, -1);
	app_lock();
	navigate_stop();
	app_unlock();
	// its waypoints: read when their page first comes up
	int n0 = FK.seen[DL_NAV];
	reach(3, -1);
	run(1500);
	CHECK(FK.seen[DL_NAV] > n0 && dm32_lists_state(NULL) == DML_READ);
	shot("c0_dm32_waypoints");
	press(1, 1);			// SUMMIT
	CHECK(ui_sheet_up());
	shot("c1_dm32_waypoint");
	int before = wpt_n();
	press(O_SHEET, 2);		// copied into the P4's own
	CHECK(wpt_n() == before + 1 && strstr(ui_toast_text(), "Copied"));
	run(2700);
	nav_wpt_t w;
	app_lock();
	bool found = false;
	for (uint16_t k = 1; k < 60 && !found; k++)
		found = navigate_wpt_find(k, &w) && !strcmp(w.name, "SUMMIT") && w.lat == FK.wpt[1].lat && w.lon == FK.wpt[1].lon;
	app_unlock();
	CHECK(found);
	press(1, 0);
	press(O_SHEET, 0);		// on the map
	CHECK(ui_top() == &scr_map && ui_depth() == 3);
	run(300);
	press(15, -1);
	CHECK(ui_depth() == 2);
	// hundreds of them: read again from its page, and the list scrolls to its end
	fake_wpts(500);
	fake_courses(40);
	press(UI_ACT0, -1);
	run(200);
	shot("c2_dm32_waypoints_reading");
	run(9000);
	CHECK(dm32_lists_state(NULL) == DML_READ);
	for (int i = 0; i < 12; i++)
		drag_at(270, 900, 270, 200, 120);
	run(4000);
	shot("c3_dm32_waypoints_500");
	press(O_BACK, -1);
	reach(4, -1);			// its courses
	run(300);
	shot("c4_dm32_courses");
	press(1, 2);			// the one of fifty waypoints
	run(200);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "LOOP 2"));
	shot("c5_dm32_course");
	press(O_BACK, -1);
	press(O_BACK, -1);
	// a radio whose GPS has seen nothing yet
	FK.fix = FK.had_fix = false;
	run(2500);
	shot("c6_dm32_no_fix");
	press(1, -1);
	CHECK(ui_depth() == 1 && strstr(ui_toast_text(), "no fix"));
	run(2700);
	FK.fix = FK.had_fix = true;
	{	// with no fix of the P4's own the tides go by the radio's
		const bool had = sky.there;
		const int32_t la = FK.lat, lo = FK.lon;
		sky.there = false;
		FK.lat = -378000000;
		FK.lon = 1748700000;
		run(6000);
		CHECK(says_next("Raglan"));
		FK.lat = la;
		FK.lon = lo;
		sky.there = had;
		run(4000);
	}

	test_dm32_days();

	// ---- its messages ----
	press(O_TAB, 1);
	run(600);
	shot("c7_dm32_messages_none");
	// one comes while another page is up: said over it, the tab counts it, and a tap on what was said opens it
	press(O_TAB, 4);
	int buzzes = sim_buzzes;
	fake_msg_in("ZL1ABC-9", "On the summit, back by 3");
	for (int i = 0; i < 60 && !dm32_unread(); i++)	// (what is said of it goes again after some seconds)
		run(100);
	run(600);
	CHECK(dm32_unread() == 1 && sim_buzzes > buzzes);
	shot("c8_dm32_message_came");
	press(O_BANNER, -1);
	run(300);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "ZL1ABC-9") && dm32_unread() == 0);
	run(3000);
	CHECK(FK.msg[0].read == 1);	// the radio heard that it was read
	// an answer, typed: it goes to the radio with the station's call, and is followed to its end
	press(1, -1);
	type("Copy that");
	shot("c9_dm32_write");
	type("\n");
	run(4000);
	CHECK(FK.nmsg == 2 && !strcmp(FK.msg[0].from, "ZL1ABC-9") && !strcasecmp(FK.msg[0].text, "copy that") && FK.last_opts == 1);
	shot("d0_dm32_sending");
	fake_msg_end(2);
	run(3000);
	shot("d1_dm32_delivered");
	// without asking for an acknowledgement: the button at the bottom
	press(3, -1);
	run(2700);
	press(1, -1);
	type("ok");
	type("\n");
	run(4000);
	CHECK(FK.nmsg == 3 && FK.last_opts == 0);
	press(3, -1);
	run(2700);
	// one of them held: deleted, from the radio's list too
	static dm_msg_t mm[DM_MSGS_MAX];
	int n = dm32_msgs(mm, DM_MSGS_MAX);
	CHECK(n == 3);
	CHECK(ui_find(2, (int)mm[0].id, &x, &y));
	hold(x, y, 700);
	CHECK(ui_sheet_up());
	press(O_YES, -1);
	run(4000);
	CHECK(dm32_msgs(mm, DM_MSGS_MAX) == 2 && FK.nmsg == 2);
	press(O_BACK, -1);
	shot("d2_dm32_messages");
	// a new one to a station typed in
	press(UI_ACT0, -1);
	type("ZL2XYZ");
	type("\n");
	run(200);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "ZL2XYZ"));
	press(1, -1);
	type("hello");
	type("\n");
	run(4000);
	CHECK(!strcmp(FK.msg[0].from, "ZL2XYZ"));
	fake_msg_end(4);
	run(3000);
	shot("d3_dm32_not_delivered");
	// the whole of it deleted from its page
	press(UI_ACT0, -1);
	CHECK(ui_sheet_up());
	press(O_YES, -1);
	run(5000);
	CHECK(ui_depth() == 1 && FK.nmsg == 2);
	for (int i = 0; i < FK.nmsg; i++)
		CHECK(strcmp(FK.msg[i].from, "ZL2XYZ"));
	// the radio won't take one: said in words
	FK.refuse_msg = true;
	press(1, 0);
	press(1, -1);
	type("no");
	type("\n");
	for (int i = 0; i < 14 && !ui_toast_text()[0]; i++)
		run(300);
	CHECK(strstr(ui_toast_text(), "callsign"));
	shot("d4_dm32_not_taken");
	FK.refuse_msg = false;
	run(2700);
	press(O_BACK, -1);

	// ---- more: the beacon, the weather ----
	press(O_TAB, 4);
	shot("d5_dm32_more");
	press(1, -1);
	run(1500);
	shot("d6_dm32_aprs");
	press(1, -1);			// Send position now
	run(1500);
	CHECK(FK.beacons_asked == 1);
	FK.rf_sent++;
	snprintf(FK.last_info, sizeof(FK.last_info), "!3740.27S/17508.74E[Tropo");
	run(3000);
	dm32_view(&v);
	CHECK(v.aprs.beacon == DMB_SENT);
	shot("d7_dm32_beacon_sent");
	// another country's frequency: nothing goes, and it can be put right from here
	FK.aprs_hz = 144390000;
	press(1, -1);
	run(2500);
	CHECK(FK.beacons_asked == 1);
	shot("d8_dm32_aprs_wrong_frequency");
	reach(2, -1);
	CHECK(ui_sheet_up());
	press(O_YES, -1);
	run(3000);
	CHECK(FK.aprs_hz == 144575000u);
	run(2700);
	press(O_BACK, -1);
	// the weather: a Kestrel's reading goes down the cable once it is switched on, and each one after it
	press(2, -1);
	kestrel_set_on(true);
	bl_kestrel_t k = { 0 };
	k.have[KD_TEMP] = k.have[KD_RH] = k.have[KD_PRESS] = true;
	k.v[KD_TEMP] = 1850;
	k.v[KD_RH] = 6100;
	k.v[KD_PRESS] = 10132;
	kesc_state(KS_READY, "Connected");
	kesc_reading(&k);
	run(2000);
	CHECK(FK.lines == 0);
	shot("d9_dm32_weather_off");
	press(2, -1);
	run(2000);
	CHECK(FK.lines == 1 && !strncmp(FK.last_line, "$WIMDA,", 7) && strstr(FK.last_line, ",18.50,C,"));
	k.v[KD_TEMP] = 1910;
	sim_ms += 2;
	kesc_reading(&k);
	run(2000);
	CHECK(FK.lines == 2 && strstr(FK.last_line, ",19.10,C,"));
	run(5000);
	CHECK(FK.lines == 2);		// the same reading isn't sent twice
	shot("e0_dm32_weather_on");
	press(2, -1);
	kestrel_set_on(false);
	press(O_BACK, -1);
	test_dm32_air();
	test_dm32_sats();
	test_dm32_packet();
	test_dm32_memo();
	test_dm32_data();
	test_dm32_mail();
	test_dm32_codeplug();
	test_dm32_firmware();
	test_dm32_topo();
	test_dm32_keys();

	// ---- the cable pulled out, the radio switched off ----
	press(O_TAB, 0);
	sim_usb = USB_NONE;
	run(1500);
	dm32_view(&v);
	CHECK(v.state == DM_NO_CABLE && !dm32_app_ready());
	sim_usb = USB_SERIAL;
	run(6000);
	CHECK(dm32_app_ready() && dm32_msgs(mm, DM_MSGS_MAX) >= 2);
	// a radio with no navigation, no packet, no APRS in its firmware: each page says so
	FK.has_nav = FK.has_pkt = FK.has_aprs = false;
	sim_usb = USB_NONE;
	run(800);
	sim_usb = USB_SERIAL;
	run(9000);
	press(O_TAB, 3);
	run(1500);
	shot("e1_dm32_no_navigation");
	press(O_TAB, 1);
	run(4500);
	shot("e2_dm32_no_messages");
	press(O_TAB, 4);
	press(1, -1);
	run(1500);
	shot("e3_dm32_no_aprs");
	press(O_BACK, -1);
	FK.has_nav = FK.has_pkt = FK.has_aprs = true;

	// ---- out of the app: the USB port is shut down, nothing more goes down the cable, and the P4's own radio is its
	// own again, which it says ----
	int stops = sim_usb_stops;
	press(O_APPS, 0);
	run(600);
	CHECK(ui_app_now() == &app_picker && !dm32_app_up() && !dm32_app_linked() && !radio_parked() && R.state != RADIO_OFF);
	CHECK(!sim_usb_on && sim_usb_stops == stops + 1 && !dm32_wanted());
	shot("e4_apps_cable_in");
	int quiet = FK.requests;
	run(20000);
	CHECK(FK.requests == quiet && !radio_parked());
	// in again: the port starts, the radio is found again, and what was said before is still there
	press(1, 1);
	run(6000);
	CHECK(sim_usb_on && dm32_app_ready() && radio_parked() && dm32_msgs(mm, DM_MSGS_MAX) >= 2);
	// a finger held on the top bar leaves it too
	hold_at(120, 28, 700);
	CHECK(ui_app_now() == &app_picker && !radio_parked() && !sim_usb_on);

	// ---- the USB port left on: the switch at the top of the first page ----
	press(1, 1);
	run(6000);
	CHECK(dm32_app_ready() && ui_find(6, -1, &x, &y));
	shot("e5_dm32_port_off_when_left");
	press(6, -1);
	run(300);
	{
		uint8_t kept[8] = { 0 };
		CHECK(hw_kv_get("dm32", kept, 6) && kept[5] == 1);
	}
	shot("e6_dm32_port_left_on");
	// out of the app: the port and the link go on, the P4's radio stays held off, and the bar at the top shows it
	stops = sim_usb_stops;
	press(O_APPS, 0);
	run(600);
	CHECK(ui_app_now() == &app_picker && !dm32_app_up() && dm32_app_linked() && sim_usb_on && sim_usb_stops == stops);
	CHECK(dm32_wanted() && radio_parked() && R.state == RADIO_OFF);
	quiet = FK.requests;
	run(20000);
	CHECK(FK.requests > quiet && dm32_app_ready());
	shot("e7_apps_port_left_on");
	// in the 433 radio's app: it says why its radio is off, and nothing is sent
	press(1, 0);
	run(600);
	CHECK(ui_app_now() == &app_radio);
	shot("e8_radio_held_off");
	press(9, -1);			// Send position
	run(300);
	shot("e9_radio_held_off_send");
	run(2700);
	// a message comes to the DM-32UV: said over the app that is up, and a tap on that opens it in the DM-32's app
	int buzz = sim_buzzes;
	fake_msg_in("ZL3DEF-7", "Still at the hut?");
	run(6000);
	CHECK(dm32_unread() >= 1 && sim_buzzes == buzz + 1 && ui_app_now() == &app_radio);
	shot("f0_radio_dm32_message");
	tap_at(270, 150);
	run(800);
	CHECK(ui_app_now() == &app_dm32 && dm32_app_up() && ui_depth() == 2);
	shot("f1_dm32_message_opened");
	press(O_BACK, -1);
	press(O_TAB, 0);
	run(300);
	// the cable comes out while another app is up: the hold, then the P4's radio is back, there too
	press(O_APPS, 0);
	run(300);
	sim_usb = USB_NONE;
	run(29000);
	CHECK(radio_parked() && dm32_app_linked());
	run(3000);
	CHECK(!radio_parked() && R.state != RADIO_OFF && dm32_app_linked() && sim_usb_on);
	shot("f2_apps_port_on_no_cable");
	sim_usb = USB_SERIAL;		// and in again, with nobody in the DM-32's app: held off again
	run(9000);
	CHECK(radio_parked() && dm32_app_ready());
	// switched off again, from its app: leaving shuts the port down
	press(1, 1);
	run(600);
	press(6, -1);
	run(300);
	{
		uint8_t kept[8] = { 0 };
		CHECK(hw_kv_get("dm32", kept, 6) && kept[5] == 0);
	}
	press(O_APPS, 0);
	run(600);
	CHECK(!dm32_app_linked() && !sim_usb_on && !radio_parked() && !dm32_wanted());
	// with the P4's radio switched off in its settings it stays off through all of it
	S.radio_on = false;
	radio_park(false);
	press(1, 1);
	run(300);
	press(O_APPS, 0);
	CHECK(!radio_parked() && !S.radio_on && R.state == RADIO_OFF);
	S.radio_on = true;
	radio_park(false);
	sim_usb = USB_NONE;
	sim_ma = -180;
	run(2700);
	ui_app(ui_app_complete());
	run(100);
}

// ---- The web browser ------------------------------------------------------------------------------------------------
void web_where(int *x, int *y, int *top, int *foot);
enum { WM_NEW, WM_MARK, WM_FIND, WM_SIZE, WM_SITE, WM_SAVE, WM_SET };	// its menu's
static web_view_t wv;
static const char *web_at(void) { webtask_view(&wv); return wv.url; }
static int web_y(void) { int x, y, t, f; web_where(&x, &y, &t, &f); return y; }
static void web_bars(void)		// they are out of the way: a little up again brings them back
{
	int x, y, t, f;
	web_where(&x, &y, &t, &f);
	if (t < UI_STATUS + 60) {
		drag(D_W / 2, t + 100, D_W / 2, t + 220, 200);
		run(1500);
	}
}
static void web_keys(const char *what)	// with the marks' keys, where one is among those
{
	for (; *what; what++) {
		const char c[2] = { *what, 0 };
		int x, y;
		if (!ui_find_key(*what, &x, &y) && !(*what >= 'a' && *what <= 'z' && ui_find_key(*what - 32, &x, &y)) && ui_find_key(15, &x, &y))
			tap(x, y);
		type(c);
	}
}
static void web_type(const char *what)	// ... and the last key
{
	int x, y;
	web_keys(what);
	CHECK(ui_find_key('\n', &x, &y));
	tap(x, y);
}
static void web_go(const char *what)
{
	web_bars();
	press(WB_ADDR, -1);
	run(200);
	web_type(what);
	run(1200);
	webtask_view(&wv);
}
// Where on the screen there is a link that has part in its address, or a field to type in: from the top of what is seen. n: the so manyth
static bool web_find(const char *part, int n, int *x, int *y)
{
	int sx, sy, top, foot;
	uint32_t was = 0;
	char last[1024] = "";
	web_where(&sx, &sy, &top, &foot);
	for (int py = top + 6; py < foot - 4; py += 9) {
		bool any = false;
		for (int px = 40; px < D_W - 30; px += 34) {
			const uint32_t k = webtask_look(px + sx, py - top + sy);
			for (int i = 0; i < 6 && was != k; i++) {
				webtask_work();
				webtask_view(&wv);
				was = wv.looked;
			}
			const bool is = part ? strstr(wv.there.link, part) != NULL : wv.there.field;
			if (is && !any && !last[0]) {
				if (n-- == 0) {
					*x = px;
					*y = py + (part ? 4 : 14);
					return true;
				}
				snprintf(last, sizeof(last), "x");
			}
			any = any || is;
		}
		if (!any)
			last[0] = 0;
	}
	return false;
}
// A finger moves the page until that row of it is in the middle of what is seen, or as near to there as it goes: slowly, so that it doesn't
// go on by itself. Where it is on the screen then
static int web_bring(int row)
{
	int sx, sy, top, foot, was = -1;
	for (int i = 0; i < 40; i++) {
		web_where(&sx, &sy, &top, &foot);
		const int most = (foot - top) * 6 / 10, mid = (top + foot) / 2, want = row - sy - (foot - top) / 2, by = want > most ? most : want < -most ? -most : want;
		if (abs(by) < 30 || sy == was)
			break;
		was = sy;
		drag(D_W / 2, mid + by / 2, D_W / 2, mid - by / 2, abs(by) * 9);
		run(500);
	}
	web_where(&sx, &sy, &top, &foot);
	return row - sy + top;
}
static bool web_seek(const char *part, int n, int *x, int *y)	// on what is seen of the page, or farther down it: sideways that isn't much
{
	int sx, sy, top, foot, was = -1;
	while (!web_find(part, n, x, y)) {
		web_where(&sx, &sy, &top, &foot);
		if (d_way == D_UP || sy == was)
			return false;
		was = sy;
		web_bring(sy + (foot - top) * 11 / 10);
	}
	return true;
}
#define web_tap(part, n) web_tap_(__LINE__, part, n)
static void web_tap_(int line, const char *part, int n)
{
	int x = 0, y = 0;
	if (!web_seek(part, n, &x, &y)) {
		bad++;
		int sx, sy, t, f;
		web_where(&sx, &sy, &t, &f);
		printf("FAILED %s:%d: no %s %d on that page (at %d, from %d to %d of the screen, %s)\n", __FILE__, line, part ? part : "field", n, sy, t, f, web_at());
		char nm[40];
		snprintf(nm, sizeof(nm), "zz_web_%d", line);
		shot(nm);
		return;
	}
	tap(x, y);
	run(900);
}
static void web_go_keys(const char *what)	// LilyGO's keyboard: Ctrl and L, and it is typed
{
	web_bars();
	ui_try_key('l', KB_CTRL);
	run(200);
	for (; *what; what++)
		ui_try_key(*what, 0);
	ui_try_key(K_ENTER, 0);
	run(1200);
}
static void web_menu(int what)
{
	web_bars();
	press(WB_MENU, -1);
	run(250);
	press(O_SHEET, what);
	run(250);
}
static bool web_says(const char *what)	// a strip at the page's foot is there, or not (NULL)
{
	int x, y;
	(void)what;
	return ui_find(WB_STRIP_NO, -1, &x, &y);
}

static void test_web(void)
{
	int x, y, x2, y2;
	net_view_t nv;
	net_view(&nv);
	CHECK(net_up());
	apps_open();
	run(600);
	shot("y0_apps_web");
	press(1, PK_WEB);
	run(500);
	CHECK(ui_app_now() == &app_web && ui_top() == &scr_web && !web_at()[0] && wv.state == WT_UP && ui_find(WB_MARK, 2, &x, &y) && !ui_find(WB_AGAIN, -1, &x, &y));
	shot("y1_web_start");
	hold(x, y, 650);
	run(200);
	CHECK(ui_sheet_up());
	shot("y1_web_start_hold");
	ui_sheet_close();
	run(200);
	press(WB_ADDR, -1);
	run(200);
	shot("y1_web_address");
	press(O_BACK, -1);
	run(100);

	// an address: HTTPS is what it is had by. The page is moved, and what is round it gets out of the way
	web_go("paper.test");
	CHECK(!strcmp(web_at(), "https://paper.test/") && strstr(wv.title, "Waikato Paper") && !wv.busy && wv.h > 2000 && wv.w <= D_W);
	shot("y2_web_page");
	drag_at(270, 800, 270, 500, 200);
	run(1500);
	CHECK(web_y() > (d_way == D_UP ? 200 : 100) && !ui_find(WB_ADDR, -1, &x, &y));
	shot("y2_web_moved");
	drag_at(270, 400, 270, d_way == D_UP ? 460 : 540, 300);
	run(100);
	CHECK(ui_find(WB_ADDR, -1, &x, &y));
	drag_at(270, 300, 270, 1000, 120);	// a flick goes on by itself, to the very top
	run(3000);
	CHECK(web_y() == 0 && ui_find(WB_BACK, -1, &x, &y));
	// a link, and back to where it was; and on again
	drag_at(270, 700, 270, 420, 300);
	run(1500);
	web_bars();
	CHECK(web_seek("/two", 0, &x, &y));
	const int was = web_y();
	CHECK(was > 100);
	web_tap("/two", 0);
	CHECK(!strcmp(web_at(), "https://paper.test/two") && web_y() == 0 && strstr(sim_web_head, "Referer: https://paper.test/"));
	press(WB_BACK, -1);
	run(900);
	CHECK(!strcmp(web_at(), "https://paper.test/") && abs(web_y() - was) < 3);
	press(WB_ON, -1);
	run(900);
	CHECK(!strcmp(web_at(), "https://paper.test/two") && web_y() == 0);
	drag(3, d_way == D_UP ? 600 : 300, 300, d_way == D_UP ? 600 : 300, 150);	// (a swipe from the edge goes back too)
	run(900);
	CHECK(!strcmp(web_at(), "https://paper.test/") && abs(web_y() - was) < 3);
	// to another place on the same page, and back from it. It isn't fetched for that
	int asks = sim_web_asks;
	drag_at(270, 800, 270, 300, 300);
	run(1000);
	web_bars();
	CHECK(web_seek("#foot", 0, &x, &y));
	const int from = web_y();
	web_tap("#foot", 0);
	CHECK(!strcmp(web_at(), "https://paper.test/#foot") && web_y() > from + 1000 && sim_web_asks == asks);
	shot("y3_web_foot");
	web_bars();
	press(WB_BACK, -1);
	run(400);
	CHECK(abs(web_y() - from) < 3 && sim_web_asks == asks);
	// one that wants a window of its own is gone to in this one, and back from
	web_tap("other.test", 0);
	CHECK(!strcmp(web_at(), "https://other.test/") && !strcmp(wv.title, "Other site"));
	press(WB_BACK, -1);
	run(900);
	CHECK(!strncmp(web_at(), "https://paper.test/", 19) && abs(web_y() - from) < 3);
	// tabs: another one, empty at first, and back to the first, which is where it was
	web_menu(WM_NEW);
	run(500);
	CHECK(ui_top() == &scr_web && ui_find(WB_MARK, 0, &x, &y));
	web_go("other.test");
	press(WB_TABS, -1);
	run(250);
	CHECK(!strcmp(ui_top()->title, "Tabs") && ui_find(1, 1, &x, &y) && !ui_find(1, 2, &x, &y));
	shot("y4_web_tabs");
	press(1, 0);
	run(1000);
	CHECK(ui_top() == &scr_web && !strncmp(web_at(), "https://paper.test/", 19) && abs(web_y() - from) < 3);
	press(WB_TABS, -1);
	run(250);
	press(2, 1);
	run(250);
	CHECK(!ui_find(1, 1, &x, &y));
	press(UI_ACT1, -1);			// an empty one
	run(500);
	CHECK(ui_top() == &scr_web && ui_find(WB_MARK, 0, &x, &y));

	// held: what can be done with a link
	press(WB_TABS, -1);
	run(250);
	press(1, 0);
	run(1000);
	CHECK(web_seek("/two", 0, &x, &y));
	hold(x, y, 700);
	run(250);
	CHECK(ui_sheet_up() && !strcmp(web_at(), "https://paper.test/"));
	shot("y5_web_held");
	press(O_SHEET, 0);
	run(300);
	web_bars();
	press(WB_TABS, -1);
	run(250);
	CHECK(ui_find(1, 2, &x, &y));
	press(1, 1);
	run(1000);
	CHECK(!strcmp(web_at(), "https://paper.test/two"));

	// words are looked for
	web_go("whitebait & chips");
	CHECK(!strcmp(sim_web_last, "https://html.duckduckgo.com/html/?q=whitebait+%26+chips") && !strcmp(wv.title, "whitebait & chips"));
	// only by HTTP: that is said
	web_go("plain.test");
	CHECK(!strcmp(web_at(), "http://plain.test/"));
	shot("y6_web_plain");
	press(WB_LOCK, -1);
	run(250);
	CHECK(ui_sheet_up());
	shot("y6_web_plain_site");
	ui_sheet_close();
	run(200);

	// a form: typed into, chosen in, and sent
	web_go("form.test");
	CHECK(web_find(NULL, 0, &x, &y));
	tap(x, y);
	run(400);
	CHECK(ui_find(WB_HIDE, -1, &x2, &y2) && !ui_find(WB_BACK, -1, &x2, &y2));
	type("zl0tst");
	run(200);
	shot("y7_web_typing");
	press(WB_NEXT, -1);
	run(300);
	type("s3cret");
	run(300);
	shot("y7_web_password");
	press(WB_HIDE, -1);
	run(300);
	CHECK(!ui_find(WB_HIDE, -1, &x2, &y2) && ui_find(WB_BACK, -1, &x2, &y2));
	web_bring(0);				// (what is typed in was in the middle)
	run(800);
	{	// the lists are boxes of their own: under the second field
		int sx, sy, top, foot;
		CHECK(web_find(NULL, 1, &x, &y));
		web_where(&sx, &sy, &top, &foot);
		const int row = y - top + sy;
		tap(x, web_bring(row + 124));
		run(400);
		CHECK(!strcmp(ui_top()->title, "Choose one") && ui_find(1, 3, &x2, &y2) && !ui_find(1, 4, &x2, &y2));
		shot("y7_web_choose");
		press(1, 0);
		run(400);
		CHECK(ui_top() == &scr_web);
		tap(x, web_bring(row + 254));
		run(400);
		CHECK(!strcmp(ui_top()->title, "Choose any"));
		press(1, 3);
		run(200);
		shot("y7_web_choose_more");
		press(UI_ACT1, -1);
		run(400);
		CHECK(ui_top() == &scr_web);
	}
	web_bring(wv.h);
	{				// the last of its fields
		int n = 0;
		while (web_find(NULL, n, &x2, &y2)) {
			x = x2;
			y = y2;
			n++;
		}
		CHECK(n > 0);
	}
	tap(x, y);
	run(400);
	type("born");
	CHECK(ui_find_key('\n', &x2, &y2));
	tap(x2, y2);
	type("in 1970");
	run(200);
	shot("y7_web_words");
	press(WB_HIDE, -1);
	run(300);
	webtask_view(&wv);
	const int last = web_bring(wv.h - 55);	// (the button is the last thing on it)
	shot("y7_web_filled");
	tap(D_W == LCD_W ? 60 : 124, last);
	run(1000);
	CHECK(!strcmp(web_at(), "https://form.test/got") && !strcmp(sim_web_body, "call=zl0tst&word=s3cret&branch=Hamilton&band=40+m&band=2+m&about=born%0D%0Ain+1970"));
	if (strcmp(sim_web_body, "call=zl0tst&word=s3cret&branch=Hamilton&band=40+m&band=2+m&about=born%0D%0Ain+1970"))
		printf("  (posted: %s, at %s)\n", sim_web_body, web_at());
	CHECK(strstr(sim_web_head, "Cookie: who=me"));
	web_menu(WM_SITE);
	CHECK(ui_sheet_up());
	shot("y7_web_site");
	press(O_SHEET, 1);
	run(400);
	web_go("form.test");
	CHECK(!strstr(sim_web_head, "Cookie:"));

	// what comes up over a page isn't shown, until it is asked for
	web_go("popup.test");
	webtask_view(&wv);
	CHECK(wv.popups == 1 && web_says("blocked"));
	shot("y8_web_popup");
	press(WB_STRIP, -1);
	run(600);
	webtask_view(&wv);
	CHECK(!wv.popups && !web_says(NULL));
	shot("y8_web_popup_shown");
	web_go("popup.test");
	webtask_view(&wv);
	CHECK(wv.popups == 1);
	press(WB_STRIP_NO, -1);
	run(200);
	CHECK(!web_says(NULL));
	web_menu(WM_SET);
	shot("y9_web_settings");
	press(1, -1);
	run(200);
	CHECK(!WEB.no_popups);
	press(O_BACK, -1);
	run(600);
	webtask_view(&wv);
	CHECK(!wv.popups);
	WEB.no_popups = 1;

	// a part of a page that is moved by itself, and a page that is wider than the screen
	web_go("wide.test");
	shot("ya_web_wide");
	asks = web_y();
	drag(270, 420, 90, 420, 200);
	run(400);
	drag(270, 480, 270, 330, 200);
	run(400);
	CHECK(web_y() == asks);
	shot("ya_web_wide_part");
	drag(270, 900, 100, 890, 200);
	run(400);
	web_where(&x, &y, &x2, &y2);
	CHECK(x > 100 && wv.w > D_W);
	shot("ya_web_wide_side");

	// what isn't a page: a file, and addresses of other kinds
	web_go("files.test");
	web_tap("manual.pdf", 0);
	CHECK(ui_sheet_up());
	shot("yb_web_file");
	press(O_YES, -1);
	run(400);
	CHECK(strstr(sim_web_saved, "/inbox/") && strstr(sim_web_saved, "manual.pdf") && web_says("manual.pdf") && !strcmp(web_at(), "https://files.test/"));
	shot("yb_web_saving");
	run(2500);
	shot("yb_web_saved");
	press(WB_STRIP_NO, -1);
	run(200);
	CHECK(!web_says(NULL));
	web_tap("mailto:", 0);
	CHECK(ui_sheet_up());
	shot("yb_web_mail");
	ui_sheet_close();
	run(200);
	web_tap("tel:", 0);
	CHECK(ui_sheet_up());
	ui_sheet_close();
	run(200);

	// turned down: a certificate that has run out; and opened all the same
	web_go("https://old.test/");
	CHECK(web_says(NULL));
	shot("yc_web_old");
	press(WB_STRIP, -1);
	run(250);
	CHECK(ui_sheet_up());
	shot("yc_web_old_ask");
	press(O_YES, -1);
	run(900);
	webtask_view(&wv);
	CHECK(!strcmp(wv.title, "Old") && !web_says(NULL));
	shot("yc_web_old_open");
	// one's own router: by hand it is opened
	web_go("192.168.1.1");
	CHECK(!strcmp(web_at(), "http://192.168.1.1/") && !strcmp(wv.title, "Router"));
	web_go("gone.test");
	shot("yc_web_gone");

	// found on the page
	web_go("paper.test");
	web_menu(WM_FIND);
	web_type("light");
	run(500);
	webtask_view(&wv);
	CHECK(wv.found == 1 && wv.of > 60);
	shot("yd_web_find");
	press(WB_FIND_DOWN, -1);
	run(300);
	webtask_view(&wv);
	CHECK(wv.found == 2);
	press(WB_FIND_UP, -1);
	press(WB_FIND_UP, -1);
	run(400);
	webtask_view(&wv);
	CHECK(wv.found == wv.of && web_y() > 1500);
	press(WB_FIND_NO, -1);
	run(300);
	CHECK(ui_find(WB_ADDR, -1, &x, &y));

	// how big: two fingers, or the menu
	const int tall = wv.h, size = WEB.size;
	pinch(270, 600, 120, 330, 200);
	run(900);
	webtask_view(&wv);
	CHECK(WEB.size == size + 1 && wv.h > tall);
	shot("ye_web_bigger");
	web_menu(WM_SIZE);
	CHECK(ui_sheet_up());
	shot("ye_web_sizes");
	press(O_SHEET, 0);
	run(900);
	webtask_view(&wv);
	CHECK(!WEB.size && wv.h < tall);
	shot("ye_web_smallest");
	WEB.size = (uint8_t)size;
	run(900);

	// bookmarks, and the pages that were looked at
	web_go("paper.test/two");
	web_menu(WM_MARK);
	CHECK(webkeep_find(KEPT_MARKS, "https://paper.test/two") == 3);
	press(WB_MARKS, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Bookmarks") && webkeep_n(KEPT_PAST) > 6 && !strcmp(webkeep_at(KEPT_PAST, 0)->url, "https://paper.test/two"));
	shot("yf_web_marks");
	CHECK(ui_find(1, 3, &x, &y));
	hold(x, y, 700);
	run(250);
	CHECK(ui_sheet_up());
	press(O_SHEET, 0);
	run(250);
	type(" bridge");
	CHECK(ui_find_key('\n', &x, &y));
	tap(x, y);
	run(300);
	CHECK(strstr(webkeep_at(KEPT_MARKS, 3)->title, "bridge"));
	hold(270, 160 + 100 * 3, 20);
	if (ui_top() != &scr_web)
		press(O_BACK, -1);
	run(900);

	// it falls over a page: only it is closed, and it can be opened again
	web_go("paper.test");
	webtask_try_fall = "fell";
	run(300);
	webtask_view(&wv);
	CHECK(wv.state == WT_FELL && ui_find(WB_FELL, -1, &x, &y));
	shot("yg_web_fell");
	press(WB_FELL, -1);
	run(1500);
	CHECK(!strcmp(web_at(), "https://paper.test/") && wv.state == WT_UP);
	webtask_try_fall = "memory";
	run(300);
	webtask_view(&wv);
	CHECK(wv.state == WT_FELL && strstr(wv.why, "memory"));
	press(WB_FELL2, -1);
	run(1000);
	CHECK(ui_find(WB_MARK, 0, &x, &y) && !ui_find(WB_AGAIN, -1, &x, &y));

	// left for a moment it is as it was; left for long its memory is given back, and the page is fetched again, at the same place
	web_go("paper.test");
	drag(270, 800, 270, 500, 300);
	run(1500);
	const int at = web_y();
	asks = sim_web_asks;
	ui_app(&app_radio);
	run(5000);
	ui_app(&app_web);
	run(800);
	CHECK(!strcmp(web_at(), "https://paper.test/") && abs(web_y() - at) < 3 && sim_web_asks == asks);
	ui_app(&app_radio);
	run(95000);
	webtask_view(&wv);
	CHECK(wv.state == WT_OFF);
	ui_app(&app_web);
	run(2500);
	CHECK(!strcmp(web_at(), "https://paper.test/") && abs(web_y() - at) < 3 && sim_web_asks == asks + 1);
	ui_app(&app_maps);			// (the map wants its memory at once)
	ui_tab(1);
	run(300);
	webtask_view(&wv);
	CHECK(wv.state == WT_OFF);
	ui_app(&app_web);
	run(2000);

	// at night, and held sideways
	web_bars();
	S.night = 1;
	d_theme(true);
	run(900);
	shot("yh_web_night");
	WEB.light = WEB_LIGHT;
	run(900);
	shot("yh_web_night_light");
	WEB.light = WEB_LIGHT_AS_SCREEN;
	S.night = 0;
	d_theme(false);
	run(900);
	const uint8_t turns = P4.turns, side = P4.side;
	P4.turns = TURNS_SIDE;
	for (int way = D_LEFT; way <= D_RIGHT; way++) {
		P4.side = way;
		run(1200);
		CHECK(d_way == way);
		web_bars();
		run(300);
		webtask_view(&wv);
		CHECK(wv.w <= D_W - 128 && wv.w > LCD_W);
		if (dir)
			shot(way == D_LEFT ? "yi_web_side" : "yi_web_side_right");
		drag(600, 400, 600, 200, 200);
		run(1200);
		web_go("form.test");
		CHECK(web_find(NULL, 0, &x, &y));
		tap(x, y);
		run(500);
		CHECK(ui_find(WB_HIDE, -1, &x2, &y2));
		type("zl1tst");
		run(300);
		if (dir)
			shot("yi_web_side_typing");
		press(WB_HIDE, -1);
		run(200);
		web_go("paper.test");
	}
	P4.turns = turns;
	P4.side = side;
	run(1200);
	CHECK(d_way == D_UP || turns == TURNS_SIDE);

	// with LilyGO's keyboard: typed straight into the page, and moved with its arrows
	sim_kb_on(true);
	run(300);
	web_go_keys("form.test");
	CHECK(!strcmp(web_at(), "https://form.test/"));
	CHECK(web_find(NULL, 0, &x, &y));
	tap(x, y);
	run(400);
	CHECK(!ui_find(WB_HIDE, -1, &x2, &y2));
	ui_try_key('z', 0);
	ui_try_key('l', 0);
	run(300);
	shot("yj_web_keys");
	ui_try_key(KB_ESC, 0);
	run(100);
	ui_try_key(KB_END, 0);
	run(300);
	CHECK(web_y() > 0);
	ui_try_key(KB_HOME, 0);
	run(300);
	CHECK(web_y() == 0);
	CHECK(web_find(NULL, 0, &x, &y));
	tap(x, y);
	run(300);
	ui_try_key('1', 0);
	run(200);
	sim_kb_on(false);			// pulled off in the middle of it: the keys come up on the screen
	run(300);
	shot("yj_web_keys_off");
	press(WB_HIDE, -1);
	run(300);
	CHECK(ui_find(WB_BACK, -1, &x2, &y2));

	rest_web();

	// nothing is to be kept; and all of it forgotten
	web_menu(WM_SET);
	reach(9, -1);
	run(250);
	CHECK(ui_sheet_up());
	shot("yk_web_forget");
	press(O_YES, -1);
	run(1500);
	press(O_BACK, -1);
	run(800);
	webtask_view(&wv);
	CHECK(!webkeep_n(KEPT_PAST) && webkeep_n(KEPT_MARKS) == 4 && wv.state == WT_UP && ui_find(WB_MARK, 3, &x, &y));
	shot("yk_web_start");

	// with no network it says so
	net_mode(NET_OFF);
	run(1500);
	shot("yl_web_no_net");
	web_go("paper.test");
	CHECK(web_says(NULL));
	shot("yl_web_no_net_page");
	net_mode(NET_WIFI);
	run(9000);
	CHECK(net_up());
	press(WB_AGAIN, -1);
	run(900);
	CHECK(!strcmp(wv.title, "x") || strstr((web_at(), wv.title), "Waikato Paper"));
	webkeep_drop(KEPT_MARKS, 3);
	run(16000);
	apps_open();
	run(400);
}

// What is there when the P4 is switched off: p4-sim --again then switches it on
static void leave_behind(void)
{
	static dm_msg_t mm[DM_MSGS_MAX];
	home();
	apps_open();
	run(100);
	press(1, 1);
	sim_usb = USB_SERIAL;
	run(9000);
	fake_msg_in("ZL2TDK-7", "Leaving the car park now");
	run(6000);
	CHECK(dm32_unread() == 1);
	sim_usb = USB_NONE;
	run(1500);
	CHECK(dm32_msg_send("ZL1ABC-9", "Back at the hut", true, false));
	run(3000);
	CHECK(dm32_msgs(mm, DM_MSGS_MAX) >= 4 && mm[0].state == DMM_QUEUED && !dm_keep_failed());
	{
		FILE *f = fopen("/tmp/dm32msgs.bin", "rb");
		uint8_t head[16] = { 0 };
		CHECK(f && fread(head, 1, 16, f) == 16 && dl_u16(head + 12) == dm32_msgs(mm, DM_MSGS_MAX));
		if (f)
			fclose(f);
		CHECK(access("/tmp/dm32msgs.new", F_OK));
	}
	CHECK(msg_send("ZL1ABC-9", "On the way down"));		// (nobody answers it before the P4 is switched off)
	run(1000);
	CHECK(radio_parked() && msg_at(0)->tries == 0 && msg_at(0)->next_ms);	// (the DM-32 was there a moment ago)
	run(31000);
	CHECK(!radio_parked() && msg_at(0)->tries == 1 && msg_at(0)->next_ms);
	press(O_APPS, 0);
	run(300);
	shot("o1_apps_unread_port_off");
	ui_app(ui_app_complete());
	run(100);
}

// The Wi-Fi (p4/wifi.c): off, on a network that is there, a hotspot; one at a time
extern char sim_net_pw[65], sim_net_asked[65];
extern bool sim_net_lost;
extern uint64_t sim_net_time;
extern int sim_net_times;
bool sim_sta_up(void);
static bool reach_to(int id, int arg, int *x, int *y)	// scrolled to, and where it is then
{
	ui_scroll_to(0);
	run(300);
	for (int i = 0; i < 12 && (!ui_find(id, arg, x, y) || *y > ui_low() - 30); i++)
		drag_at(270, 900, 270, 560, 260);
	rest();
	return ui_find(id, arg, x, y);
}
static bool row_of(const char *ssid, int *x, int *y)	// a network's row in the list as it is now
{
	static net_seen_t n[40];
	const int k = net_list(n, 40);
	for (int i = 0; i < k; i++)
		if (!strcmp(n[i].ssid, ssid))
			return reach_to(6, i, x, y);
	return false;
}
static void tap_net(const char *ssid)
{
	int x, y;
	const bool there = row_of(ssid, &x, &y);
	CHECK(there);
	if (there)
		tap(x, y);
	run(200);
}

// A message by radio to everyone (p4/msgs.c): a row under Messages that says so, one conversation for what goes and comes that way, and everyone first among those
// a message can be to
static void test_everyone(void)
{
	int x, y;
	ui_app(ui_app_complete());
	home();
	const int had = msg_count();
	press(O_TAB, TAB_MSG);
	run(100);
	CHECK(ui_find(4, 0, &x, &y));
	shot("ev0_messages");
	press(4, 0);				// Send to everyone: what to say at once
	run(100);
	CHECK(ui_depth() == 3);
	shot("ev1_writing");
	type("Tea at four");
	press_key_done();
	run(200);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "To everyone") && msg_count() == had + 1);
	const msg_t *m = msg_at(0);
	CHECK(!strcmp(m->peer, MSG_EVERYONE) && m->flags & MSG_ALL && !(m->flags & MSG_IN) && !strcmp(m->text, "Tea at four"));
	home();
	heard("ZL3KEA-7", ":ALL      :Bring the big pot", -88, TL_L_SHARED);
	run(100);
	CHECK(msg_count() == had + 2 && ui_find(O_BANNER, -1, &x, &y));
	shot("ev2_banner");
	heard("ZL3KEA-7", ":ALL      :Bring the big pot", -88, TL_L_SHARED);	// (it is sent three times)
	run(100);
	CHECK(msg_count() == had + 2);
	press(O_BANNER, -1);
	run(200);
	CHECK(!strcmp(ui_top()->title, "To everyone") && ui_depth() == 2 && msg_at(0)->flags & MSG_READ);
	run(70000);
	CHECK(msg_at(1)->tries == 3 && !msg_at(1)->next_ms);
	shot("ev3_everyone");
	home();
	press(O_TAB, TAB_MSG);
	run(100);
	CHECK(ui_top() == &scr_msgs && ui_find(1, 0, &x, &y));
	shot("ev4_list");
	press(1, 0);				// (the newest of the conversations: everyone's)
	run(100);
	CHECK(!strcmp(ui_top()->title, "To everyone"));
	press(O_BACK, -1);
	run(100);
	// a new message: whom it is to begins with everyone
	scr_choose_station("Who is it to?", NULL, scr_compose);
	run(100);
	shot("ev5_who");
	home();
}

// Tropo Chat (p4/chatscr.c): the board under Messages, on a Wi-Fi with a tablet and a Pi. What they say is made here, as host/test_chat.c has it
static uint8_t *le(uint8_t *o, uint64_t v, int n) { while (n--) { *o++ = (uint8_t)v; v >>= 8; } return o; }
static uint8_t *named_(uint8_t *o, const char *s) { *o++ = (uint8_t)strlen(s); memcpy(o, s, strlen(s)); return o + strlen(s); }
static uint8_t *chat_from(uint8_t *b, int what, int kind)
{
	memcpy(b, "TCh1", 4);
	b[4] = (uint8_t)what;
	b[5] = (uint8_t)kind;
	memset(b + 6, 0x40 + kind, 6);
	return b + 12;
}
static uint32_t chat_ip(int kind) { return 0x0001A8C0u | (uint32_t)(20 + kind) << 24; }
static uint32_t chat_now(void) { return app_time() + 946684800u; }
static void chat_hello(int kind, const char *name)
{
	uint8_t b[CHAT_PACKET], *o = chat_from(b, 1, kind);
	o = le(le(le(le(o, (uint64_t)chat_count(), 1), 1, 1), chat_now(), 4), chat_digest(), 8);
	chat_heard(b, (size_t)(named_(o, name) - b), chat_ip(kind), CHAT_PORT);
}
static void chat_says(int kind, uint64_t id, uint32_t ago, const char *who, const char *text, const uint8_t *jpg, size_t n, int w, int h)
{
	uint8_t b[CHAT_PACKET], *o = chat_from(b, 4, kind);
	o = named_(named_(le(le(le(le(o, id, 8), 0, 1), (uint64_t)kind, 1), chat_now() - ago, 4), who), "");
	o = le(o, strlen(text), 2);
	memcpy(o, text, strlen(text));
	o = le(le(le(le(o + strlen(text), n, 4), n ? (uint64_t)w : 0, 2), n ? (uint64_t)h : 0, 2), n ? crc32(0, jpg, (unsigned)n) : 0, 4);
	chat_heard(b, (size_t)(o - b), chat_ip(kind), CHAT_PORT);
}
static void test_chat(void)
{
	int x, y, w = 0, h = 0;
	chat_post_t p;
	chat_ask_t ask;
	photo_id_t id;
	photo_t ph;
	// ---- off the Wi-Fi: it is at the top of Messages all the same, and says so
	net_mode(NET_OFF);
	run(1500);
	ui_app(ui_app_complete());
	home();
	press(O_TAB, TAB_MSG);
	run(100);
	CHECK(ui_find(3, 0, &x, &y) && y < 330 && chat_count() == 0 && !chat_on());
	press(3, 0);
	run(100);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Tropo Chat"));
	shot("ch0_chat_no_wifi");
	press(1, 0);
	run(200);
	CHECK(!strcmp(ui_top()->title, "Wi-Fi"));
	sim_nets[0] = (wifi_net_t){ "Hill Road", -52, WA_WPA2 };		// (one it knows)
	sim_nnets = 1;
	net_mode(NET_WIFI);
	run(7000);
	CHECK(net_up() && chat_on());
	press(O_BACK, -1);
	run(100);
	shot("ch1_chat_nobody");
	// ---- who else is on it
	chat_hello(CHAT_TABLET, "Kiri");
	chat_hello(CHAT_PI, "");
	run(200);
	chat_there_t t[8];
	CHECK(chat_there(t, 8) == 2);
	// ---- the first message asks for a name to go with it; the board has it at once
	press(3, 0);
	run(100);
	CHECK(ui_depth() == 3);
	shot("ch2_chat_name");
	type("Ana");
	press_key_done();
	run(100);
	CHECK(ui_depth() == 3 && chat_count() == 0);
	type("Kettle is on");
	shot("ch3_chat_writing");
	press_key_done();
	run(100);
	CHECK(ui_depth() == 2 && chat_count() == 1 && chat_get(0, &p) && !strcmp(p.text, "Kettle is on") && !strcmp(p.who, "Ana") && p.flags & CHAT_MINE && p.kind == CHAT_P4 && !chat_unread());
	CHECK(p.t > chat_now() - 60 && p.t <= chat_now() + 1);
	// ---- one of somebody else's while it is looked at is on it, and isn't new; elsewhere it is: a banner, a buzz, the badge
	chat_says(CHAT_TABLET, 0x1111, 0, "Kiri", "Two sugars, thanks", NULL, 0, 0, 0);
	run(200);
	CHECK(chat_count() == 2 && !chat_unread());
	home();
	const int buzz = sim_buzzes;
	chat_says(CHAT_PI, 0x2222, 0, "", "The Pi's own words, long enough to go over a line or two of the board: a front is due at about six, so the boat stays on the trailer.", NULL, 0, 0, 0);
	run(100);
	CHECK(sim_buzzes == buzz + 1 && chat_unread() == 1 && ui_find(O_BANNER, -1, &x, &y));
	int badges[TAB_N] = { 0 };
	app_tab_badges(badges);
	CHECK(badges[TAB_MSG] == msg_unread() + 1);
	shot("ch4_chat_banner");
	press(O_BANNER, -1);
	run(200);
	CHECK(!strcmp(ui_top()->title, "Tropo Chat") && ui_depth() == 2 && ui_tab_now() == TAB_MSG && !chat_unread());
	// ---- a photo of theirs: a place for it, the photo once it is here; by itself, and put with the P4's own
	CHECK(photo_count() > 0);
	for (int i = 0; i < photo_count(); i++)
		if (photo_get(i, &ph) && ph.i.w)
			id = ph.id;
	size_t n = 0;
	uint8_t *jpg = photo_jpeg(&id, CHAT_PHOTO, CHAT_SIDE, &n, &w, &h);
	CHECK(jpg && n > 2000 && n <= CHAT_PHOTO && w <= CHAT_SIDE && h <= CHAT_SIDE && w > 100);
	chat_says(CHAT_TABLET, 0x3333, 0, "Kiri", "Look at that", jpg, n, w, h);
	run(300);
	CHECK(chat_ask(&ask) && ask.id == 0x3333 && ask.n >= 1 && ask.ip[0] == chat_ip(CHAT_TABLET) && !chat_photo_here(0x3333));
	shot("ch5_chat_photo_coming");
	CHECK(chat_got(0x3333, jpg, (uint32_t)n));
	run(600);
	CHECK(chat_photo_here(0x3333));
	shot("ch6_chat_photo");
	press(5, chat_count() - 1);
	run(600);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Photo"));
	shot("ch7_chat_photo_alone");
	const int had = photo_count();
	press(UI_ACT0, -1);
	run(400);
	photo_look();
	run(200);
	CHECK(photo_count() == had + 1 && strstr(ui_toast_text(), "with your photos"));
	press(O_BACK, -1);
	run(200);
	// ---- one from here: chosen, a few words with it, packed, on the board
	press(4, 0);
	run(300);
	CHECK(ui_depth() == 3);
	shot("ch8_chat_choose");
	press(1, 0);
	run(200);
	CHECK(ui_depth() == 3);
	run(3000);			// (what is said over the keys' foot goes)
	type("From up here");
	press_key_done();
	run(1500);
	const int k = chat_count();
	CHECK(k == 5 && chat_get(k - 1, &p) && !strcmp(p.text, "From up here") && p.bytes > 1000 && p.w && p.h && chat_photo_here(p.id) && p.flags & CHAT_MINE);
	run(600);
	shot("ch9_chat_photo_sent");
	// ... and from its own page, one of the ways to send it, with no words
	home();
	press(7, T_PHOTOS);
	run(300);
	press(1, 0);
	run(300);
	press(1, -1);
	run(100);
	CHECK(ui_sheet_up());
	shot("chA_photo_ways");
	int way = 0;
	while (ui_find(O_SHEET, way + 1, &x, &y))
		way++;
	press(O_SHEET, way);
	run(300);
	CHECK(ui_depth() == 3 && ui_tab_now() == TAB_MSG);
	press_key_done();
	run(1500);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "Tropo Chat") && chat_count() == k + 1 && chat_get(k, &p) && !p.text[0] && p.bytes && chat_photo_here(p.id));
	// ---- a message of its own is taken down again, everywhere; nobody else's is touched by a finger on it
	const uint64_t mine = p.id;
	press(5, k);
	run(300);
	CHECK(ui_depth() == 3 && !strcmp(ui_top()->title, "Photo"));
	press(UI_ACT1, -1);
	run(100);
	CHECK(ui_sheet_up());
	shot("chB_chat_take_down");
	press(O_YES, -1);
	run(200);
	CHECK(ui_depth() == 2 && chat_count() == k && !chat_photo_here(mine) && chat_get(k - 1, &p) && p.id != mine);
	int own = 0, all = 0, at = 0;	// (one with words: a finger on it)
	for (int i = 0; i < chat_count(); i++) {
		all += chat_get(i, &p) && p.flags & CHAT_MINE;
		if (!strcmp(p.text, "Kettle is on"))
			at = i;
	}
	reach(6, at);
	run(200);
	CHECK(ui_sheet_up());
	press(O_NO, -1);
	run(200);
	CHECK(!ui_sheet_up() && chat_count() == k);
	press(6, at);
	run(200);
	press(O_YES, -1);
	run(200);
	for (int i = 0; i < chat_count(); i++)
		own += chat_get(i, &p) && p.flags & CHAT_MINE;
	CHECK(chat_count() == k - 1 && own == all - 1);
	// ---- the network goes, and what is on the board stays
	net_mode(NET_OFF);
	run(1500);
	CHECK(!chat_on() && chat_count() == k - 1 && chat_there(t, 8) == 0);
	shot("chC_chat_off_again");
	CHECK(access("/tmp/chat.bin", F_OK) == 0);
	net_mode(NET_WIFI);
	run(7000);
	CHECK(net_up());
	// ---- another card is put in, before anything here has looked for one: the photos that come from then on are kept on that one
	char there[300], away[320];
	sd_info_t card;
	snprintf(there, sizeof(there), "%s/chat", sim_sd);
	snprintf(away, sizeof(away), "%s/chat-away", sim_sd);
	sim_sd_in = false;
	hw_sd_info(&card, false);
	CHECK(rename(there, away) == 0);
	sim_sd_in = true;
	run(300);
	chat_says(CHAT_TABLET, 0x4444, 0, "Kiri", "And this", jpg, n, w, h);
	run(300);
	CHECK(chat_got(0x4444, jpg, (uint32_t)n) && chat_photo_here(0x4444) && access(there, F_OK) == 0);
	snprintf(away, sizeof(away), "rm -rf '%s' && mv '%s-away' '%s'", there, there, there);
	CHECK(system(away) == 0);
	free(jpg);
	home();
	apps_open();
}

static void wild_chat(void)			// others post, and take down, and say what isn't anything; photos come, or don't; and it is looked at
{
	static const char *const said[] = { "", "Kettle is on", "K\xC4\x81k\xC4\x81 at the hut", "A line\nand another\n\nand the last of them, which goes on for some way",
					    "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" };
	static const char *const by[] = { "", "Kiri", "A name of 24 bytes, whole", "\xF0\x9F\x91\x8D" };
	uint8_t b[CHAT_PACKET + 40];
	chat_ask_t a;
	chat_post_t p;
	const int kind = (int)rnd(CHAT_KINDS);
	switch (rnd(9)) {
	case 0: case 1: ui_app(ui_app_complete()); scr_chat_open(); break;
	case 2: chat_hello(kind, by[rnd(4)]); break;
	case 3: case 4: {
		static uint8_t jpg[4096];		// (a few of them can be shown, most can't)
		for (size_t i = 0; i < sizeof(jpg); i++)
			jpg[i] = (uint8_t)rnd(256);
		const size_t n = rnd(3) ? 0 : 20 + rnd(sizeof(jpg) - 20);
		chat_says(kind, 1 + rnd(40), rnd(2) ? 0 : rnd(90000), by[rnd(4)], said[rnd(6)], jpg, n, 1 + (int)rnd(1280), 1 + (int)rnd(1280));
		if (rnd(2) && chat_ask(&a))
			(void)chat_got(a.id, rnd(3) ? jpg : NULL, (uint32_t)n);
		break;
	}
	case 5:
		for (size_t i = 0; i < sizeof(b); i++)
			b[i] = (uint8_t)rnd(256);
		if (rnd(4))
			chat_from(b, (int)rnd(7), kind);
		chat_heard(b, rnd(sizeof(b)), chat_ip(kind), CHAT_PORT);
		break;
	case 6:
		if (photo_count()) {
			photo_t ph;
			if (photo_get((int)rnd((uint32_t)photo_count()), &ph))
				chat_with(&ph.id);
		}
		break;
	case 7: chat_post(said[rnd(6)], NULL, 0, 0, 0); break;
	case 8:
		if (chat_count() && chat_get((int)rnd((uint32_t)chat_count()), &p))
			(void)chat_down(p.id);
		break;
	default: break;
	}
}

// The tides' own app, and its page over GPS and maps
static void test_tides(void)
{
	char b[96];
	int x, y;
	const double la = sky.lat, lo = sky.lon, alt = sky.alt;
	// where the GPS says it is: the nearest place's, on the start screen's button and on its own page
	fix(-36.8290, 175.7120, t_now(), 3, 0);
	apps_open();
	run(1500);
	CHECK(says_next("Whitianga"));
	shot("x0_apps_tides");
	press(1, PK_TIDES);
	run(200);
	CHECK(ui_app_now() == &app_tides && ui_top() == &scr_tides && ui_find(O_APPS, 0, &x, &y) && ui_find(O_TAB, 2, &x, &y));
	shot("x1_tides");
	ui_scroll_to(100000);
	run(100);
	shot("x1_tides_foot");
	ui_scroll_to(0);
	// it goes along: down the other coast it is another's
	fix(-37.7990, 174.8740, t_now(), 3, 0);
	run(2500);
	CHECK(says_next("Raglan"));
	shot("x2_tides_raglan");
	fix(-41.2850, 174.7800, t_now(), 3, 0);
	run(2500);
	CHECK(says_next("Wellington"));
	shot("x2_tides_wellington");
	fix(-41.0950, 174.8650, t_now(), 3, 0);
	run(2500);
	CHECK(says_next("Mana Marina"));
	shot("x2_tides_mana");		// (hardly a tide at all)
	fix(-37.0300, 175.8800, t_now(), 3, 0);
	run(2500);
	CHECK(says_next("Tairua"));	// (one that goes by another)
	shot("x2_tides_tairua");
	// a turn passes: the next one is next
	tide_turn_t q[4];
	CHECK(tide_turns(tide_find("Tairua"), app_time(), app_time() + 86400, q, 4) >= 3);
	const uint32_t t0 = app_time();
	app_set_time(q[0].t - 240);
	run(2000);
	shot("x3_tides_turning");
	app_set_time(q[0].t + 5);
	run(2000);
	CHECK(says_next("Tairua"));
	tides_line(b, sizeof(b), true, NULL, 0);
	CHECK(!strncmp(b, q[1].high ? "High" : "Low", 3));
	app_set_time(t0);
	run(1500);
	// day by day: a week on and back, and today again
	press(O_TAB, 1);
	run(200);
	CHECK(ui_top() == &scr_tide_days && ui_find(1, (int)((app_time() + 46800) / 86400u), &x, &y));
	shot("x4_tides_days");
	press(4, -1);
	press(4, -1);
	run(100);
	CHECK(!ui_find(1, (int)((app_time() + 46800) / 86400u), &x, &y) && ui_find(1, (int)((app_time() + 46800) / 86400u) + 14, &x, &y));
	shot("x4_tides_days_on");
	press(2, -1);
	press(3, -1);
	run(100);
	CHECK(ui_find(1, (int)((app_time() + 46800) / 86400u), &x, &y));
	press(1, (int)((app_time() + 46800) / 86400u) + 1);
	run(200);
	CHECK(ui_depth() == 2 && ui_top() != &scr_tide_days);
	shot("x5_tides_tomorrow");
	press(1, -1);
	run(100);
	shot("x5_tides_today");
	press(2, -1);
	press(O_BACK, -1);
	CHECK(ui_top() == &scr_tide_days);
	// the clocks go back on Sunday 4 April 2027: that day has 25 hours, and every one of its highs and lows
	press(4, -1);
	const uint32_t was = app_time();
	app_set_time(9955u * 86400u - 11u * 3600u);	// (two in the morning there, an hour before they do)
	press(3, -1);
	run(1500);
	CHECK(ui_find(1, 9955, &x, &y));
	press(1, 9955);
	run(200);
	shot("x5_tides_long_day");
	press(O_BACK, -1);
	app_set_time(was);
	run(1500);
	// another place: from the list, nearest first; by a part of its name; and the nearest again
	press(O_TAB, 2);
	run(200);
	CHECK(ui_top() == &scr_tide_places && ui_find(2, tide_find("Tairua"), &x, &y));
	shot("x6_tides_places");
	press(UI_ACT0, -1);
	run(100);
	type("waitang");
	shot("x6_tides_find");
	press_key_done();
	run(200);
	CHECK(ui_find(2, tide_find("Waitangi - Chatham Island"), &x, &y) && ui_find(2, tide_find("Waitangi"), &x, &y) && !ui_find(2, tide_find("Tairua"), &x, &y));
	shot("x6_tides_found");
	press(O_TAB, 1);
	press(O_TAB, 2);
	press(2, tide_find("Waitangi - Chatham Island"));
	run(200);
	CHECK(ui_top() == &scr_tides && says_next("Waitangi - Chatham Island"));
	ui_scroll_to(100000);
	run(100);
	shot("x7_tides_chathams");
	ui_scroll_to(0);
	press(O_TAB, 2);
	run(100);
	press(UI_ACT0, -1);
	run(100);
	type("opot");			// (there is no macron to be typed)
	press_key_done();
	run(200);
	CHECK(ui_find(2, tide_find("\xC5\x8Cp\xC5\x8Dtiki Wharf"), &x, &y));
	press(2, tide_find("\xC5\x8Cp\xC5\x8Dtiki Wharf"));
	run(1500);
	CHECK(says_next("\xC5\x8Cp\xC5\x8Dtiki Wharf"));
	shot("x7_tides_picked");
	fix(-36.8290, 175.7120, t_now(), 3, 0);
	run(2500);
	CHECK(says_next("\xC5\x8Cp\xC5\x8Dtiki Wharf"));	// (it stays the one that was picked)
	press(O_TAB, 2);
	press(UI_ACT0, -1);
	run(100);
	type("zz");
	press_key_done();
	run(200);
	shot("x6_tides_none");
	CHECK(!ui_find(2, -1, &x, &y));
	press(UI_ACT0, -1);
	run(100);
	press(1, -1);
	run(1500);
	CHECK(ui_top() == &scr_tides && says_next("Whitianga"));
	// far from all of them it says so, and one can still be picked
	fix(-10.0000, 100.0000, t_now(), 3, 0);
	run(2500);
	CHECK(tides_say("None near here"));
	shot("x8_tides_far");
	press(O_TAB, 1);
	shot("x8_tides_far_days");
	press(100, -1);
	CHECK(ui_top() == &scr_tide_places);
	press(O_TAB, 0);
	// no fix any more: where it was last. And no clock
	fix(-36.8290, 175.7120, t_now(), 3, 0);
	run(2500);
	sky.there = false;
	run(20000);
	CHECK(says_next("Whitianga"));
	shot("x9_tides_no_fix");
	app_set_time(0);
	run(1500);
	CHECK(tides_say("Waiting for the time"));
	shot("x9_tides_no_time");
	press(O_TAB, 1);
	shot("x9_tides_no_time_days");
	app_set_time(t0 + 60);
	sky.there = true;
	run(1500);
	// from GPS and maps it comes up over that, with the way back
	to_apps();
	press(1, PK_MAPS);
	reach(7, T_TIDES);
	run(200);
	CHECK(ui_app_now() == &app_maps && ui_top() == &scr_tides && ui_depth() == 2);
	reach(2, -1);			// the days ahead
	CHECK(ui_top() == &scr_tide_days && ui_depth() == 3);
	press(O_BACK, -1);
	ui_scroll_to(0);
	run(100);
	press(1, -1);
	CHECK(ui_top() == &scr_tide_places && ui_depth() == 3);
	ui_scroll_to(0);
	run(100);
	press(UI_ACT0, -1);
	run(200);
	type("port");
	press_key_done();
	run(300);
	CHECK(ui_top() == &scr_tide_places && !ui_find(2, tide_find("Tauranga"), &x, &y) && !ui_find(1, -1, &x, &y));
	shot("xa_tides_found");
	press(O_BACK, -1);			// back lets go of what was looked for, and then of the page
	run(300);
	CHECK(ui_top() == &scr_tide_places && ui_depth() == 3 && ui_find(1, -1, &x, &y));
	reach(2, tide_find("Tauranga"));
	run(200);
	CHECK(ui_top() == &scr_tides && ui_depth() == 2 && says_next("Tauranga"));
	press(1, -1);
	press(1, -1);
	run(200);
	CHECK(ui_top() == &scr_tides && says_next("Whitianga"));
	press(O_BACK, -1);
	CHECK(ui_top() == &scr_gps_home);
	shot("xa_maps_home_tides");
	CHECK(host_kv_file("/tmp/p4tides.bin", "tides", false));	// (where that was, for the next start)
	to_apps();
	fix(la, lo, t_now(), alt, 0);
	run(1500);
}

// ---- A tablet on the USB cable (p4/tablet.c, docs/cable.md): asked as Tropo Tab asks, through ../main/cable.c ---------------------
#include "cable_ask.h"
#include "p4/json.h"

static char tab_json[12288];
static js_t tab_read(int which)		// its settings (0) or its state (1), whole
{
	const js_t none = { NULL, 0 };
	uint32_t at = 0, len = 0;
	do {
		uint8_t req[6] = { 0, (uint8_t)which };
		size_t n;
		w32(req + 2, at);
		if (ask(0x70, req, 6, &n) != 0 || n < 5 || u32(ans) >= sizeof(tab_json) || at + n - 4 >= sizeof(tab_json))
			return none;
		len = u32(ans);
		memcpy(tab_json + at, ans + 4, n - 4);
		at += (uint32_t)n - 4;
	} while (at < len);
	tab_json[at] = 0;
	return at == len ? js_open(tab_json, len) : none;
}

static int tab_put(const char *json)	// how many of them it refuses. Below 0: it can't read that
{
	static uint8_t req[1100];
	static char back[1100];
	size_t n;
	int c = 0;
	req[0] = 1;
	memcpy(req + 1, json, strlen(json));
	if (ask(0x70, req, strlen(json) + 1, &n) != 0)
		return -1;
	memcpy(back, ans, n);
	const js_t r = js_get(js_open(back, n), "refused");
	js_t l = js_list(r), v;
	while (js_next(&l, &v))
		c++;
	return r.n ? c : -2;
}

static int js_int(js_t v, const char *name)
{
	int64_t x;
	return js_whole(js_get(v, name), INT32_MIN, INT32_MAX, &x) ? (int)x : -99999;
}

static bool js_is(js_t v, const char *name, const char *t)
{
	char b[120];
	return js_text(js_get(v, name), b, sizeof(b)) && !strcmp(b, t);
}

static js_t own_row(js_t set, const char *id)	// one of the rows that say themselves what they are
{
	js_t g = js_list(js_get(set, "own")), group, l, row;
	while (js_next(&g, &group)) {
		l = js_list(js_get(group, "rows"));
		while (js_next(&l, &row))
			if (js_is(row, "id", id))
				return row;
	}
	return (js_t){ NULL, 0 };
}

static void tab_asks(int ms)		// the tablet on the cable for that long: it asks after the state every five seconds
{
	size_t n;
	for (; ms > 0; ms -= 5000) {
		CHECK(ASK(0x70, &n, 0, 1, 0, 0, 0, 0) == 0);
		run(ms < 5000 ? ms : 5000);
	}
}

static void test_tablet(void)
{
	static char v[1024];
	size_t n;
	char b[80];
	const settings_t was = S;
	const p4_cfg_t p4_was = P4;
	const voice_cfg_t voice_was = VOICE;
	const bool wx_was = kestrel_send_wx();
	P4.tablet = TABLET_NONE;
	ui_app(ui_app_complete());
	home();
	press(7, T_SET);
	reach(17, -1);
	CHECK(!strcmp(ui_top()->title, "Tablet") && !cable_there() && !board_keeps());
	shot("t1_tablet_none");
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_FILE, (const uint8_t *)"x", 1, TL_L_FSK15K, -80);
	CHECK(cable_held() == 0);	// none has been on it yet: nothing is kept for one

	// it is found: who it is, and how fast its port goes
	cable_init(came);
	CHECK(ask(0x01, "tropo", 5, &n) == 0 && n == 5);
	CHECK(ask(0x02, NULL, 0, &n) == 0);
	memcpy(v, ans, n);
	v[n] = 0;
	CHECK(has(v, "board", "T-DISPLAY-P4") && has(v, "radio", "SX1262, 433 MHz") && has(v, "baud_max", "921600") && strstr(v, "LINK_MSG") && strstr(v, "BOARD"));
	CHECK(ask(0x0B, NULL, 0, &n) == 0 && n == 29 && memcmp(ans + 6, "TDISP4\xA1\xB2\xC3\xD4\xE5\xF6", 12) == 0);
	CHECK(ASK(0x70, &n, 2, 1) == 0);
	run(60);
	CHECK(cable_there() && board_keeps() && !strcmp(ui_toast_text(), "Connected over USB"));
	CHECK(ASK(0x70, &n, 4, 0, 0x10, 0x0E, 0) == 0 && cable_baud() == 921600);
	tab_asks(3000);
	CHECK(cable_baud() == 921600);
	shot("t2_tablet_on");

	// its settings, as they are
	js_t j = tab_read(0);
	CHECK(j.n && js_is(j, "board", "LilyGO T-Display P4") && js_is(j, "app", "Tropo P4") && js_is(j, "call", S.call) && js_int(j, "ssid") == S.ssid);
	fmt_freq_mhz(b, sizeof(b), S.freq_hz);
	CHECK(js_is(j, "freq_mhz", b) && js_int(j, "power_max") == 22 && js_int(j, "power_dbm") == S.power_dbm && js_true(js_get(j, "dm32")));
	CHECK(js_int(j, "top") == S.top && js_int(j, "calling") == S.calling && js_int(j, "beacon_min") == S.beacon_min && js_int(j, "track_m") >= 5);
	CHECK(!js_get(j, "replies").n && !js_get(j, "usb_charge").n);	// (a T-Beam's)
	js_t l = js_list(js_get(j, "callings")), x;
	int k = 0;
	while (js_next(&l, &x))
		k += js_int(x, "id") == calling_levels[k];
	CHECK(k == CALLING_N);
	l = js_list(js_get(j, "levels"));
	for (k = 0; js_next(&l, &x);)
		k += js_int(x, "id") == tl_ladder[TL_LADDER_FAST + k];
	CHECK(k == TL_LADDER_FAST_LEN);
	CHECK(js_int(own_row(j, "brightness"), "value") == S.brightness && js_int(own_row(j, "brightness"), "max") == 16 &&
	      js_int(own_row(j, "volume"), "value") == VOICE.volume && js_true(js_get(own_row(j, "keep"), "value")));
	static const char *const choices[3] = { "sleep_s", "turns", "saver" };
	for (int i = 0; i < 3; i++) {	// what it is now is one of its choices
		x = own_row(j, choices[i]);
		l = js_list(js_get(x, "options"));
		js_t o, one;
		int64_t num;
		bool there = false;
		for (k = 0; js_next(&l, &o); k++) {
			js_t p = js_list(o);
			CHECK(js_next(&p, &one) && js_whole(one, 0, 100000, &num) && js_next(&p, &one) && js_text(one, b, sizeof(b)) && b[0]);
			there |= num == js_int(x, "value");
		}
		CHECK(k >= 3 && there);
	}

	// ... and its state
	j = tab_read(1);
	CHECK(j.n && js_int(j, "battery_pct") == hw_battery_pct() && js_is(j, "gps", G.fix ? "fix" : "looking") && js_is(j, "radio", "listening"));
	l = js_list(js_get(j, "own"));
	CHECK(js_next(&l, &x) && x.n > 10 && js_next(&l, &x) && !js_next(&l, &x));

	// changed from there: at once, with what is on its screen
	CHECK(tab_put("{\"call\":\"zl2tdk\",\"ssid\":9,\"freq_mhz\":\"433.9125\",\"power_dbm\":14,\"beacon_text\":\"  On the {boat|~ \",\"beacon_min\":10}") == 0);
	CHECK(!strcmp(S.call, "ZL2TDK") && S.ssid == 9 && S.freq_hz == 433912500u && S.power_dbm == 14 && !strcmp(S.beacon_text, "On the boat") && S.beacon_min == 10);
	run(60);
	CHECK(!strcmp(ui_toast_text(), "Set from the tablet"));
	snprintf(v, sizeof(v), "{\"calling\":%d,\"top\":%d,\"trim_ppm\":-1.25,\"track_m\":25,\"beacon_wx\":%s}", calling_levels[CALLING_N - 1], tl_ladder[TL_LADDER_FAST + 1],
		 wx_was ? "false" : "true");
	CHECK(tab_put(v) == 0 && S.calling == calling_levels[CALLING_N - 1] && S.top == tl_ladder[TL_LADDER_FAST + 1] && S.trim_cppm == -125 && kestrel_send_wx() != wx_was);
	nav_view_t nv;
	navigate_poll(hw_ms());
	here(&nv);
	CHECK(nv.set.log_m == 25);
	CHECK(tab_put("{\"brightness\":5,\"night\":true,\"sleep_s\":300,\"turns\":0,\"beep\":false,\"buzz\":false,\"volume\":9,\"saver\":2,\"gps_stays\":true}") == 0);
	CHECK(S.brightness == 5 && sim_light == p4_backlight_level() && S.night && th_night && P4.sleep_s == 300 && P4.turns == TURNS_HELD && !S.beep_msg && !P4.buzz &&
	      VOICE.volume == 9 && P4.saver == SAVER_NEVER && P4.gps_stays);
	run(200);
	shot("t3_tablet_night");
	// what it can't be is refused, each with its reason, and the rest goes in; what isn't a setting is left out
	CHECK(tab_put("{\"call\":\"ZL\",\"ssid\":16,\"freq_mhz\":\"868.0\",\"power_dbm\":30,\"calling\":99,\"top\":250,\"beacon_min\":3,\"brightness\":0,"
		      "\"sleep_s\":31,\"turns\":7,\"volume\":4}") == 10);
	CHECK(VOICE.volume == 4 && !strcmp(S.call, "ZL2TDK") && S.ssid == 9 && S.freq_hz == 433912500u && S.power_dbm == 14 && S.brightness == 5 && P4.sleep_s == 300);
	CHECK(tab_put("{\"call\":\"ZL2TDKLONG\",\"freq_mhz\":true,\"screen_off\":3,\"ext_antenna\":true,\"version\":\"9\"}") == 2 && P4.ext_antenna == p4_was.ext_antenna);
	CHECK(tab_put("[1,2]") < 0 && tab_put("{\"ssid\":}") < 0 && tab_put("{}") == 0);
	CHECK(tab_put("{\"night\":false}") == 0 && !th_night);
	// the APRS page's three, which it changes another way
	CHECK(ASK(0x11, &n, 5, 3, 7, 0, 0, 0) == 0 && S.ssid == 7 && ASK(0x11, &n, 5, 3, 99, 0, 0, 0) != 0 && S.ssid == 7);
	uint8_t aprs[6] = { 5, 29 };
	w32(aprs + 2, 432562500u);
	CHECK(ask(0x11, aprs, 6, &n) == 0 && S.freq_hz == 432562500u);
	w32(aprs + 2, 144575000u);
	CHECK(ask(0x11, aprs, 6, &n) != 0 && S.freq_hz == 432562500u);
	CHECK(ASK(0x11, &n, 5, 27, 0, 0, 0, 0) == 0 && kestrel_send_wx() && ASK(0x11, &n, 5, 27, 1, 0, 0, 0) == 0 && !kestrel_send_wx());

	// anything at all for its settings: nothing is ever put where it can't be
	static const char *const names[] = { "call", "ssid", "freq_mhz", "power_dbm", "radio_on", "calling", "top", "beacon_min", "beacon_text", "trim_ppm", "track_m",
					     "beacon_wx", "brightness", "night", "sleep_s", "turns", "beep", "buzz", "volume", "keep", "saver", "gps_stays", "own", "x" };
	int took = 0;
	srand(29);
	for (int i = 0; i < 4000; i++) {
		size_t o = 1;
		v[0] = '{';
		for (int q = 1 + rand() % 5; q > 0; q--) {
			o += (size_t)snprintf(v + o, sizeof(v) - o, "\"%s\":", names[(unsigned)rand() % (sizeof(names) / sizeof(names[0]))]);
			switch (rand() % 8) {
			case 0: o += (size_t)snprintf(v + o, sizeof(v) - o, rand() % 2 ? "true" : "false"); break;
			case 1: o += (size_t)snprintf(v + o, sizeof(v) - o, "\"%c%c%c%c\"", 'A' + rand() % 26, '0' + rand() % 10, rand() % 3 ? 'x' : '-', "7 .a"[rand() % 4]); break;
			case 2: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d.%02d", rand() % 1000 - 100, rand() % 100); break;
			case 3: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d", (int)((unsigned)rand() << 8 ^ (unsigned)rand())); break;
			case 4: o += (size_t)snprintf(v + o, sizeof(v) - o, "[%d,{\"id\":null}]", rand() % 9); break;
			case 5: o += (size_t)snprintf(v + o, sizeof(v) - o, "\"43%d.%03d\"", rand() % 12, rand() % 1000); break;
			default: o += (size_t)snprintf(v + o, sizeof(v) - o, "%d", rand() % 40 - 3); break;
			}
			v[o++] = q > 1 ? ',' : '}';
		}
		if (rand() % 20 == 0)
			o -= 1 + (size_t)rand() % (o / 2);
		v[o] = 0;
		took += tab_put(v) >= 0;
		const size_t len = strlen(S.call);
		int num;
		bool sleep_ok = false;
		for (k = 0; p4_sleep_option(k, &num); k++)
			sleep_ok |= num == P4.sleep_s;
		const bool ok = len >= 3 && len <= 6 && S.ssid <= 15 && freq_ok(S.freq_hz) && S.power_dbm >= hw_rf_min_dbm() && S.power_dbm <= hw_rf_max_dbm() &&
			  calling_levels[calling_index(S.calling)] == S.calling && S.beacon_min <= 30 && strlen(S.beacon_text) < 36 && abs(S.trim_cppm) <= 2000 &&
			  S.brightness >= 1 && S.brightness <= 16 && sleep_ok && P4.turns < TURNS_N && VOICE.volume >= 1 && VOICE.volume <= VOICE_VOL_MAX &&
			  P4.saver < SAVER_N && (P4.tablet == TABLET_KEEP || P4.tablet == TABLET_DONT) && tab_read(0).n;
		if (!ok || i == 3999)
			CHECK(ok && took > 3000);
		if (!ok)
			break;
	}
	// as they were
	S = was;
	P4 = p4_was;
	VOICE = voice_was;
	P4.tablet = TABLET_KEEP;
	kestrel_set_send_wx(wx_was);
	settings_save();
	p4_save();
	voice_save();
	d_theme(S.night);
	hw_backlight(p4_backlight_level());
	ui_sleep_after(p4_sleep_s());
	app_wx_sources();

	// the weather a Kestrel on the tablet sends
	char body[] = "WIMDA,30.0594,I,1.0180,B,14.5,C,,,72.0,,9.5,C,,T,,M,,N,,M", line[100];
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	run(60);
	cable_feed((const uint8_t *)line, strlen(line));
	weather_t w;
	CHECK(weather_local(&w, hw_ms()) && w.temp_c10 == 145 && w.press_hpa10 == 10180);

	// with its own radio held off for a DM-32UV: it says so, and takes nothing for the air
	const bool parked = radio_parked();
	radio_park(true);
	j = tab_read(1);
	CHECK(js_text(js_get(j, "radio"), b, sizeof(b)) && !strncmp(b, "held off", 8));
	uint8_t begin[27] = { 16, 1, 0, 0, 0, TL_PT_TEXT, 1, 0, 0, 0, 0, 5 };
	memcpy(begin + 19, "ZL2XYZ-9", 8);
	CHECK(ask(0x2F, begin, 27, &n) == 0 && ans[0] == COMP_E_RADIO && n > 20 && memmem(ans, n, "DM-32UV", 7));
	radio_park(false);
	CHECK(ask(0x2F, begin, 27, &n) == 0 && ans[0] == COMP_OK);
	radio_park(parked);

	// the screen off: its GPS goes on for as long as the tablet asks
	home();
	S.beacon_min = 0;
	const uint16_t every = W.every_min;
	W.every_min = 0;
	P4.gps_stays = 0;
	here(&nv);
	const bool log = nv.log_on;
	navigate_set_log(false);
	navigate_stop();
	navigate_poll(hw_ms());
	tab_asks(5000);
	if (!ui_asleep())
		sim_button = HW_BTN_PRESS;
	tab_asks(30000);
	CHECK(ui_asleep() && cable_there() && !sim_gps_rests);
	run(16000);
	CHECK(!cable_there() && sim_gps_rests);
	sim_button = HW_BTN_PRESS;
	run(100);
	CHECK(!ui_asleep() && !sim_gps_rests);
	navigate_set_log(log);
	W.every_min = every;
	S = was;
	settings_save();

	// it is away: what comes waits for it, until it has it
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_FILE, (const uint8_t *)"notes.txt", 9, TL_L_FSK15K, -80);
	CHECK(cable_held() == 1);
	press(7, T_SET);
	reach(17, -1);
	run(1200);
	tablet_line(b, sizeof(b));
	CHECK(!strcmp(b, "1 message waits for it"));
	shot("t4_tablet_waits");
	CHECK(ASK(0x2F, &n, 21, 0, 0, 0, 0) == 0 && ans[0] == 1);
	uint8_t next[5] = { 21, ans[1], ans[2], ans[3], ans[4] };
	CHECK(ask(0x2F, next, 5, &n) == 0 && ans[0] == 0 && cable_held() == 0);
	run(16000);
	press(1, -1);			// nothing more is to wait
	CHECK(P4.tablet == TABLET_DONT);
	cable_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_FILE, (const uint8_t *)"notes.txt", 9, TL_L_FSK15K, -80);
	CHECK(cable_held() == 0);
	CHECK(ASK(0x01, &n, 7) == 0);
	run(60);
	CHECK(P4.tablet == TABLET_DONT);	// (and it stays so when the tablet is back)
	const int lines = msg_count();
	aprs_on_deliver("ZL2XYZ-9", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"You are there", 13, TL_L_FSK15K, -80);
	CHECK(cable_held() == 1 && msg_count() == lines + 1);	// (off the link it goes both ways: to the tablet, and among the messages here)
	msg_delete_one(0);
	cable_unplugged();
	run(60);
	CHECK(!cable_there() && cable_baud() == 115200);
	press(1, -1);
	CHECK(P4.tablet == TABLET_KEEP);
	// kept, with the rest of its settings; and one that was saved before there was this has none on it yet
	p4_load();
	CHECK(P4.tablet == TABLET_KEEP && P4.sleep_s == p4_was.sleep_s);
	const p4_cfg_t now = P4;
	P4.version = 3;
	CHECK(hw_kv_set("p4", &P4, offsetof(p4_cfg_t, tablet)));
	p4_load();
	CHECK(P4.version == 4 && P4.tablet == TABLET_NONE && P4.sleep_s == now.sleep_s && P4.map_show == now.map_show);
	P4 = p4_was;
	p4_save();
	home();
	to_apps();
}

static void test_wifi(void)
{
	static const wifi_net_t around[6] = {
		{ "Hill Road", -52, WA_WPA2 }, { "Neighbours 24", -78, WA_WPA3 }, { "Coffee Cart", -66, WA_OPEN }, { "Old Router", -70, WA_OLD },
		{ "Campus", -74, WA_COMPANY }, { "K\xC4\x81k\xC4\x81 Hut", -81, WA_WPA2 },
	};
	net_view_t v;
	int x, y;
	memcpy(sim_nets, around, sizeof(around));
	sim_nnets = 6;
	sim_joins = 0;
	snprintf(sim_net_pw, sizeof(sim_net_pw), "hamilton2468");
	apps_open();
	run(400);
	shot("w0_apps_wifi");
	press(UI_ACT1, -1);
	run(300);
	net_view(&v);
	CHECK(!strcmp(ui_top()->title, "Wi-Fi") && v.mode == NET_OFF && v.state == NS_OFF && !net_up() && hw_c6_state() == C6_OFF);
	shot("w1_wifi_off");
	press(2, -1);		// on a network that is there
	run(1500);
	net_view(&v);
	CHECK(v.mode == NET_WIFI && v.state == NS_LOOKING && v.looking && hw_c6_state() == C6_ON && sim_sta_up() && !web_on());
	run(1500);
	net_view(&v);
	CHECK(v.state == NS_NONE && !v.looking && !sim_joins);	// (it knows none yet)
	shot("w2_wifi_networks");
	// a password that isn't it, and then the same put right
	tap_net("Hill Road");
	type("hamilton2469");
	shot("w3_wifi_password");
	press_key_done();
	run(600);
	net_view(&v);
	CHECK(v.state == NS_JOINING && !strcmp(v.ssid, "Hill Road") && sim_joins == 1);
	shot("w4_wifi_joining");
	run(2500);
	net_view(&v);
	CHECK(v.state == NS_NONE && strstr(v.why, "didn't take that password") && !net_up() && sim_joins == 1);
	shot("w5_wifi_wrong");
	tap_net("Hill Road");
	CHECK(ui_find_key(8, &x, &y));	// (what was typed is there, to put right)
	tap(x, y);
	type("8");
	press_key_done();
	sim_net_time = 1798500000123ull;
	run(3000);
	net_view(&v);
	CHECK(v.state == NS_ON && net_up() && !strcmp(sim_net_asked, "hamilton2468") && !strcmp(v.ip, "192.168.1.57") && v.rssi == -52 && !v.why[0]);
	shot("w6_wifi_on");
	// the time: not asked for while the GPS has it; when it hasn't, from the network, and one that has none is asked less and less
	{
		const uint32_t was = app_time(), ms = sim_ms;
		const int t0 = t_now();
		CHECK(G.fix && sim_net_times == 0);
		sky.there = false;
		sim_net_time = 0;
		run(61000);
		CHECK(sim_net_times == 1 && app_time() - was < 90u && net_up());
		run(55000);
		CHECK(sim_net_times == 1);
		run(10000);
		CHECK(sim_net_times == 2);
		run(125000);
		CHECK(sim_net_times == 3);
		run(245000);
		CHECK(sim_net_times == 4);
		sim_net_time = 1798500000123ull;
		run(485000);
		CHECK(sim_net_times == 5 && app_time() >= 1798500000u - 946684800u && app_time() - (1798500000u - 946684800u) < 30u);
		run(900000);
		CHECK(sim_net_times == 5);
		fix(sky.lat, sky.lon, t0 + (int)((sim_ms - ms) / 1000u), sky.alt, sky.knots);	// (the GPS's is the time again)
		run(2500);
		CHECK(G.fix && app_time() - was - (sim_ms - ms) / 1000u + 3u < 6u);
	}
	press(5, -1);
	run(200);
	CHECK(ui_sheet_up());
	shot("w7_wifi_now");
	ui_sheet_close();
	run(300);
	// what it won't join, and one that anybody can
	tap_net("Old Router");
	CHECK(ui_sheet_up());
	shot("w8_wifi_old");
	ui_sheet_close();
	run(200);
	tap_net("Campus");
	CHECK(ui_sheet_up() && sim_joins == 2);
	ui_sheet_close();
	run(200);
	tap_net("Coffee Cart");
	CHECK(ui_sheet_up());
	shot("w9_wifi_open");
	press(O_YES, -1);
	run(3000);
	net_view(&v);
	CHECK(v.state == NS_ON && !strcmp(v.ssid, "Coffee Cart") && !sim_net_asked[0] && sim_joins == 3);
	// it goes, and comes back: found again by itself, the stronger of the two it knows
	sim_net_lost = true;
	sim_nnets = 0;
	run(9000);
	net_view(&v);
	CHECK(v.state == NS_NONE && !net_up() && strstr(v.why, "out of reach"));
	shot("wa_wifi_gone");
	sim_net_lost = false;
	sim_nnets = 6;
	run(25000);
	net_view(&v);
	CHECK(v.state == NS_ON && !strcmp(v.ssid, "Hill Road") && !strcmp(sim_net_asked, "hamilton2468"));
	// left, it stays off it until it is asked for; forgotten, its password has gone
	press(5, -1);
	press(O_SHEET, 0);
	run(30000);
	net_view(&v);
	CHECK(v.state == NS_NONE && !net_up());
	tap_net("Hill Road");
	CHECK(ui_sheet_up());
	shot("wb_wifi_kept");
	press(O_SHEET, 0);
	run(3000);
	CHECK(net_up());
	tap_net("Coffee Cart");
	press(O_SHEET, 2);
	run(300);
	static net_seen_t n[40];
	const int k = net_list(n, 40);
	int kept = 0;
	for (int i = 0; i < k; i++)
		kept += n[i].kept;
	CHECK(kept == 1 && net_up());
	// a hotspot in its place, and back to it after: here, and from the phone app's page
	reach(3, -1);
	run(1500);
	net_view(&v);
	CHECK(v.mode == NET_HOTSPOT && v.state == NS_ON && web_on() && !sim_sta_up() && !net_up());
	shot("wc_wifi_hotspot");
	reach(2, -1);
	run(6000);
	net_view(&v);
	CHECK(v.mode == NET_WIFI && v.state == NS_ON && !web_on() && sim_sta_up() && !strcmp(v.ssid, "Hill Road"));
	press(O_BACK, -1);
	scr_phone_open();
	run(500);
	net_view(&v);
	CHECK(!web_on() && v.mode == NET_WIFI && net_up());	// (it isn't taken off its network without being asked)
	shot("wd_phone_on_wifi");
	press(1, -1);
	run(1500);
	CHECK(web_on() && !net_up());
	reach(2, -1);
	run(7000);
	CHECK(!web_on() && net_up());
	press(O_BACK, -1);
	// nobody uses the hotspot: it goes off, and the Wi-Fi is as it was
	net_hotspot(true);
	run(1500);
	CHECK(web_on());
	sim_ms += WEB_MIN * 60000u;
	run(7000);
	CHECK(!web_on() && net_up());
	// with the screen off and nothing using it, it rests; and is there again with the screen
	ui_sleep_after(30);
	run(40000);
	CHECK(ui_asleep() && net_up());
	sim_ms += 280000u;
	run(3000);
	CHECK(ui_asleep() && !sim_sta_up() && !net_up() && hw_c6_state() == C6_OFF);
	sim_button = HW_BTN_PRESS;
	run(6000);
	CHECK(!ui_asleep() && net_up());
	ui_sleep_after(0);
	// the settings say it too, and it can be turned off
	scr_settings_open();
	run(200);
	reach(16, -1);
	run(300);
	CHECK(!strcmp(ui_top()->title, "Wi-Fi"));
	reach(1, -1);
	run(1000);
	net_view(&v);
	CHECK(v.mode == NET_OFF && v.state == NS_OFF && !sim_sta_up() && hw_c6_state() == C6_OFF);
	// the chip doesn't answer
	sim_c6 = false;
	press(2, -1);
	run(1000);
	net_view(&v);
	CHECK(v.state == NS_FAILED && v.why[0]);
	shot("we_wifi_failed");
	sim_c6 = true;
	reach(9, -1);
	run(7000);
	CHECK(net_up());	// (and this is how it is left: on, for the next start)
	run(100);
	CHECK(host_kv_file("/tmp/p4nets.bin", "wifinets", false));
	press(O_BACK, -1);
	press(O_BACK, -1);
}

// p4-sim --again [folder]: the P4 switched on after p4-sim's own run, with what that left in it
static void test_again(void)
{
	static dm_msg_t mm[DM_MSGS_MAX];
	int x, y;
	fake_reset();
	CHECK(host_kv_file("/tmp/p4nets.bin", "wifinets", true));
	CHECK(host_kv_file("/tmp/p4tides.bin", "tides", true));
	CHECK(host_kv_file("/tmp/p4mail.bin", "dmmail", true));
	CHECK(host_kv_file("/tmp/p4fw.bin", "dmfw", true));
	(void)remove("/tmp/dm32mail.bin");
	CHECK(!rename("/tmp/dm32mail.was", "/tmp/dm32mail.bin"));	// (the list, as it was before the last email came)
	sim_nets[0] = (wifi_net_t){ "Hill Road", -63, WA_WPA2 };
	sim_nnets = 1;
	snprintf(sim_net_pw, sizeof(sim_net_pw), "hamilton2468");
	apps_start();
	run(600);
	CHECK(ui_app_now() == &app_picker && !ui_find(O_BANNER, -1, &x, &y));	// (nothing has just come)
	CHECK(msg_at(0) && !strcmp(msg_at(0)->text, "On the way down") && msg_at(0)->flags & MSG_FAILED && !msg_at(0)->next_ms);
	CHECK(tides_say(", Whitianga") || tides_say("Waiting for the time"));	// (no fix yet: whose tides they were last)
	shot("q0_again_apps");
	// it was switched off while it put Tropo on the radio, which has waited since: that is said, and it is gone on with
	{
		char git[9];
		fake_stub_whole();
		FS.in = true;
		sim_usb = USB_SERIAL;
		press(1, 1);
		run(12000);
		CHECK(fw_waits() && fw_half(git) && !strcmp(git, "cccc3333") && fb_count() == 2 && fb_get("cccc3333", NULL) && dm_now()->state != DM_READY);
		shot("q0_again_waits");
		press(O_TAB, 4);
		reach(12, -1);
		run(400);
		press(7, -1);
		run(200);
		press(O_YES, -1);
		CHECK(fw_for(200000) && fw_job()->ok && !strcmp(FK.git, "cccc3333") && fake_stub_whole() && !FS.wrong && !FS.hasty && !fw_half(git));
		run(300);
		shot("q0_again_went_on");
		fake_reset();
		sim_usb = USB_NONE;
		press(O_TAB, 0);
		apps_open();
		run(600);
	}
	// it goes back to the network it was on, with the password it keeps
	run(5000);
	CHECK(net_up() && sim_joins == 1 && !strcmp(sim_net_asked, "hamilton2468"));
	char ana[CHAT_NAME + 1];		// (Tropo Chat's board, whose it is, and that all of it was read)
	chat_post_t cp;
	CHECK(chat_count() == 5 && chat_name(ana, sizeof(ana)) && !strcmp(ana, "Ana") && !chat_unread() && chat_get(0, &cp) && !strcmp(cp.text, "Two sugars, thanks"));
	int n = dm32_msgs(mm, DM_MSGS_MAX);
	CHECK(n >= 4 && dm32_unread() == 1 && mm[0].state == DMM_NOT_SENT && !strcmp(mm[0].text, "Back at the hut"));
	CHECK(mm[1].state == DMM_IN && !mm[1].read && !strcmp(mm[1].text, "Leaving the car park now"));
	press(1, 1);
	press(O_TAB, 1);
	run(600);
	shot("q1_again_messages");
	press(1, 1);
	CHECK(ui_depth() == 2 && !strcmp(ui_top()->title, "ZL2TDK-7") && dm32_unread() == 0);
	press(O_BACK, -1);
	// one that never went: tapped, it goes again as a new one, once there is a radio
	press(1, 0);
	CHECK(!strcmp(ui_top()->title, "ZL1ABC-9") && ui_find(2, (int)mm[0].id, &x, &y));
	shot("q2_again_not_sent");
	tap(x, y);
	CHECK(ui_sheet_up());
	shot("q3_again_send_it");
	press(O_YES, -1);
	run(300);
	CHECK(dm32_msgs(mm, DM_MSGS_MAX) == n + 1 && mm[0].state == DMM_QUEUED && mm[1].state == DMM_NOT_SENT);
	sim_usb = USB_SERIAL;
	run(9000);
	CHECK(FK.nmsg == 1 && !strcmp(FK.msg[0].text, "Back at the hut") && !strcmp(FK.msg[0].from, "ZL1ABC-9"));
	fake_msg_end(2);
	run(4000);
	CHECK(dm32_msgs(mm, DM_MSGS_MAX) == n + 1 && mm[0].state == DMM_DELIVERED);
	shot("q4_again_delivered");
	press(O_BACK, -1);
	// the mailbox is as it was left
	press(O_TAB, 4);
	reach(7, -1);
	run(400);
	CHECK(!strcmp(ui_top()->title, "Packet radio") && !dm32_pkt_wanted());
	press(5, -1);
	run(400);
	CHECK(dm_pkt_new() == 0 && ui_find(1, 1, &x, &y) && ui_find(1, 2, &x, &y));
	shot("q4_again_mailbox");
	press(O_BACK, -1);
	press(O_BACK, -1);
	reach(8, -1);
	run(400);
	CHECK(!strcmp(ui_top()->title, "Voice memos") && dm_memo_new() == 0 && ui_find(3, 2, &x, &y));
	press(O_BACK, -1);
	// what went as data is there too, both ways'; the radio isn't put into data mode again by itself
	for (int way = 0; way < 2; way++) {
		reach(9, way);
		run(400);
		CHECK(!strcmp(ui_top()->title, way ? "70 cm link" : "DMR data") && dm_data_new() == 0 && !dm32_dg_wanted() && !dm32_lk_wanted());
		press(2, -1);
		run(1500);
		CHECK(ui_depth() == 3 && ui_find(4, -1, &x, &y));
		shot(way ? "q4_again_link" : "q4_again_dmr_data");
		press(O_BACK, -1);
		press(O_BACK, -1);
	}
	// ... and mail: what the list had, and one that came after it was last written; how it is set up; the one that was half written
	{
		mail_t m;
		int unread = 0;
		CHECK(mail_cfg()->role == MLR_FIELD && !strcmp(mail_cfg()->home, "ZL1TST-10"));
		CHECK(mail_count(MB_IN, &unread) == 9 && unread == 7 && mail_count(MB_OUT, NULL) == 0 && mail_count(MB_SENT, NULL) == 3);
		CHECK(mail_at(MB_IN, 0, &m) && m.num == 530 && !m.read && m.file && !m.photo && !strcmp(m.name, "Pat") && !strcmp(m.who, "pat@example.com") && !strcmp(m.subject, "The last one"));
		CHECK(mail_at(MB_SENT, 2, &m) && m.state == MS_MAILED);
		reach(10, -1);
		run(400);
		CHECK(!strcmp(ui_top()->title, "Mail") && !dm32_pkt_wanted() && !mail_asking());
		shot("q4_again_mail");
		CHECK(mail_at(MB_IN, 0, &m));
		reach(3, (int)m.id);
		for (int i = 0; i < 30 && !mail_view(); i++)
			run(100);
		CHECK(mail_view() && !mail_view()->gone && !strncmp(mail_view()->e.text, "It has been written down", 24) && mail_view()->kept[0][0]);
		press(O_BACK, -1);
		run(200);
		ui_scroll_to(0);
		reach(5, -1);
		run(400);
		CHECK(!strcmp(ui_top()->title, "Write") && !strcmp(mail_draft()->text, "Half of it"));
		shot("q4_again_mail_draft");
		press(O_BACK, -1);
		press(O_BACK, -1);
	}
	// ... and the codeplug's backups, and what was changed in it and hasn't been written
	{
		cb_t b;
		CHECK(cb_count() >= 4 && cb_at(0, &b) && b.channels == 9 && !strcmp(b.name, "ZL1TST"));
		reach(11, -1);
		run(1500);
		CHECK(!strcmp(ui_top()->title, "Codeplug") && cps_now()->there && cps_now()->d.all == 1 && cps_now()->d.radio && !strcmp(cps_now()->r.name, "ZL1TSTx"));
		shot("q4_again_codeplug");
		press(8, -1);
		run(200);
		press(O_YES, -1);
		run(3000);
		CHECK(!cps_now()->d.all);
		press(O_BACK, -1);
	}
	press(O_TAB, 1);
	press(1, 0);
	press(O_BACK, -1);
	// and it can't be written down: said on the page, and tried again
	CHECK(!mkdir("/tmp/dm32msgs.new", 0700));
	fake_msg_in("ZL3DEF-7", "Anyone on 575?");
	run(8000);
	CHECK(dm_keep_failed());
	shot("q5_again_not_kept");
	CHECK(!rmdir("/tmp/dm32msgs.new"));
	run(62000);
	CHECK(!dm_keep_failed());
	rest_dm32();
}

// ---- LilyGO's keyboard board --------------------------------------------------------------------------------------
extern int sim_kb_light, sim_kb_lamps;
extern bool sim_kb_quick;
enum { N_SHIFT = 53, N_FN = 51, N_CTRL = 49 };
static int key_no(int c, int *with)	// which of its keys types that, and with which other one held
{
	static const char *const plain = "qwertyuiop", *const home_ = "asdfghjkl", *const low = "zxcvbnm";
	static const struct { char c; uint8_t n; } fn[] = { { '\'', 21 }, { '_', 22 }, { '-', 23 }, { '+', 24 }, { '=', 25 }, { ';', 28 }, { ':', 29 },
		{ '"', 30 }, { '{', 35 }, { ',', 37 }, { '/', 39 }, { '?', 40 }, { '.', 46 } };
	static const struct { uint16_t c; uint8_t n; } other[] = { { K_UP, 50 }, { K_DOWN, 60 }, { K_LEFT, 59 }, { K_RIGHT, 68 }, { K_ENTER, 64 },
		{ KB_ESC, 11 }, { KB_TAB, 54 }, { K_BKSP, 63 }, { KB_APPS, 52 }, { KB_REC, 65 }, { ' ', 56 } };
	const char *p;
	*with = 0;
	if (c >= '1' && c <= '8')
		return 13 + c - '1';
	if (c == '9' || c == '0')
		return c == '9' ? 62 : 67;
	if (c >= KB_F1 && c < KB_F1 + 10)
		return 1 + c - KB_F1;
	if (c == '!') {
		*with = N_SHIFT;
		return 13;
	}
	if (c >= 'A' && c <= 'Z') {
		*with = N_SHIFT;
		c += 32;
	}
	if (c && c < 128 && (p = strchr(plain, c)) != NULL)
		return 21 + (int)(p - plain);
	if (c && c < 128 && (p = strchr(home_, c)) != NULL)
		return 32 + (int)(p - home_);
	if (c && c < 128 && (p = strchr(low, c)) != NULL)
		return 42 + (int)(p - low);
	for (unsigned i = 0; i < sizeof(other) / sizeof(other[0]); i++)
		if (other[i].c == c)
			return other[i].n;
	*with = N_FN;
	for (unsigned i = 0; i < sizeof(fn) / sizeof(fn[0]); i++)
		if (fn[i].c == c)
			return fn[i].n;
	printf("no key of the keyboard types %d\n", c);
	bad++;
	return 0;
}
static void key_down(int c, bool down) { int with; sim_kb_key(key_no(c, &with), down); run(30); }
static void keep(int n, bool down) { sim_kb_key(n, down); run(24); }	// one of those that go with others
static void hit(int c)
{
	int with;
	const int n = key_no(c, &with);
	if (with)
		keep(with, true);
	sim_kb_key(n, true);
	run(48);
	sim_kb_key(n, false);
	run(36);
	if (with)
		keep(with, false);
}
static void typed(const char *s) { for (; *s; s++) hit((unsigned char)*s); }
static bool marked(int id, int arg)
{
	int i, a, box[4];
	const bool is = ui_mark_at(&i, &a, box);
	if (is && i == id && (arg < 0 || a == arg))
		return true;
	printf("(marked: %s %d, %d)\n", is ? "" : "nothing,", i, a);
	return false;
}
static bool none_marked(void) { int i, a, box[4]; return !ui_mark_at(&i, &a, box); }
int map_middle(int32_t *lat, int32_t *lon);	// (map.c)
static int map_lat(void) { int32_t la, lo; map_middle(&la, &lo); return la; }
static int map_lon(void) { int32_t la, lo; map_middle(&la, &lo); return lo; }
static int map_close(void) { int32_t la, lo; return map_middle(&la, &lo); }
static int asked;
static void yes(void *c) { (void)c; asked++; }
static int wpt_total(void)
{
	nav_view_t v;
	navigate_view(&v);
	return (int)v.wpt_count;
}
static bool keyed_for(int ms, bool want)	// the radio's task looks at the key every few milliseconds: it is so all that time
{
	bool all = true;
	for (int t = 0; t < ms; t += 4) {
		sim_ms += 4;
		all &= hw_cw_key() == want;
	}
	return all;
}

static void test_deep_keys(void)		// (from the 3D map's own test, which has it open)
{
	int x, y;
	sim_kb_on(true);
	run(200);
	CHECK(d_way == D_RIGHT);
	sea3d_follow(false);
	sea3d_cam(&(rl_cam_t){ -2300, -1100, -300, 1500, 0.2f, 0.9f, 0, 0 });
	CHECK(deep_rests(9000) && none_marked());
	// the arrows go over the ground: ahead, whichever way it faces, and to the right of that
	hit('n');
	run(800);
	keep(N_SHIFT, true);
	key_down(K_RIGHT, true);
	run(600);
	key_down(K_RIGHT, false);
	keep(N_SHIFT, false);
	CHECK(deep_rests(6000));
	const rl_cam_t a = *sea3d_where();
	CHECK(a.yaw > 0.3f && a.yaw < 1.6f);	// (with Shift it is turned: to face more to the right)
	key_down(K_UP, true);
	run(700);
	CHECK(sea3d_moving());
	key_down(K_UP, false);
	CHECK(deep_rests(6000) && !sea3d_follows());
	const rl_cam_t b = *sea3d_where();
	float gone = hypotf(b.x - a.x, b.y - a.y), way = (b.x - a.x) * sinf(a.yaw) + (b.y - a.y) * cosf(a.yaw);
	CHECK(gone > 0.1f * a.dist && way > 0.97f * gone && fabsf(b.yaw - a.yaw) < 0.02f);
	key_down(K_RIGHT, true);
	run(500);
	key_down(K_RIGHT, false);
	CHECK(deep_rests(6000));
	const rl_cam_t c = *sea3d_where();
	gone = hypotf(c.x - b.x, c.y - b.y);
	way = (c.x - b.x) * cosf(b.yaw) - (c.y - b.y) * sinf(b.yaw);
	CHECK(gone > 0.05f * b.dist && way > 0.96f * gone);	// (the ground's own slope takes it a little aside)
	keep(N_SHIFT, true);			// tilted: farther ahead
	key_down(K_DOWN, true);
	run(900);
	key_down(K_DOWN, false);
	const float low = sea3d_where()->tilt;
	key_down(K_UP, true);
	run(500);
	key_down(K_UP, false);
	keep(N_SHIFT, false);
	CHECK(sea3d_where()->tilt > low + 0.1f);
	const float far = sea3d_where()->dist;
	key_down('i', true);
	run(600);
	key_down('i', false);
	const float near = sea3d_where()->dist;
	CHECK(near < 0.8f * far);
	key_down('o', true);
	run(600);
	key_down('o', false);
	CHECK(sea3d_where()->dist > 1.2f * near && deep_rests(6000));
	// north up, and from above; how deep it is in the middle; its sheet; and back to you
	hit('n');
	hit('v');
	CHECK(deep_rests(6000) && (sea3d_where()->tilt < 0.1f || sea3d_where()->tilt > 0.9f));
	CHECK(!ui_find(8, -1, &x, &y));	// (the button for a closer look at it is on its card)
	hit(K_ENTER);
	run(300);
	CHECK(ui_find(8, -1, &x, &y));
	shot("cb_deep_keys_depth");
	CHECK(marked(8, 0));			// (what can be done with it: the arrows go along that, and Esc puts it away)
	hit(K_RIGHT);
	CHECK(marked(11, 0));
	hit(KB_ESC);
	run(60);
	CHECK(!ui_find(8, -1, &x, &y) && ui_top() == &scr_map && none_marked());
	// M makes a waypoint of what is in the middle; then that is what is there: Enter picks it, and G goes to it
	{
		const uint8_t shown = P4.map_show;
		const int many = wpts_named(NULL);
		nav_view_t v;
		P4.map_show |= MAPS_WAYPOINTS;
		hit('m');
		run(1500);
		CHECK(wpts_named(NULL) == many + 1 && !ui_find(8, -1, &x, &y));
		hit(K_ENTER);
		run(300);
		CHECK(marked(D_GO, 0) && ui_find(D_NEARER, 0, &x, &y));
		hit(KB_ESC);
		run(60);
		CHECK(!ui_find(D_GO, 0, &x, &y) && ui_top() == &scr_map && none_marked());
		CHECK(deep_rests(6000));
		hit('g');
		run(1200);
		navigate_view(&v);
		CHECK(v.target.kind == NAV_TARGET_WPT && ui_find(D_GUIDE, 0, &x, &y));
		navigate_stop();
		run(1200);
		sea3d_follow(false);
		P4.map_show = shown;
		CHECK(deep_rests(6000));
	}
	key_down(K_LEFT, true);			// (held while the sheet comes up, let go of under it)
	run(100);
	hit('l');
	CHECK(ui_sheet_up() && marked(10002, -1));
	key_down(K_LEFT, false);
	hit(KB_ESC);
	CHECK(!ui_sheet_up() && deep_rests(6000));
	hit(' ');
	run(400);
	CHECK(sea3d_follows() == sea3d_has_me());
	// an arrow that is held while a flat map comes in its place, and let go of there, doesn't move it when it is back
	key_down(K_LEFT, true);
	run(200);
	hit('l');
	CHECK(ui_sheet_up());
	press(10002, 0);			// (another map ...)
	press(10002, 0);
	run(300);
	CHECK(deep_state() == DEEP_OFF);
	key_down(K_LEFT, false);
	int32_t la0, lo0, la1, lo1;
	key_down(K_UP, true);
	run(200);
	press(M_DEEP_, -1);
	run(6000);
	CHECK(deep_state() == DEEP_ON && sea3d_moving());	// (it is still down: that one moves too)
	key_down(K_UP, false);
	CHECK(deep_rests(9000));
	const rl_cam_t r = *sea3d_where();
	run(500);
	CHECK(!sea3d_moving() && hypotf(sea3d_where()->x - r.x, sea3d_where()->y - r.y) < 0.01f * r.dist);
	hit('l');
	press(10002, 0);
	press(10002, 0);
	run(300);
	map_middle(&la0, &lo0);
	run(500);
	map_middle(&la1, &lo1);
	CHECK(deep_state() == DEEP_OFF && la0 == la1 && lo0 == lo1);
	press(M_DEEP_, -1);
	CHECK(deep_rests(9000));
	sim_kb_on(false);
	run(900);
	CHECK(deep_rests(6000));
}

static void test_keys(void)
{
	int x, y;
	// put on while the start screen is up: the screens are drawn as it lies on the keys, whatever it feels, and the keys are lit
	sim_pitch = 40;
	sim_roll = 0;
	to_apps();
	run(1000);
	const int way0 = d_way;
	CHECK(!ui_wide() || P4.turns == TURNS_SIDE);
	sim_kb_on(true);
	run(60);
	CHECK(d_way == D_RIGHT && !strcmp(ui_toast_text(), "Keyboard on") && sim_kb_light > 0 && none_marked());
	shot("k0_keyboard_on");
	// the first key only shows what is marked; the next ones move it; Enter opens it
	hit(K_DOWN);
	CHECK(marked(1, PK_RADIO));
	hit(K_DOWN);
	CHECK(marked(1, PK_MAPS));
	hit(K_RIGHT);
	CHECK(marked(1, PK_TIDES));
	shot("k1_apps_marked");
	hit(K_LEFT);
	hit(K_DOWN);
	CHECK(marked(1, PK_WEB));
	hit(K_RIGHT);
	CHECK(marked(1, PK_ALL));
	hit(K_ENTER);
	CHECK(ui_app_now() == ui_app_complete() && ui_top() == &scr_home && marked(1, -1));
	shot("k2_home_marked");
	// a finger hides it, and the next key only shows it again
	tap(D_W - 200, 30);
	CHECK(none_marked());
	hit(K_ENTER);
	CHECK(marked(1, -1) && ui_top() == &scr_home);
	// the tabs
	hit(KB_F1 + 3);
	CHECK(ui_top() == &scr_msgs && ui_tab_now() == TAB_MSG);
	hit(KB_TAB);
	CHECK(ui_top() == &scr_stas);
	hit(KB_TAB);
	CHECK(ui_top() == &scr_home);
	keep(N_SHIFT, true);
	hit(KB_TAB);
	keep(N_SHIFT, false);
	CHECK(ui_top() == &scr_stas);
	hit(KB_F1 + 7);			// (there are five)
	CHECK(ui_top() == &scr_stas);
	hit(KB_APPS);
	CHECK(ui_app_now() == &app_picker);
	press(1, PK_ALL);

	// ---- a message: the letters open an answer, Enter sends it ----
	hit(KB_F1 + 3);
	CHECK(marked(3, 0));				// (Tropo Chat, a message to everyone, and under them the stations)
	hit(K_DOWN);
	CHECK(marked(4, 0));
	hit(K_DOWN);
	CHECK(marked(1, 0));
	hit(K_ENTER);
	CHECK(ui_depth() == 2 && marked(1, 0));		// (the messages with one station, and where an answer is written)
	shot("k3_thread_marked");
	int n = msg_count();
	typed("Nearly there");
	CHECK(ui_depth() == 3 && msg_count() == n);
	CHECK(!ui_find_key('q', &x, &y) && ui_find_key('\n', &x, &y));	// (none of the keys on the screen but the last)
	shot("k4_typed");
	hit(K_ENTER);
	CHECK(ui_depth() == 2 && msg_count() == n + 1 && !strcmp(msg_at(0)->text, "Nearly there"));
	// all that an editor does: the cursor, capitals, marks, a word at a time; what may not be in a message isn't taken
	hit(K_ENTER);
	CHECK(ui_depth() == 3);
	const int buzz = sim_buzzes;
	typed("abcd{");
	CHECK(sim_buzzes == buzz + 1);
	hit(K_LEFT);
	hit(K_LEFT);
	typed("X");
	keep(N_FN, true);
	sim_kb_key(59, true);		// Fn and the left arrow: to its beginning
	run(30);
	sim_kb_key(59, false);
	run(30);
	keep(N_FN, false);
	typed("Hi, ");
	keep(N_FN, true);
	sim_kb_key(68, true);
	run(30);
	sim_kb_key(68, false);
	run(30);
	keep(N_FN, false);
	typed(" one two!?");
	hit(K_BKSP);
	keep(N_CTRL, true);
	hit(K_BKSP);
	keep(N_CTRL, false);
	typed("3/4");
	key_down(K_RIGHT, true);	// (held at the end of it: nowhere further)
	run(900);
	key_down(K_RIGHT, false);
	hit(K_ENTER);
	CHECK(!strcmp(msg_at(0)->text, "Hi, abXcd one 3/4"));
	if (strcmp(msg_at(0)->text, "Hi, abXcd one 3/4"))
		printf("(%s)\n", msg_at(0)->text);
	// one that is held comes again, and Backspace takes all of it back; Esc leaves it unsent
	n = msg_count();
	key_down('z', true);
	run(1500);
	key_down('z', false);
	CHECK(ui_depth() == 3);
	key_down(K_BKSP, true);
	run(4000);
	key_down(K_BKSP, false);
	hit(K_ENTER);			// (nothing: not sent)
	CHECK(ui_depth() == 2 && msg_count() == n);
	typed("no");
	hit(KB_ESC);
	CHECK(ui_depth() == 2 && msg_count() == n && marked(1, 0));
	// the text goes over more lines than one: up and down
	typed("Wide river crossing: water up to my waist, moving over now, wait");
	hit(K_UP);
	typed("Q");
	hit(K_DOWN);
	typed("W");
	shot("k5_typed_long");
	hit(K_ENTER);
	CHECK(msg_count() == n + 1 && strchr(msg_at(0)->text, 'Q') && strrchr(msg_at(0)->text, 'W') > strchr(msg_at(0)->text, 'Q') + 40);
	hit(KB_ESC);
	CHECK(ui_top() == &scr_msgs && marked(1, -1));	// (what was marked there before still is)
	hit(KB_ESC);
	CHECK(ui_top() == &scr_home);

	// ---- a callsign, a frequency, a slider, a switch ----
	scr_radio_open();
	run(60);
	CHECK(marked(1, -1));
	hit(K_DOWN);
	CHECK(marked(2, 0));
	hit(K_ENTER);
	CHECK(ui_depth() == 3);
	keep(N_CTRL, true);
	hit(K_BKSP);
	keep(N_CTRL, false);
	typed("zl0 .t/st");		// (capitals by themselves; and only what is in one)
	shot("k6_callsign");
	hit(K_ENTER);
	CHECK(!strcmp(S.call, "ZL0TST"));
	S.freq_hz = 433100000u;
	reach(4, -1);
	if (ui_sheet_up())
		press(10002, FREQ_SPOTS);
	run(60);
	typed("433.65");
	shot("k7_frequency");
	hit(K_ENTER);
	CHECK(S.freq_hz == 433650000u);
	S.freq_hz = 433100000u;
	hit(KB_ESC);
	scr_settings_open();
	run(60);
	CHECK(marked(1, 0));		// how bright the screen is
	const int bright = S.brightness;
	hit(K_LEFT);
	CHECK(S.brightness == bright - 1);
	key_down(K_RIGHT, true);
	run(700);
	key_down(K_RIGHT, false);
	CHECK(S.brightness > bright && marked(1, 0));
	S.brightness = (uint8_t)bright;
	shot("k8_settings");
	hit(K_DOWN);
	hit(' ');			// the night's colours, on and off
	CHECK(S.night && sim_kb_light > 0 && sim_kb_light < 20);
	hit(' ');
	CHECK(!S.night);
	for (int i = 0; i < 12 && none_marked() + !ui_find(15, 0, &x, &y); i++)
		hit(K_DOWN);
	CHECK(ui_find(14, 0, &x, &y) && ui_find(15, 0, &x, &y));
	ui_mark(14, 0);
	run(24);
	for (int i = 0; i < 6; i++)
		hit(K_LEFT);
	run(60);
	CHECK(kb_light_set() == 0 && sim_kb_light == 0);
	shot("k9_settings_keys");
	for (int i = 0; i < 4; i++)
		hit(K_RIGHT);
	run(60);
	CHECK(kb_light_set() == 4 && sim_kb_light > 20);
	hit(K_DOWN);
	CHECK(marked(15, 0));
	hit(K_ENTER);
	CHECK(ui_depth() == 3);
	shot("l0_what_the_keys_do");
	hit(K_DOWN);
	CHECK(ui_scrolled() > 0 && none_marked());	// (nothing to press there: it goes on)
	hit(KB_ESC);
	hit(KB_ESC);
	CHECK(ui_top() == &scr_home);

	// ---- a sheet of choices, and a question ----
	ui_go(&scr_map);
	run(400);
	CHECK(none_marked());
	hit('l');
	CHECK(ui_sheet_up() && marked(10002, -1));
	shot("l1_sheet_marked");
	hit(KB_ESC);
	CHECK(!ui_sheet_up() && ui_top() == &scr_map && none_marked());
	ui_confirm("Delete every message?", "Delete", true, yes, NULL);
	run(24);
	hit(K_DOWN);
	CHECK(marked(10005, 0));	// (Cancel, for one that can't be undone)
	hit(K_ENTER);
	CHECK(!ui_sheet_up() && asked == 0);
	ui_confirm("Send it again?", "Send", false, yes, NULL);
	run(24);
	CHECK(marked(10004, 0));
	hit(K_ENTER);
	CHECK(!ui_sheet_up() && asked == 1);

	// ---- the map ----
	hit('c');
	run(300);
	int la = map_lat(), lo = map_lon();
	key_down(K_RIGHT, true);
	run(600);
	key_down(K_UP, true);
	run(500);
	key_down(K_RIGHT, false);
	key_down(K_UP, false);
	run(200);
	CHECK(map_lon() > lo + 2000 && map_lat() > la + 1000);
	la = map_lat(), lo = map_lon();
	run(500);
	CHECK(la == map_lat() && lo == map_lon());	// (let go of, it stops)
	shot("l2_map_moved");
	hit(K_ENTER);					// that spot: what can be done with it is marked
	CHECK(marked(8, 0));
	hit(K_RIGHT);
	CHECK(marked(10, 0) && lo == map_lon());	// (the arrows go between those now)
	shot("l3_map_spot");
	const int wpts = wpt_total();
	hit(K_ENTER);
	run(1500);
	CHECK(wpt_total() == wpts + 1);
	CHECK(none_marked());
	key_down(K_LEFT, true);				// one that is held while a sheet comes up doesn't go on for ever after it
	run(200);
	hit('l');
	CHECK(ui_sheet_up());
	key_down(K_LEFT, false);
	hit(KB_ESC);
	lo = map_lon();
	run(400);
	CHECK(lo == map_lon());
	const int close_ = map_close();
	hit('i');
	run(500);
	CHECK(map_close() > close_);
	hit('o');
	hit('-');
	run(500);
	CHECK(map_close() < close_);
	keep(N_SHIFT, true);				// to its buttons
	hit(K_RIGHT);
	CHECK(!none_marked());
	keep(N_SHIFT, false);
	hit(KB_ESC);
	CHECK(none_marked() && ui_top() == &scr_map);
	hit(' ');
	run(300);

	// ---- Morse: the space bar is the key, and only on its own page ----
	hit(KB_F1);
	scr_cw_open();
	run(60);
	CHECK(cw_on() && sim_kb_quick && keyed_for(100, false));
	key_down(' ', true);
	CHECK(keyed_for(200, true));
	shot("l4_cw_space");
	key_down(' ', false);
	CHECK(keyed_for(100, false));
	typed("cq");					// typing begins a text, where the space bar is a space
	CHECK(ui_depth() == 3 && !sim_kb_quick);
	key_down(' ', true);
	CHECK(keyed_for(200, false));
	key_down(' ', false);
	typed("zl0tst");
	key_down(' ', true);				// ... and one that is still down when the page comes back doesn't key
	hit(KB_ESC);
	CHECK(ui_depth() == 2 && keyed_for(200, false));
	key_down(' ', false);
	CHECK(keyed_for(60, false));
	key_down(' ', true);
	CHECK(keyed_for(60, true));
	key_down(' ', false);
	P4.keyer = KEYER_IAMBIC_A;
	key_down(K_LEFT, true);				// paddles: the arrows; dots as long as it is held
	int marks = 0;
	bool was = false;
	for (int i = 0; i < 300; i++) {
		sim_ms += 4;
		const bool k = hw_cw_key();
		marks += k && !was;
		was = k;
	}
	CHECK(marks >= (int)(1200u / (2 * 1200u / CW.wpm)) - 1);
	key_down(K_LEFT, false);
	keyed_for(400, false);
	keep(N_SHIFT, true);				// with Shift they go from button to button, and key nothing
	key_down(K_RIGHT, true);
	CHECK(keyed_for(200, false));
	key_down(K_RIGHT, false);
	keep(N_SHIFT, false);
	P4.keyer = KEYER_STRAIGHT;
	hit(KB_ESC);
	CHECK(!cw_on() && !sim_kb_quick);
	// a contact on the header that is closed already when CW begins (the wrong plug in it) doesn't put the radio on the air
	sim_dot = true;
	scr_cw_open();
	run(60);
	CHECK(keyed_for(300, false));
	sim_dot = false;
	CHECK(keyed_for(40, false));
	sim_dot = true;
	CHECK(keyed_for(40, true));
	sim_dot = false;
	keyed_for(20, false);
	hit(KB_ESC);

	// ---- a memo: the key with the microphone held ----
	scr_voice_to("ZL2TDK-7");
	run(60);
	key_down(KB_REC, true);
	voice_status_t st;
	for (int i = 0; i < 5; i++)
		voice_step();
	voice_status(&st);
	CHECK(st.state == VS_REC && st.talking);
	shot("l5_voice_rec");
	hit(KB_ESC);					// left in the middle: it isn't sent
	run(60);
	for (int i = 0; i < 60; i++)
		voice_step();
	voice_status(&st);
	CHECK(st.state == VS_IDLE);
	key_down(KB_REC, false);

	// ---- a photo, and the photos before and after one ----
	hit(KB_F1);
	const int photos = photo_count();
	scr_camera_open(NULL);
	run(3000);
	CHECK(none_marked());
	hit(' ');
	run(1500);
	CHECK(photo_count() == photos + 1);
	hit(K_ENTER);
	run(1500);
	CHECK(photo_count() == photos + 2);
	hit(K_DOWN);
	CHECK(!none_marked());
	shot("l6_camera_marked");
	hit(KB_ESC);
	CHECK(none_marked() && ui_depth() == 2);
	hit(KB_ESC);
	photo_t p;
	CHECK(photo_get(0, &p));
	scr_photo_open(&p.id);
	run(300);
	char first[40];
	snprintf(first, sizeof(first), "%s", ui_top()->title);
	hit(K_RIGHT);
	CHECK(strcmp(first, ui_top()->title));
	hit(K_LEFT);
	CHECK(!strcmp(first, ui_top()->title));
	hit(K_ENTER);
	CHECK(ui_depth() == 3);
	hit(' ');
	CHECK(ui_depth() == 2);
	hit(K_DOWN);
	CHECK(marked(1, 0));
	shot("l7_photo_marked");
	hit(KB_ESC);
	hit(KB_ESC);
	CHECK(ui_depth() == 1);

	// ---- the small lights; and with the screen off any key brings it back, and does nothing else ----
	heard("ZL2TDK-7", ":ZL0TST-7 :Are you there{77", -90, TL_L_SHARED);
	run(400);
	CHECK(sim_kb_lamps == 2);
	R.state = RADIO_TX;
	run(24);
	CHECK(sim_kb_lamps == 3);
	R.state = RADIO_IDLE;
	run(24);
	CHECK(sim_kb_lamps == 2);
	const int sleeps_ = P4.sleep_s;
	P4.sleep_s = 60;
	ui_sleep_after(60);
	run(31000);
	CHECK(!ui_asleep() && sim_kb_light == 0);	// (the keys are dark before the screen is)
	sim_kb_key(21, true);
	run(30);
	sim_kb_key(21, false);
	run(30);
	CHECK(sim_kb_light > 0);
	run(61500);
	CHECK(ui_asleep() && sim_kb_light == 0);
	int blinks = 0, dark = 0;
	for (int i = 0; i < 900; i++) {
		run(12);
		blinks += sim_kb_lamps == 2;
		dark += sim_kb_lamps == 0;
	}
	CHECK(blinks > 4 && dark > 20 * blinks);
	const scr_t *const before = ui_top();
	key_down(KB_F1 + 1, true);
	CHECK(!ui_asleep() && ui_top() == before);
	key_down(KB_F1 + 1, false);
	CHECK(ui_top() == before);
	hit(KB_F1 + 3);
	CHECK(ui_top() == &scr_msgs);
	scr_thread_open("ZL2TDK-7");
	run(400);
	CHECK(sim_kb_lamps == 0);
	P4.sleep_s = (uint16_t)sleeps_;
	ui_sleep_after(p4_sleep_s());

	// ---- pulled off in the middle of a word: the keys are on the screen again, and what was typed is still there ----
	typed("Bac");
	sim_kb_on(false);
	run(400);
	CHECK(!strcmp(ui_toast_text(), "Keyboard off") && d_way == way0 && ui_find_key('k', &x, &y));
	type("k");
	n = msg_count();
	type("\n");
	CHECK(msg_count() == n + 1 && !strcmp(msg_at(0)->text, "Back") && none_marked());
	// put on with the P4 held the other way round: drawn for that once it is felt, and from then on from the start
	run(300);
	sim_kb_on(true);
	run(100);
	CHECK(d_way == D_RIGHT);
	sim_pitch = 0;
	sim_roll = -90;
	run(1600);
	const int other = d_way;
	sim_roll = 90;
	run(700);
	CHECK(d_way == other);		// (not at once: it may only be on its way somewhere)
	run(900);
	CHECK(ui_wide() && d_way != other && ((other == D_LEFT) != (d_way == D_LEFT)));
	sim_roll = other == D_LEFT ? -90 : 90;
	run(1600);
	CHECK(d_way == D_LEFT && P4.kb_side == D_LEFT);
	// it lies flat, then upright: neither says anything about how it lies on the keys
	sim_roll = 0;
	run(1600);
	CHECK(d_way == D_LEFT);
	sim_pitch = 80;
	run(1600);
	CHECK(d_way == D_LEFT);
	// and one that was held that way before it was put on is felt just the same
	sim_kb_on(false);
	P4.kb_side = 0;
	sim_pitch = 0;
	sim_roll = other == D_LEFT ? -90 : 90;
	run(1600);
	CHECK(P4.turns == TURNS_SIDE || d_way == D_LEFT);
	sim_kb_on(true);
	run(100);
	CHECK(d_way == D_RIGHT);
	run(1500);
	CHECK(d_way == D_LEFT && P4.kb_side == D_LEFT);
	sim_kb_on(false);
	sim_roll = 0;
	sim_pitch = 40;
	run(1200);
	CHECK(P4.turns == TURNS_SIDE ? ui_wide() : d_way == way0);
	sim_kb_on(true);
	run(100);
	CHECK(d_way == D_LEFT);
	P4.kb_side = 0;
	sim_kb_on(false);
	run(200);
	ui_app(ui_app_complete());
	run(60);
}

#include "p4_rest.h"
#include "p4_stars.h"

int main(int argc, char **argv)
{
	if (getenv("SIM_MS"))
		sim_ms = (uint32_t)strtoul(getenv("SIM_MS"), NULL, 0);
	sim_ms_step = 1;		// time goes on while the code runs, as it does on the radio: a clock read twice isn't the same
	const bool again = argc > 1 && !strcmp(argv[1], "--again");
	if (again)
		argv++, argc--;
	bool wild = argc > 3 && !strncmp(argv[1], "--shake", 7);
	const bool nights = argc > 3 && !strcmp(argv[1], "--stars");
	keys_mode = wild && !strcmp(argv[1], "--shake-keys");
	apps_mode = keys_mode || (wild && !strcmp(argv[1], "--shake-apps"));
	say = argc > 4 || getenv("SAY");
	dir = argc > 1 && !wild && !nights ? argv[1] : NULL;
	if (!dir) {			// (the pictures are taken with the bigger map of tools/mappack in /tmp/sdtest)
		sim_sd = "/tmp/p4-sdtest";
		pack_make(sim_sd, -39.2, 175.57);
	}
	char old[300];			// what an earlier run left: messages, memos, files
	if (!again) {
		remove("/tmp/tdeck_msgs.bin");
		remove("/tmp/dm32msgs.bin");
		remove("/tmp/dm32msgs.new");
		remove("/tmp/dm32box.bin");
		remove("/tmp/dm32box.new");
		remove("/tmp/dm32mail.bin");
		remove("/tmp/dm32mail.new");
		remove("/tmp/dm32draft.bin");
		remove("/tmp/dm32draft.new");
		remove("/tmp/chat.bin");
		remove("/tmp/chat.new");
		remove("/tmp/web/marks");
		remove("/tmp/web/past");
		remove("/tmp/web/tabs");
		remove("/tmp/web/cookies");
		remove("/tmp/web/strict");
		for (int i = 0; i < 16; i++) {
			char m[40];
			snprintf(m, sizeof(m), "/tmp/dm32m%02d.bin", i);
			remove(m);
		}
	}
	snprintf(old, sizeof(old), "cd %s && rm -rf tdeck_msgs.bin voice inbox photos dm32 sat chat /tmp/chat /tmp/tropo /tmp/dm32 /tmp/sats.txt /tmp/sats.new /tmp/dm32data.bin /tmp/dm32data.new /tmp/mail/*.m1 /tmp/cplug/*.cp /tmp/sent", sim_sd);
	if (!again && system(old))
		printf("couldn't clear %s\n", sim_sd);
	settings_load();
	p4_load();
	P4.dm32_always = 1;		// (its app is there without its cable, but in test_dm32_hides)
	// SIDE=left or SIDE=right: all of it again with the screens drawn sideways, the radio's top to that side
	const char *side = getenv("SIDE");
	if (side) {
		P4.turns = TURNS_SIDE;
		P4.side = !strcmp(side, "left") ? D_LEFT : D_RIGHT;
		p4_save();
	}
	d_theme(false);
	tnb_glue_init();
	app_navigate_init();
	weather_init();
	app_wx_sources();
	tc_open(hw_sd_root());
	photo_start(NULL);
	photo_short(web_make_room);
	chat_boot();
	gps_start();
	aprs_start();
	radio_start();
	wspr_start();
	cw_start();
	kestrel_init();
	voice_start();
	scr_t *const tabs[TAB_N] = { &scr_home, &scr_map, &scr_nav, &scr_msgs, &scr_stas };
	ui_start(tabs);
	run(100);
	// p4-sim --shake <where the chances start> <how many steps> [v: say each]. From an odd number a new radio is shaken,
	// from an even one a radio with all of the below behind it: a callsign, waypoints, courses, a compass
	unsigned seed = wild ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
	if (wild && seed % 2) {
		if (apps_mode) {
			fake_reset();
			// from every other one the USB port was left on when the P4 was last switched off: it is on again,
			// with the DM-32's app not opened yet (what is kept: its version, then its switches, the last the port's)
			const bool left = seed % 4 == 3;
			const uint8_t was[6] = { 1, 0, 0, 0, 0, 1 };
			if (left)
				CHECK(hw_kv_set("dm32", was, sizeof(was)));
			// ... and from every third one the app is there without its cable: else the start screen feels for that
			P4.dm32_always = seed % 3 == 0;
			const bool on = left || !P4.dm32_always;
			apps_start();
			run(100);
			CHECK(!dm32_app_up() && dm32_app_linked() == on && sim_usb_on == on);
			sim_usb = USB_SERIAL;
			run(3000);
			CHECK(radio_parked() == on);	// (and with the DM-32 plugged in, the P4's radio is held off, app or no app)
		}
		shake(seed, atoi(argv[3]));
		return bad != 0;
	}
	if (nights) {			// (p4_stars.h)
		stars_many((unsigned)strtoul(argv[2], NULL, 0), atoi(argv[3]));
		return bad != 0;
	}
	if (again) {
		test_again();
		printf("T-Display P4 switched on again: %d checks, %d failed\n", checks, bad);
		return bad != 0;
	}
	test_home();
	walk_there();
	shot("07_home");
	run(100);
	static void (*const scenes[])(void) = {
		test_map, test_nav, test_compass, test_messages, test_radio, test_settings, test_cw, test_voice, test_more, test_sleep,
		test_camera, test_photos, test_send_photo, test_sstv, test_battery, test_sideways, test_names, test_sea_floor,
		test_sea_dark, test_card, test_map_card, test_world, test_gps_page, test_apps, test_tides, test_tablet, test_wifi, test_everyone, test_chat, test_web, test_dm32, test_dm32_hides, test_stars, test_star_clock, test_deep, test_keys, test_rest, leave_behind,
	};
	for (size_t i = 0; i < sizeof(scenes) / sizeof(scenes[0]); i++) {
		if (getenv("ONLY") && atoi(getenv("ONLY")) != (int)i)	// (while something is being made)
			continue;
		if (side)		// (one that held it the other way round has left it so)
			P4.side = !strcmp(side, "left") ? D_LEFT : D_RIGHT;
		if (!side || scenes[i] != test_sideways)
			scenes[i]();
	}
	CHECK(now_cut <= 2);		// (nothing but what somebody else wrote)
	printf("T-Display P4 screens: %d checks, %d failed; %d of them turned, %d texts cut short by it; %d gone over with the arrows\n", checks, bad,
	       pages_turned, now_cut, pages_keyed);
	if (wild) {
		if (!apps_mode) {	// --shake is Tropo complete as it was before there were apps: no way to them
			ui_app(ui_app_complete());
			ui_apps_hook(NULL);
		}
		shake(seed, atoi(argv[3]));
	}
	return bad != 0;
}
