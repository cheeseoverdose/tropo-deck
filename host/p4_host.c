// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Display P4's own hardware on a computer (main/p4/p4.h): fingers from a script, a compass that points where a
// test says, and nothing that buzzes. hw_host.c has the rest
#include "p4/p4.h"
#include "p4/kbd.h"
#include "star_pic.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint32_t sim_ms;
extern bool sim_sd_in;

// ---- Fingers ------------------------------------------------------------------------------------------------------
static hw_touch_t q[4096];
static int qh, qt;
void sim_touch(const hw_touch_t *t) { q[qh++ % 4096] = *t; }
bool hw_touch_next(hw_touch_t *t)
{
	if (qt == qh || (int32_t)(q[qt % 4096].ms - sim_ms) > 0)
		return false;
	*t = q[qt++ % 4096];
	return true;
}
bool hw_touch_waiting(void) { return qt != qh && (int32_t)(q[qt % 4096].ms - sim_ms) <= 0; }
bool sim_touch_left(void) { return qt != qh; }
// LilyGO's keyboard board: on, and a key of it (its number, kbd.c) goes down or comes up. What that types is kbd.c's own work
bool sim_kb;
static kbd_t kb_keys;
int sim_kb_lamps;
bool sim_kb_quick;
void sim_kb_on(bool on)
{
	sim_kb = on;
	if (!on)
		kbd_all_up(&kb_keys, sim_ms);
}
void sim_kb_key(int n, bool down)
{
	if (sim_kb)
		kbd_event(&kb_keys, n, down, sim_ms);
}
void sim_kb_pass(void) { kbd_held(&kb_keys, sim_ms); }	// (as often as the simulator goes round)
bool hw_kb_there(void) { return sim_kb; }
bool hw_key_next(hw_key_t *k) { return kbd_next(&kb_keys, k); }
int hw_kb_contacts(void) { return atomic_load(&kb_keys.contacts); }
void hw_kb_quick(bool on) { sim_kb_quick = on; }
void hw_kb_lamps(bool sending, bool news) { sim_kb_lamps = (sending ? 1 : 0) | (news ? 2 : 0); }
// sim_button: HW_BTN_*, a press from its beginning to its end; sim_button_down: only its beginning, the rest to come
int sim_button;
bool sim_button_down;
static bool button_told;
bool hw_button_down(void)
{
	const bool d = (sim_button_down || sim_button != HW_BTN_NONE) && !button_told;
	button_told = sim_button_down || sim_button != HW_BTN_NONE;
	return d;
}
int hw_button(void)
{
	int b = sim_button;
	sim_button = HW_BTN_NONE;
	if (b != HW_BTN_NONE)
		sim_button_down = button_told = false;
	return b;
}

// ---- The screen ---------------------------------------------------------------------------------------------------
// Three frames, as on the radio: one on the glass, one that is next, and one to draw in. There the one to be drawn in has
// an older picture in it; here it has stripes (but for sim_keep), so anything a screen forgets to draw shows
static uint16_t frames[3][LCD_W * LCD_H];
static int back, front = 1;
int sim_frames;
uint16_t sim_stripes = 0xF81F;
bool sim_keep;				// as on the radio: each of its three frames keeps what was drawn in it
bool sim_screen_on = true;
uint16_t *hw_fb(void) { return frames[back]; }
uint16_t *hw_frame(void) { return hw_fb(); }
bool hw_frame_keeps(void) { return sim_keep; }
const uint16_t *sim_glass(void) { return frames[front]; }
void hw_flush(void)
{
	sim_frames++;
	front = back;
	back = (back + 1) % 3;
	if (!sim_keep)
		for (int i = 0; i < LCD_W * LCD_H; i++)
			frames[back][i] = (uint16_t)(sim_stripes + (i >> 3) * 0x0841);
}
int sim_screen_dead;			// so many times it doesn't come on
bool hw_screen_on(bool on)
{
	if (on && !sim_screen_on && sim_screen_dead) {
		sim_screen_dead--;
		return false;
	}
	sim_screen_on = on;
	return true;
}

// ---- The socket the board is flashed by, for a tablet (p4/hw_p4_cable.c, p4_main.c) ----------------------------------
// What a tablet says and is told goes straight into ../main/cable.c and out of it (cable_feed and cable_init's), and here every
// task is the screens' own
#include "cable.h"
#include "p4/p4app.h"
uint32_t sim_baud_max = 921600;
const char *board_build(void) { return "sim"; }
uint32_t board_baud(void) { return sim_baud_max; }
uint64_t sim_chip = 0xA1B2C3D4E5F6ull;
uint64_t hw_chip_id(void) { return sim_chip; }
void p4_on_ui(void (*fn)(void *arg), void *arg) { fn(arg); }

// ---- The USB socket: a made-up DM-32UV on a made-up cable (fake_dm32.h) --------------------------------------------
#include "fake_dm32.h"
int sim_usb = USB_NONE;			// what is in the socket
uint32_t sim_usb_plugs;
bool sim_usb_on;			// the port is running: nothing in the socket is seen while it isn't
int sim_usb_starts, sim_usb_stops;
bool sim_usb_deaf;			// it was started, and doesn't come up
void hw_usb_start(void)
{
	if (!sim_usb_on)
		sim_usb_starts++;
	sim_usb_on = true;
}
void hw_usb_stop(void)
{
	if (sim_usb_on)
		sim_usb_stops++;
	sim_usb_on = false;
	fake_drop();
}
void hw_usb_info(hw_usb_t *u)
{
	memset(u, 0, sizeof(*u));
	if (!sim_usb_on)
		return;
	u->up = !sim_usb_deaf;
	if (sim_usb_deaf)
		return;
	u->state = (uint8_t)sim_usb;
	u->plugs = sim_usb_plugs;
	if (sim_usb == USB_SERIAL) {
		u->vid = 0x1A86;
		u->pid = 0x7523;
		snprintf(u->chip, sizeof(u->chip), "CH340");
	} else if (sim_usb == USB_OTHER) {
		u->vid = 0x0781;
		u->pid = 0x5581;
		snprintf(u->why, sizeof(u->why), "A memory stick, not a serial cable");
	}
}
int hw_usb_read(uint8_t *b, int max, uint32_t wait_ms)
{
	if (!sim_usb_on || sim_usb != USB_SERIAL)
		return -1;
	int n = fake_take(b, max);
	if (!n) {			// nothing came in that time: on the radio the cable's own task would have waited it out
		sim_ms += wait_ms ? wait_ms : 1;
		FK.ms += wait_ms ? wait_ms : 1;
	}
	return n;
}
bool hw_usb_write(const uint8_t *b, int n)
{
	if (!sim_usb_on || sim_usb != USB_SERIAL)
		return false;
	fake_feed(b, n);
	return true;
}
void hw_usb_drop(void) { fake_drop(); }

// ---- The rest -----------------------------------------------------------------------------------------------------
bool sim_ext_antenna;
int sim_buzzes, sim_ma = -180;
uint32_t sim_clock;
void hw_antenna(bool external) { sim_ext_antenna = external; }
int sim_buzz_ms;			// how long the last one was
void hw_buzz(int ms)
{
	sim_buzzes++;
	sim_buzz_ms = ms;
}
int hw_battery_ma(void) { return sim_ma; }
bool hw_clock_get(uint32_t *t) { *t = sim_clock; return sim_clock != 0; }
void hw_clock_set(uint32_t t) { sim_clock = t; }
// A clock on a socket (main/p4/ds3231.h), made up. sim_fine: one is plugged in; sim_fine_kept: it has the time. From whenever it
// was set it gains sim_fine_ppm parts in a million on the P4's own count of milliseconds, which is the one true clock here;
// sim_fine_sets counts how often it was set. What it says is the last of its seconds that has begun, as the real one's is.
// And as with the real one: for a second after it is plugged in it is only known to be there, or to have lost the time, as
// what it says is taken when one of its seconds begins; and it is set sim_fine_slow ms after that is asked, not at once
bool sim_fine, sim_fine_kept;
double sim_fine_ppm;
int sim_fine_sets;
uint32_t sim_fine_slow = 1500;
static double fine_ms;			// what it said ...
static uint32_t fine_at;		// ... at this hw_ms()
static bool fine_was;
static uint32_t fine_since;		// when it was plugged in
static struct { bool want; uint64_t ms; uint32_t at, asked; } fine_to;	// what it is to be set to
void sim_fine_put(double unix_ms)	// somebody else sets it: nothing here hears of that
{
	fine_ms = unix_ms;
	fine_at = hw_ms();
	sim_fine_kept = true;
}
void hw_fine(hw_fine_t *f)
{
	const uint32_t ms = hw_ms();
	if (sim_fine && !fine_was)
		fine_since = ms;
	fine_was = sim_fine;
	*f = (hw_fine_t){ .sets = (uint16_t)sim_fine_sets };
	if (!sim_fine) {
		fine_to.want = false;
		return;
	}
	if (fine_to.want && ms - fine_to.asked >= sim_fine_slow) {
		fine_to.want = false;
		fine_ms = (double)fine_to.ms;
		fine_at = fine_to.at;
		sim_fine_kept = true;
		f->sets = (uint16_t)++sim_fine_sets;
		fine_since = ms - 1000u;	// (and it says what it was told, at once)
	}
	f->there = true;
	f->lost = !sim_fine_kept;
	f->has = sim_fine_kept && ms - fine_since >= 1000u;
	f->about_ms = 9;
	if (!f->has)
		return;
	const double fast = 1 + sim_fine_ppm / 1e6, now = fine_ms + (double)(uint32_t)(ms - fine_at) * fast, whole = floor(now / 1000) * 1000;
	f->unix_ms = (uint64_t)whole;
	f->at = ms - (uint32_t)((now - whole) / fast);
}
void hw_fine_set(uint64_t unix_ms, uint32_t at)
{
	if (!sim_fine)
		return;
	if (!fine_to.want)		// (told again while it waits, it waits no longer for that)
		fine_to.asked = hw_ms();
	fine_to.want = true;
	fine_to.ms = unix_ms;
	fine_to.at = at;
}
// The card (main/p4/sdcard.h). sim_sd_in: one is in use. Without: what the slot holds is sim_sd_state, a card that
// can't be read (SD_FORMAT, of the kind sim_sd_seen), one that keeps failing, or nothing; and sim_sd_found is what
// looking again finds there
int sim_sd_state = SD_NONE, sim_sd_seen = SD_SEEN_NTFS, sim_sd_wrong;
bool sim_sd_found = true, sim_sd_counted = true, sim_sd_ro;
uint64_t sim_sd_free = 28000000000ull, sim_sd_card = 128043712512ull, sim_sd_size = 128010158080ull;
static uint32_t sd_gen, sd_looks;
void hw_sd_retry(void)
{
	sim_sd_in = sim_sd_found;
	sd_looks++;
}
void hw_sd_info(sd_info_t *i, bool space)
{
	static bool was;
	(void)space;
	if (sim_sd_in && !was)
		sd_gen++;
	was = sim_sd_in;
	memset(i, 0, sizeof(*i));
	i->state = (uint8_t)(sim_sd_in ? SD_OK : sim_sd_state);
	i->seen = (uint8_t)sim_sd_seen;
	i->fs = SD_FS_EXFAT;
	i->card = sim_sd_card;
	i->size = sim_sd_size;
	i->free = sim_sd_free;
	i->free_known = sim_sd_counted;
	i->khz = 40000;
	i->ro = sim_sd_ro;
	i->gen = sd_gen;
	i->looks = sd_looks;
	i->put_right = (uint32_t)sim_sd_wrong;
}
void hw_radio_reset(bool released) { (void)released; }
int sim_tone;
void hw_cw_tone(int state) { sim_tone = state; }
void hw_tone_set(int hz, int vol) { (void)hz; (void)vol; }
bool sim_dot, sim_dash;
void hw_paddles(bool *dot, bool *dash) { *dot = sim_dot; *dash = sim_dash; }

// A compass on a radio that lies flat with its top sim_heading degrees from magnetic north. The board adds sim_off
bool sim_motion = true;
float sim_heading, sim_pitch, sim_roll, sim_off[3] = { 12, -31, 8 };
int sim_motion_how;
bool hw_motion_present(void) { return sim_motion; }
void hw_motion_on(int how) { sim_motion_how = how; }

// The stars: the P4 on its back at a place, under its sky at the time that the simulator has, turned so far round from north (star_pretend). What
// its tilt sensor feels there, with what that chip gets wrong; and what its camera's chip gives, once hw_sky_look was asked for it
star_night_t sim_night;				// lat 0 and lon 0: there is none, and its camera sees nothing
double sim_night_ms;				// ... unix time at sim_ms 0
bool sim_night_shakes;				// it is being turned, or somebody leans on the table
bool sim_night_under;				// its tilt sensor is on the other side of the board, face down
bool sim_night_mirrored;			// its camera's pictures have left and right changed round
bool sim_sky_hasty;				// its camera doesn't look for as long as it is asked to
int sim_night_by = 2;				// how the camera's picture lies in it, quarter turns: upside down, as the photos do
double sim_night_sky = 6, sim_night_blur = 0.95;	// how bright the sky is; how sharp the lens
int sim_sky_starts, sim_sky_looks, sim_sky_lines, sim_sky_gain;
static star_finder_t *night_finder;
static double night_felt[3];
static uint32_t night_seed = 7;
static void night(double ms, star_dot_t *d, int *n)
{
	star_sky_t s;
	star_night_t o = sim_night;
	o.ms = ms;
	o.w = sim_night_by & 1 ? SKY_H : SKY_W;	// (as the P4 lies: a camera that is a quarter turn round sees more of it from top to bottom)
	o.h = sim_night_by & 1 ? SKY_W : SKY_H;
	o.seed = &night_seed;
	star_sky(ms, &s);
	if (!night_finder)
		night_finder = star_finder(&s);
	static star_dot_t none[600];
	*n = star_pretend(&o, &s, night_finder, d ? d : none, 600, night_felt);
}
void sim_night_new(void) { star_finder_free(night_finder); night_finder = NULL; }	// (another night)

static struct { uint8_t what, state; uint32_t since, look_ms; uint16_t *sum; int looks, lines, gain; } star_cam;
static uint32_t cam_since;
static bool cam_on;
bool sim_sky_deaf;				// it is asked for a look, and none comes
void hw_sky(void)
{
	if (!star_cam.what)
		sim_sky_starts++;
	star_cam.what = 1;
	star_cam.state = SKY_NONE;
	cam_on = true;
	cam_since = sim_ms;
}
bool hw_sky_flips(void) { return true; }
bool hw_sky_look(uint16_t *sum, int looks, int lines, int gain)
{
	if (!star_cam.what || sim_ms - cam_since < 400u || star_cam.state == SKY_WAITS || star_cam.state == SKY_LOOKS)
		return false;
	star_cam.state = SKY_WAITS;
	star_cam.sum = sum;
	star_cam.looks = sim_sky_looks = looks;
	star_cam.lines = sim_sky_lines = lines;
	star_cam.gain = sim_sky_gain = gain;
	star_cam.look_ms = sim_ms + (uint32_t)((float)lines * SKY_LINE_US / 2000) + 40;	// (what it was at is half over)
	return true;
}
static void by_day(void)			// a room with a lamp in it: brighter and darker, no stars
{
	for (int y = 0; y < SKY_H; y++)
		for (int x = 0; x < SKY_W; x++) {
			const double u = (x - 1300) / 300.0, v = (y - 700) / 300.0, e = (900 + 2600 * exp(-u * u - v * v) + ((x / 160 + y / 160) & 1) * 260) * star_cam.lines * star_cam.gain / 400.0;
			const double c = (y & 1 ? (x & 1 ? 0.7 : 1) : x & 1 ? 1 : 0.6) * e * 0.12 + 32;
			star_cam.sum[y * SKY_W + x] = (uint16_t)((c > 1023 ? 1023 : c) * star_cam.looks);
		}
}
void hw_sky_state(hw_sky_t *k)
{
	const double each = star_cam.lines * (double)SKY_LINE_US / 1000, all = each * star_cam.looks;
	memset(k, 0, sizeof(*k));
	k->from = star_cam.look_ms;
	k->to = star_cam.look_ms + (uint32_t)all;
	k->mid = all / 2;
	k->each_us = k->apart_us = (uint32_t)(sim_sky_hasty ? 40000 : each * 1000);
	if (star_cam.state == SKY_WAITS && !sim_sky_deaf && (int32_t)(sim_ms - star_cam.look_ms) >= 0)
		star_cam.state = SKY_LOOKS;
	if (star_cam.state == SKY_LOOKS && (int32_t)(sim_ms - k->to) >= 0) {
		if (sim_night.lat == 0 && sim_night.lon == 0) {
			by_day();
		} else {
			static star_dot_t d[600];
			static star_fault_t fault[60];
			int n;
			night(sim_night_ms + k->from + k->mid, d, &n);
			for (int i = 0; i < n; i++) {
				const float x = d[i].x - (float)(sim_night_by & 1 ? SKY_H : SKY_W) / 2, y = d[i].y - (float)(sim_night_by & 1 ? SKY_W : SKY_H) / 2;
				d[i].x = SKY_W / 2 + (sim_night_by == 1 ? y : sim_night_by == 2 ? -x : sim_night_by == 3 ? -y : x);
				d[i].y = SKY_H / 2 + (sim_night_by == 1 ? -x : sim_night_by == 2 ? -y : sim_night_by == 3 ? x : y);
				d[i].x = sim_night_mirrored ? SKY_W - d[i].x : d[i].x;
			}
			for (int i = 0; i < 60; i++)
				fault[i] = (star_fault_t){ 31 + i * 30, 40 + (i * 389) % 1000, 100 + i * 60 };
			star_draw(&(star_pic_t){ SKY_W, SKY_H, star_cam.looks, star_cam.gain, each / 1000, sim_night_sky, sim_night_blur, fault, 60 }, d, n, &night_seed, star_cam.sum);
		}
		star_cam.state = SKY_DONE;
	}
	k->state = star_cam.state;
	k->looks = (uint8_t)(star_cam.state == SKY_DONE ? star_cam.looks : 0);
}
void hw_sky_stop(void) { star_cam.state = SKY_NONE; }

bool hw_motion(hw_motion_t *m)
{
	if (!sim_motion || !sim_motion_how)
		return false;
	if (sim_night.lat != 0 || sim_night.lon != 0) {
		static double at = -1;
		int n;
		if (fabs(sim_night_ms + sim_ms - at) > 30 || sim_night_shakes) {	// (as often as it is read)
			at = sim_night_ms + sim_ms;
			night(at, NULL, &n);
		}
		const double shake = sim_night_shakes ? 0.05 * sin(sim_ms * 0.02) : 0;
		m->a[0] = (float)(night_felt[1] + shake + pic_bell(&night_seed) * 6e-4);	// (each reading by itself is ten times as rough as the average)
		m->a[1] = (float)(-night_felt[0] + shake + pic_bell(&night_seed) * 6e-4);
		m->a[2] = (float)(night_felt[2] + pic_bell(&night_seed) * 6e-4);
		if (sim_night_under) {
			m->a[1] = -m->a[1];
			m->a[2] = -m->a[2];
		}
		m->m[0] = m->m[1] = m->m[2] = 0;
		m->ms = sim_ms / 40u * 40u + 1u;
		return true;
	}
	// the world: north, east, up. The field in New Zealand: 25 microtesla north, 49 up. The radio's axes in it: top
	// (X), left (Y), out of the screen (Z), turned by the heading, then tipped up by the pitch, then rolled
	float h = sim_heading * 0.0174533f, p = sim_pitch * 0.0174533f, r = sim_roll * 0.0174533f;
	float ch = cosf(h), sh = sinf(h), cp = cosf(p), sp = sinf(p), cr = cosf(r), sr = sinf(r);
	float x[3] = { ch * cp, sh * cp, sp }, y0[3] = { sh, -ch, 0 }, z0[3] = { -ch * sp, -sh * sp, cp }, y[3], z[3];
	for (int i = 0; i < 3; i++) {
		y[i] = y0[i] * cr + z0[i] * sr;
		z[i] = z0[i] * cr - y0[i] * sr;
	}
	static const float field[3] = { 25, 0, 49 };
	const float *ax[3] = { x, y, z };
	for (int i = 0; i < 3; i++) {
		m->a[i] = ax[i][2];
		m->m[i] = ax[i][0] * field[0] + ax[i][1] * field[1] + ax[i][2] * field[2] + sim_off[i];
	}
	m->ms = sim_ms;
	return true;
}

// ---- The camera ---------------------------------------------------------------------------------------------------
// It looks at some hills with a hut in front of them, and a flag at the hut's right as others see it: so a test, and
// whoever looks at a picture, can tell which way round it is. As on the radio the picture lies in memory upside down,
// back to front, and blue first
bool sim_cam_there = true;
int sim_cam_starts;
bool sim_cam_waits;		// it goes on starting for as long as this is set
static bool cam_held;
static uint8_t *cam_px;

static void scene(int x, int y, uint8_t c[3])	// as others see it: red, green, blue
{
	float u = (float)x / CAM_W, v = (float)y / CAM_H;
	float far = 0.42f + 0.10f * sinf(u * 7.1f + 1) + 0.05f * sinf(u * 17.3f) + 0.015f * sinf(u * 51.0f);
	float near_ = 0.66f + 0.05f * sinf(u * 5.2f + 3.4f) + 0.012f * sinf(u * 37.0f);
	float r = 96 + 90 * v, g = 150 + 70 * v, b = 226 + 14 * v;
	float sx = u - 0.24f, sy = (v - 0.17f) * CAM_H / CAM_W;
	if (sx * sx + sy * sy < 0.0016f)
		r = 255, g = 244, b = 190;
	if (v > far)
		r = 92 - 60 * (v - far), g = 116 - 70 * (v - far), b = 128 - 60 * (v - far);
	if (v > near_)
		r = 58 + 60 * (v - near_), g = 104 + 30 * (v - near_), b = 48;
	if (x > 560 && x < 720 && y > 440 && y < 540)
		r = 170, g = 66, b = 44;			// the hut
	if (y > 390 && y <= 440 && abs(x - 640) < (y - 390) * 2)
		r = 84, g = 88, b = 96;				// its roof
	if (x > 600 && x < 640 && y > 480 && y < 540)
		r = 60, g = 40, b = 34;
	if (x > 744 && x < 750 && y > 340 && y < 540)
		r = g = b = 230;
	if (x >= 750 && x < 830 && y > 344 && y < 392)
		r = 220, g = 40, b = 40;			// the flag
	c[0] = (uint8_t)r;
	c[1] = (uint8_t)g;
	c[2] = (uint8_t)b;
}
void sim_scene(int x, int y, uint8_t c[3]) { scene(x, y, c); }

bool sim_cam_room = true;
bool hw_cam_room(void) { return sim_cam_room; }
void hw_cam(bool on)
{
	star_cam.what = 0;
	star_cam.state = SKY_NONE;
	if (on && !cam_on) {
		cam_since = sim_ms;
		sim_cam_starts++;
	}
	cam_on = on;
}
bool sim_cam_on(void) { return cam_on; }

int hw_cam_state(char *why, size_t n)
{
	if (why && n)
		why[0] = 0;
	if (!cam_on)
		return CAM_OFF;
	if (sim_cam_waits)
		cam_since = sim_ms;
	if (sim_ms - cam_since < 400u)
		return CAM_STARTING;
	if (!sim_cam_there) {
		if (why)
			snprintf(why, n, "The camera doesn't answer");
		return CAM_FAILED;
	}
	return CAM_RUNNING;
}

static uint8_t *cam_picture(void)
{
	if (!cam_px) {
		cam_px = malloc(CAM_W * CAM_H * 3);
		for (int y = 0; y < CAM_H; y++)
			for (int x = 0; x < CAM_W; x++) {
				uint8_t c[3], *p = cam_px + ((CAM_H - 1 - y) * CAM_W + CAM_W - 1 - x) * 3;
				scene(x, y, c);
				p[0] = c[2];
				p[1] = c[1];
				p[2] = c[0];
			}
	}
	return cam_px;
}

uint32_t hw_cam_serial(void)
{
	return hw_cam_state(NULL, 0) == CAM_RUNNING ? (sim_ms - cam_since) / 80u + 1u : 0;
}

bool hw_cam_view(uint16_t *dst, int stride, bool side)
{
	if (hw_cam_state(NULL, 0) != CAM_RUNNING)
		return false;
	const uint8_t *px = cam_picture();
	const int w = side ? CAM_SIDE_W : CAM_VIEW_W, h = side ? CAM_SIDE_H : CAM_VIEW_H, by = side ? 6 : 7, from = side ? 0 : 24;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			// a mirror's: its left is the photo's right. In memory that is from the left, from the bottom
			const uint8_t *p = px + ((CAM_H - 1 - y * 16 / by) * CAM_W + from + x * 16 / by) * 3;
			dst[y * stride + x] = (uint16_t)((p[2] & 0xF8) << 8 | (p[1] & 0xFC) << 3 | p[0] >> 3);
		}
	return true;
}

bool hw_cam_hold(cam_frame_t *f)
{
	if (cam_held || hw_cam_state(NULL, 0) != CAM_RUNNING)
		return false;
	*f = (cam_frame_t){ .px = cam_picture(), .blue_first = true, .flip_x = true, .flip_y = true };
	cam_held = true;
	return true;
}
void hw_cam_release(void) { cam_held = false; }
bool sim_cam_held(void) { return cam_held; }

// ---- The Wi-Fi and Bluetooth chip ---------------------------------------------------------------------------------
bool sim_c6 = true, sim_c6_up;
bool hw_c6_start(char *why, size_t n)
{
	if (!sim_c6)
		snprintf(why, n, "The Wi-Fi chip doesn't answer");
	sim_c6_up = sim_c6;
	return sim_c6;
}
int hw_c6_state(void) { return sim_c6_up ? C6_ON : C6_OFF; }
void hw_c6_stop(void) { sim_c6_up = false; }
void hw_c6_bt_off(void) {}
void hw_c6_rest(void) { sim_c6_up = false; }

// ... on a network that is there already: these ones, all with the same password but for the open ones
wifi_net_t sim_nets[8];
int sim_nnets, sim_joins;
char sim_net_pw[65], sim_net_asked[65];
char sim_net_hides[33];			// one more, that doesn't tell its name
bool sim_net_lost;			// the one it is on has gone
uint64_t sim_net_time;
static struct { char ssid[33]; uint8_t st, comes; uint32_t at, look; bool up, looking; } sta;
bool hw_sta_start(void) { sta.up = true; sta.st = WS_OFF; sta.looking = false; return true; }
void hw_sta_stop(void) { sta.up = sta.looking = false; sta.st = WS_OFF; }
bool sim_sta_up(void) { return sta.up; }
void hw_sta_look(void) { sta.looking = sta.up; sta.look = sim_ms; }
int hw_sta_nets(wifi_net_t *n, int max)
{
	if (sta.looking && sim_ms - sta.look < 2000)
		return -1;
	sta.looking = false;
	for (int i = 0; i < sim_nnets && i < max; i++)
		n[i] = sim_nets[i];
	return sim_nnets < max ? sim_nnets : max;
}
void hw_sta_join(const char *ssid, const char *pw)
{
	snprintf(sta.ssid, sizeof(sta.ssid), "%s", ssid);
	snprintf(sim_net_asked, sizeof(sim_net_asked), "%s", pw);
	sim_joins++;
	sta.st = WS_JOINING;
	sta.at = sim_ms;
	sta.comes = WS_GONE;
	for (int i = 0; i < sim_nnets; i++)
		if (!strcmp(sim_nets[i].ssid, ssid))
			sta.comes = sim_nets[i].auth == WA_OPEN || !strcmp(pw, sim_net_pw) ? WS_ON : WS_WRONG;
	if (sim_net_hides[0] && !strcmp(sim_net_hides, ssid))
		sta.comes = !strcmp(pw, sim_net_pw) ? WS_ON : WS_WRONG;
}
void hw_sta_leave(void) { sta.st = WS_OFF; }
void hw_sta_state(hw_sta_t *s)
{
	memset(s, 0, sizeof(*s));
	if (sta.st == WS_JOINING && sim_ms - sta.at > 1500)
		sta.st = sta.comes;
	if (sta.st == WS_ON && sim_net_lost)
		sta.st = WS_GONE;
	s->state = sta.st;
	if (s->state == WS_ON) {
		snprintf(s->ip, sizeof(s->ip), "192.168.1.57");
		for (int i = 0; i < sim_nnets; i++)
			if (!strcmp(sim_nets[i].ssid, sta.ssid))
				s->rssi = sim_nets[i].rssi;
	}
}
int sim_net_times;			// how often it was asked
uint32_t sim_net_took = 40;		// ... and how long the answer takes, ms
uint64_t sim_net_zero;			// not 0: the internet's clock goes on with the P4's own count of milliseconds, and said this when that was 0
bool hw_net_time(uint64_t *unix_ms, uint32_t *took_ms)
{
	sim_net_times++;
	*unix_ms = sim_net_zero ? sim_net_zero + hw_ms() : sim_net_time;
	*took_ms = sim_net_took;
	return sim_net_zero || sim_net_time != 0;
}

// ---- Saving power -------------------------------------------------------------------------------------------------
bool sim_save_bad[SAVE_N], sim_slow, sim_gps_rests;
bool hw_save_ok(int what) { return !sim_save_bad[what]; }
void hw_save_again(int what) { sim_save_bad[what] = false; }
int sim_try[SAVE_N];			// what is being tried: how many times begun and not over
void hw_save_try(int what, int how) { sim_try[what] += how == TRY_ON ? 1 : how == TRY_OFF ? -1 : 0; }
void hw_slow(bool on) { sim_slow = on; }
void hw_gps_rest(bool on) { sim_gps_rests = on; }
bool hw_gps_resting(void) { return sim_gps_rests; }
const char *hw_gps_name(void) { return "L76K"; }
bool hw_sound_on(void) { return false; }
void hw_sound_ready(void) {}
bool hw_c6_bt(char *why, size_t n) { return hw_c6_start(why, n); }
const char *hw_c6_version(void) { return sim_c6 ? "2.12.3" : ""; }

// (the screens' own words for the card, main/p4/settings.c, where a test has the screens; these where it hasn't)
__attribute__((weak)) void card_text(char *t, size_t n, bool brief)
{
	(void)brief;
	snprintf(t, n, "%s", hw_sd_ok() ? "128 GB exFAT, 40 MHz" : "None found");
}

bool hw_report(int i, const char **name, char *text, size_t n, bool *ok)
{
	static const struct { const char *name, *text; bool ok; } r[HW_REPORT_N] = {
		{ "I/O expander", "XL9535", true }, { "Screen", "HI8561, 540 x 1168", true }, { "Touch", "HI8561", true },
		{ "Radio", "SX1262", true }, { "GPS", "L76K, 9600 baud", true }, { "Compass", "ICM-20948", true },
		{ "Battery gauge", "BQ27220: 3.91 V, 67%", true }, { "Clock", "PCF8563", true }, { "Sound", "ES8311", true },
		{ "Vibration", "AW86224", true }, { "Camera", "OV2710, off", true }, { "microSD card", "", true },
		{ "Wi-Fi and Bluetooth", "ESP32-C6, not started yet", true }, { "Keyboard", "", true }, { "Clock on a socket", "", true },
		{ "Chip and memory", "ESP32-P4 v1.3, 14 of 32 MB free", true } };
	*name = r[i].name;
	snprintf(text, n, "%s", r[i].text);
	*ok = r[i].ok;
	if (i == 11) {			// (as hw_p4.c has it: the screens' own words)
		*ok = hw_sd_ok();
		card_text(text, n, false);
	}
	if (i == 13)
		snprintf(text, n, "%s", sim_kb ? "TCA8418, LilyGO's keyboard board" : "Not on");
	if (i == 14)
		snprintf(text, n, "%s", !sim_fine ? "Not on" : sim_fine_kept ? "DS3231 on IO46 and IO45" : "DS3231 on IO46 and IO45, not set yet");
	return true;
}
