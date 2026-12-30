// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the DM-32UV on the T-Display P4's USB socket through its programming cable, laid out as Tropo Pi's
// panel is. The cable's own task (../dm32.c) talks to the radio; these screens show what it knows and tell it what is
// wanted: the radio and its channel, its GPS with its waypoints and courses, the APRS beacon and messages, a Kestrel's
// weather sent on to it; and in dmair.c the pictures and the voice it sends, and the pictures it hears. The rest is under
// More, each in a file of its own.
//
// The USB port and the cable's task run while the app is up, and stop when it is left, unless the switch at the top of
// its first page says to leave them on: then the radio's messages come over whatever app is up, and the port starts
// with the P4.
// Once a cable is found in the port the P4's own radio is held off, and so off its antenna (../radio.c): the DM-32UV is
// 5 W on the same band a cable's length away. It comes back 30 s after the cable has gone, not at once: a DM-32UV that
// sends can put the cable out for as long as it sends. A switch on the P4's own radio's page lets it listen instead.
#include "dmapp.h"
#include "dmfw.h"
#include "../kestrel.h"
#include "navigate/nav_geo.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scr_t d_sum, d_msgs, d_gps, d_more, d_thread, d_wpts, d_courses, d_course, d_aprs, d_wx, d_cable, d_own;
static dm_view_t V;			// what the cable's task knew at the last turn of the loop
const dm_view_t *dm_now(void) { return &V; }
static bool up, started;
static bool linked;			// the USB port and the cable's task are running: the app is up, the port is left on, or it is felt for the cable
static bool cable_was;			// a cable was in the port at the last look
static uint32_t held_until;		// the P4's own radio stays held off until then, the cable having gone (0: not)
#define HOLD_MS 30000u

// ---- Its settings -------------------------------------------------------------------------------------------------
static struct {
	uint16_t version;
	uint8_t wx;			// a Kestrel's readings go on to the radio
	uint8_t no_ack;			// messages go without asking for an acknowledgement
	uint8_t listen;			// the P4's own radio isn't held off for a DM-32UV on the cable: nothing protects its receiver
	uint8_t keep;			// the USB port and the link stay on when the app is left, and start with the P4
} cfg;
static bool cfg_read;
#define CFG_VERSION 1
static void cfg_load(void)
{
	if (cfg_read)
		return;
	cfg_read = true;
	memset(&cfg, 0, sizeof(cfg));
	if (!hw_kv_get("dm32", &cfg, sizeof(cfg)) || cfg.version != CFG_VERSION) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.version = CFG_VERSION;
	}
}
static void cfg_save(void) { hw_kv_set("dm32", &cfg, sizeof(cfg)); }

// ---- The cable ----------------------------------------------------------------------------------------------------
static int usb_read(void *c, uint8_t *b, int max, uint32_t wait) { (void)c; return hw_usb_read(b, max, wait); }
static bool usb_write(void *c, const uint8_t *b, int n) { (void)c; return hw_usb_write(b, n); }
static void usb_drop(void *c) { (void)c; hw_usb_drop(); }
static int usb_cable(char *chip, size_t n)
{
	hw_usb_t u;
	hw_usb_info(&u);
	snprintf(chip, n, "%s", u.chip);
	return u.state == USB_SERIAL ? DMC_SERIAL : u.state == USB_OTHER ? DMC_OTHER : DMC_NONE;
}

// The USB port and the cable's task, on or off
static void link_set(bool on)
{
	if (on == linked)
		return;
	linked = on;
	if (on) {
		if (!started)
			dm32_task_start();
		started = true;
		hw_usb_start();
		dm32_wx_on(cfg.wx != 0);
		dm32_want(true);
	} else {
		dm32_want(false);	// (first: the cable's task lets go of the port before it stops)
		hw_usb_stop();
		cable_was = false;
		held_until = 0;
	}
}

// The P4's own radio: held off once a cable is in the port, and for a while after it has gone, unless told not to
static void protect(void)
{
	hw_usb_t u;
	hw_usb_info(&u);
	bool cable = linked && u.state == USB_SERIAL;
	uint32_t now = hw_ms();
	if (cable)
		held_until = 0;
	else if (cable_was)
		held_until = (now + HOLD_MS) | 1u;
	cable_was = cable;
	if (held_until && (int32_t)(now - held_until) >= 0)
		held_until = 0;
	bool hold = linked && !cfg.listen && (cable || held_until);
	if (hold != radio_parked()) {
		radio_park(hold);
		ui_dirty();
	}
}

// ---- Whether there is one -----------------------------------------------------------------------------------------
// The app, the DM-32UV's sign in the bar and its ways to send something are there while something is in its socket; or always, when
// that is wanted (Settings). Only the port can feel that, so it is run while the start screen is looked at, and is off again in the
// other apps. With a cable in it the P4 is fed (p4.h): then it runs on when the screen goes off there, and what it protects stays so
#define GONE_MS		4000u		// out for so long: that isn't a loose plug
#define DEAF_MS		10000u		// the port hasn't come up in so long: nobody can say what is in it, so the app is there
#define TRY_MS		3000u		// it has gone on, or off, for so long: that went well
static bool cable_in;			// something is in it, or was when it was last looked at
static bool used;			// the app has been up since the port was turned on
static uint32_t on_ms, none_ms, try_ms;	// the port was turned on; there has been nothing in it since; its turning on or off is being tried

bool dm32_shows(void) { return P4.dm32_always || up || cable_in || !hw_save_ok(SAVE_PORT); }
bool dm32_app_cable(void) { return linked && cable_in; }

static bool looking(void)
{
	return ui_app_now() == &app_picker && !P4.dm32_always && hw_save_ok(SAVE_PORT) && (!ui_asleep() || cable_in);
}

static void port_try(void)		// (what stops the P4 there would do so at every start: hw_save_try)
{
	if (!try_ms)
		hw_save_try(SAVE_PORT, TRY_ON);
	try_ms = ms_mark(hw_ms());
}

static void cable_poll(void)
{
	const uint32_t now = hw_ms();
	hw_usb_t u;
	hw_usb_info(&u);
	const bool was = cable_in, dead = linked && !u.up && u.why[0];
	if (!linked) {
		on_ms = none_ms = 0;
		if (looking()) {
			port_try();
			link_set(true);
		}
	} else {
		if (!on_ms)
			on_ms = ms_mark(now);
		if (u.state != USB_NONE)
			none_ms = 0;
		else if (u.up && !none_ms)
			none_ms = ms_mark(now);
		if (u.state != USB_NONE || dead || (!u.up && now - on_ms > DEAF_MS))
			cable_in = true;
		else if (none_ms && now - none_ms > GONE_MS)
			cable_in = false;
	}
	if (try_ms && now - try_ms > TRY_MS && (!linked || u.up || dead)) {
		try_ms = 0;
		hw_save_try(SAVE_PORT, TRY_OFF);
	}
	if (cable_in != was)
		ui_dirty();
}

static void opened(void)
{
	cfg_load();
	up = used = true;
	d_sum.scroll = 0;		// its first page from the top: the switch for the port is the first thing on it
	link_set(true);
	protect();
	dm32_view(&V);
}

static void closed(void)
{
	up = false;
	dm32_watch(DMW_NONE);
}
static void shut(void)			// nothing needs the port any more (dm32_app_poll)
{
	const bool was = radio_parked();
	port_try();
	link_set(false);
	protect();
	if (was && used)
		ui_toast("The DM-32 link is off: the P4's radio is on again");
	used = false;
}

// The P4 is switched on: the messages kept from before are read, and the port and the link start when they are left on
static int unread_was;
static char last_uid[26];
void dm32_app_boot(void)
{
	const dm_hw_t hw = { .port = { .read = usb_read, .write = usb_write, .drop = usb_drop, .ms = hw_ms, .sleep = hw_delay_ms },
			     .cable = usb_cable, .clock = app_time, .lock = app_lock, .unlock = app_unlock,
			     .changed = ui_dirty_from_task };
	dm32_init(&hw);
	dm_keep_start();
	unread_was = dm32_unread();
	dm_air_start();
	if (!hw_kv_get("dm32id", last_uid, sizeof(last_uid)) || last_uid[sizeof(last_uid) - 1])
		last_uid[0] = 0;
	dm_days_start(last_uid);
	dm_sats_start();
	dm_memo_start();
	dm_pkt_start();
	dm_data_start();
	dm_mail_start();
	dm_cps_start();
	dm_fw_start();
	dm_topo_start();
	cfg_load();
	if (cfg.keep)
		link_set(true);
}

bool dm32_app_up(void) { return up; }
bool dm32_app_linked(void) { return linked; }
bool dm32_app_ready(void) { return linked && V.state == DM_READY; }

// What the start screen says of it under its name: with the port off only what hasn't been read yet
void dm32_app_line(char *b, size_t n, bool *hot)
{
	b[0] = 0;
	*hot = false;
	const int unread = dm32_unread() + dm_data_new() + dm_pkt_new() + dm_memo_new(), mail = dm_mail_new(), pics = dm_pics_new();
	if (fw_holds()) {		// (so that nobody pulls out the cable who doesn't know)
		snprintf(b, n, "Tropo is being put on it");
		*hot = true;
	} else if (unread || mail || pics) {
		if (unread && mail)
			snprintf(b, n, "%d new message%s, %d email%s", unread, unread == 1 ? "" : "s", mail, mail == 1 ? "" : "s");
		else if (unread || mail)
			snprintf(b, n, "%d new %s%s", unread ? unread : mail, unread ? "message" : "email", unread + mail == 1 ? "" : "s");
		else
			snprintf(b, n, "%d new picture%s", pics, pics == 1 ? "" : "s");
		*hot = true;
	} else if (linked && cfg.keep) {
		snprintf(b, n, "%s", V.state == DM_READY ? "USB port on: the radio answers" : V.state == DM_NOT_SERIAL ?
			 "USB port on: not a cable" : V.state == DM_LOOKING || V.state == DM_NO_ANSWER ?
			 "USB port on: no radio answers" : "USB port on: no cable");
	} else if (linked && cable_in) {
		snprintf(b, n, "%s", V.state == DM_READY ? "The radio answers" : V.state == DM_NOT_SERIAL ? "That isn't its cable" :
			 V.state == DM_NO_ANSWER ? "No radio answers" : "Its cable is in");
	}
}

// ---- What several pages say ---------------------------------------------------------------------------------------
static void when_text(char *b, int n, uint32_t utc)	// "Today 17:45", or "" when it isn't known
{
	b[0] = 0;
	if (utc)
		fmt_when(b, n, utc + (uint32_t)(nav_nz_utc_q(utc) * 900));
}

void dm_dur_text(char *b, size_t n, uint32_t s)
{
	if (s >= 3600)
		snprintf(b, n, "%u h %02u min", (unsigned)(s / 3600u), (unsigned)(s / 60u % 60u));
	else if (s >= 60)
		snprintf(b, n, "%u min", (unsigned)(s / 60u));
	else
		snprintf(b, n, "%u s", (unsigned)s);
}

void dm_mhz_text(char *b, size_t n, uint32_t hz)
{
	char f[16];
	fmt_freq_mhz(f, sizeof(f), hz);
	snprintf(b, n, "%s MHz", f);
}

// A card that says something: an icon, a line in bold, and what there is to know about it under that
void dm_job_notice(bool ok, bool warn, const char *no, const char *say)
{
	static const char stop[] = "Stopped";
	if (!strncmp(say, stop, sizeof(stop) - 1)) {	// (that was asked for: nothing went wrong)
		say += sizeof(stop) - 1;
		say += strspn(say, ". ");
		dm_notice(IC_STOP, stop, say[0] ? say : NULL, false);
	} else {
		dm_notice(ok && !warn ? IC_CHECK : IC_WARN, ok ? "Done" : no, say, !ok || warn);
	}
}
void dm_notice(int icon, const char *title, const char *text, bool warn)
{
	int x = UI_SIDE, y = ui_y(), tw = UI_W - 108;
	int h1 = d_wrap(&f28, 0, 0, tw, title, 0, 0, false, false), h2 = text ? d_wrap(&f24, 0, 0, tw, text, 0, 0, false, false) : 0;
	int h = 20 + h1 + (text ? 8 + h2 : 0) + 22;
	if (h < 92)
		h = 92;
	if (ui_visible(y, h)) {
		d_round(x, y, UI_W, h, 20, warn ? d_mix(th.card, th.warn, 5) : th.card);
		d_icon(icon, 48, x + 20, y + 22, warn ? th.warn : th_night ? th.fg : th.acc);
		d_wrap(&f28, x + 88, y + 20, tw, title, th.fg, 0, false, true);
		if (text)
			d_wrap(&f24, x + 88, y + 28 + h1, tw, text, th.dim, 0, false, true);
	}
	ui_space(h + 12);
}

static const char *const no_power_text = "It has power only while the P4 is fed through one of its USB-C sockets: a charger, "
	"a power bank or LilyGO's battery pack. On its own battery alone, a cable in it gets none and isn't seen.";

// Why there is no radio to talk to, when there isn't. True: there is one
bool dm_trouble(bool whole)
{
	char t[120];
	hw_usb_t u;
	if (V.state == DM_READY)
		return true;
	if (dm_fw_notice())
		return false;
	switch (V.state) {
	case DM_NO_CABLE:
	case DM_OFF:
		hw_usb_info(&u);
		if (u.why[0]) {		// the port itself: nothing put into it will be seen
			dm_notice(IC_WARN, "The USB socket isn't working", whole ? u.why : NULL, true);
			break;
		}
		dm_notice(IC_USB, "No cable in the USB socket", whole ? "Plug the DM-32UV's programming cable into the wide USB "
		       "socket, and its other end into the radio." : NULL, false);
		if (!whole)
			break;
		// (current out of the battery: nothing is feeding the board, so the socket's 5 V isn't there)
		if (hw_battery_pct() >= 0 && hw_battery_ma() < -20)
			dm_notice(IC_BOLT, "The USB socket has no power now", "The P4 is running on its own battery. The socket has "
			       "power only while the P4 is fed through one of its USB-C sockets: a charger, a power bank or "
			       "LilyGO's battery pack.", true);
		else
			dm_notice(IC_BOLT, "The USB socket needs outside power", no_power_text, true);
		break;
	case DM_NOT_SERIAL:
		hw_usb_info(&u);
		snprintf(t, sizeof(t), "%s%sThe DM-32UV's programming cable is a USB serial cable.", u.why, u.why[0] ? ". " : "");
		dm_notice(IC_USB, "That isn't a programming cable", whole ? t : NULL, true);
		break;
	case DM_LOOKING:
		snprintf(t, sizeof(t), "A %s cable is in. Asking the radio.", V.cable[0] ? V.cable : "serial");
		dm_notice(IC_USB, "Looking for the radio", whole ? t : NULL, false);
		break;
	default:
		dm_notice(IC_WARN, "The cable is in, but no radio answers", whole ? "Switch the DM-32UV on and push the plug right "
		       "into it. The radio has to run Tropo: its maker's firmware doesn't answer here." : NULL, true);
		break;
	}
	return false;
}

static void each_second(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 1000u) {
		t = hw_ms();
		ui_dirty();
	}
}

static void watch_none(scr_t *s) { (void)s; dm32_watch(DMW_NONE); }

// ---- Radio: is everything working, and what is new ----------------------------------------------------------------
enum { S_GPS = 1, S_MSGS, S_APRS, S_WX, S_CABLE, S_KEEP, S_PICS, S_SAY };
#define ID_OWN 50			// the row about the P4's own radio, on whichever page has it

static void radio_card(void)
{
	char b[80], c[32];
	int x = UI_SIDE, y = ui_y(), h = 250, tx = x + 88, tw = UI_W - 108;
	const dm_radio_t *r = &V.radio;
	bool tx_on = !strcmp(r->state, "tx"), rx_on = !strcmp(r->state, "rx");
	d_round(x, y, UI_W, h, 20, th.card);
	d_icon(IC_HANDHELD, 48, x + 20, y + 20, th_night ? th.fg : th.acc);
	int right = x + UI_W - 22;
	if (r->bat_pct >= 0) {
		snprintf(b, sizeof(b), "%d%%", r->bat_pct);
		right = right - d_textw(&f28, b);
		d_text(&f28, right, y + 22, b, r->bat_pct < 15 ? th.warn : th.dim);
		d_icon(IC_BATTERY, 32, right - 40, y + 22, r->bat_pct < 15 ? th.warn : th.dim);
		right -= 52;
	}
	d_text_fit(&f34b, tx, y + 16, right - tx, V.board, th.fg);
	snprintf(b, sizeof(b), "Tropo %s", V.release[0] ? V.release : V.firmware[0] ? V.firmware : "");
	d_text_fit(&f24, tx, y + 58, tw, b, th.dim);
	if (!r->known) {
		d_text_fit(&f28, tx, y + 120, tw, "Asking it how it is", th.dim);
		ui_space(h + 12);
		return;
	}
	d_text_fit(&f44b, x + 22, y + 100, UI_W - 44, r->channel[0] ? r->channel : r->vfo ? "VFO" : "No channel", th.fg);
	dm_mhz_text(c, sizeof(c), r->rx_hz);
	char mode[8];
	snprintf(mode, sizeof(mode), "%s", r->mode);
	for (char *p = mode; *p; p++)
		*p = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
	snprintf(b, sizeof(b), "%s  " T_DOT "  %s%s%s", c, mode, r->power[0] ? "  " T_DOT "  " : "", r->power);
	ui_text(&f28, x + 22, y + 160, tx_on || rx_on || !ui_wide() ? UI_W - 150 : UI_W - 44, b, th.fg);
	if (tx_on || rx_on) {
		const char *t = tx_on ? "TX" : "RX";
		int w = d_textw(&f28, t) + 24;
		d_round(x + UI_W - 22 - w, y + 156, w, 40, 10, tx_on ? RGB(214, 40, 24) : th_night ? th.acc : RGB(0, 128, 84));
		d_text(&f28, x + UI_W - 10 - w, y + 160, t, th.accfg);
	}
	if (r->zone[0])
		snprintf(b, sizeof(b), "%s " T_DOT " channel %u", r->zone, r->number);
	else
		snprintf(b, sizeof(b), "Channel %u", r->number);
	if (r->tx_hz && r->tx_hz != r->rx_hz) {
		size_t o = strlen(b);
		fmt_freq_mhz(c, sizeof(c), r->tx_hz);
		snprintf(b + o, sizeof(b) - o, " " T_DOT " sends %s", c);
	}
	d_text_fit(&f24, x + 22, y + 204, UI_W - 44, b, th.dim);
	ui_space(h + 12);
}

// The P4's own radio in a few words, and whether they are a warning: it is listening beside the DM-32
static const char *own_radio_state(bool *warn)
{
	*warn = false;
	if (!R.present)
		return "No radio chip found";
	if (radio_guarded())
		return "Off, and off its antenna";
	if (radio_parked())
		return "Off for the DM-32";
	if (!S.radio_on)
		return "Off";
	if (!cable_was)
		return "On: no DM-32 on USB";
	*warn = true;
	return "Listening, not protected";
}

static void own_radio_row(void)
{
	bool warn;
	const char *st = own_radio_state(&warn);
	ui_row(ID_OWN, 0, &(row_t){ .icon = IC_STATIONS, .label = "The P4's own radio", .sub = st,
				   .flags = (uint16_t)(R_NEXT | (warn ? R_WARN : 0)) });
}

static void sum_draw(scr_t *s)
{
	(void)s;
	char b[64];
	// first of all: whether the port and the link go on when the app is left, and what that means
	ui_card();
	ui_row(S_KEEP, 0, &(row_t){ .icon = IC_USB, .label = "Leave the USB port on",
				    .flags = (uint16_t)(R_SWITCH | (cfg.keep ? R_ON : 0)) });
	ui_card_end();
	ui_note(cfg.keep ? "On: the USB port and the DM-32 link stay on when you leave this app, so the radio's messages still "
		"reach you in the other apps. They start with the P4 too. That uses more battery." :
		"Off: the USB port and the DM-32 link shut down when you go to another app.");
	if (dm_trouble(true))
		radio_card();
	bool ok = V.state == DM_READY;
	ui_card();
	if (!ok)
		b[0] = 0;
	else if (!V.nav.known)
		snprintf(b, sizeof(b), "Asking");
	else if (!V.nav.built)
		snprintf(b, sizeof(b), "Not in its firmware");
	else if (V.nav.flags & DMN_FIX)
		snprintf(b, sizeof(b), "%u satellites", V.nav.sats);
	else
		snprintf(b, sizeof(b), "No fix");
	ui_row(S_GPS, 0, &(row_t){ .icon = IC_SATELLITE, .label = "GPS", .value = b, .flags = R_NEXT });
	int unread = dm32_unread();
	if (unread)
		snprintf(b, sizeof(b), "%d new", unread);
	else
		b[0] = 0;
	ui_row(S_MSGS, 0, &(row_t){ .icon = IC_MESSAGE, .label = "Messages", .value = b,
				    .flags = (uint16_t)(R_NEXT | (unread ? R_BADGE | R_STRONG : 0)) });
	dm_tv_t tv;
	dm32_tv(&tv);
	const int pics = dm_pics_new();
	if (tv.coming)
		snprintf(b, sizeof(b), "One is coming");
	else if (pics)
		snprintf(b, sizeof(b), "%d new", pics);
	else
		snprintf(b, sizeof(b), "%s", !ok ? "" : tv.state == DMT_OPEN ? "Listening" : tv.state == DMT_NONE ? "Not in its firmware" : "");
	ui_row(S_PICS, 0, &(row_t){ .icon = IC_PHOTO, .label = "Pictures", .value = b,
				    .flags = (uint16_t)(R_NEXT | (pics && !tv.coming ? R_BADGE | R_STRONG : 0)) });
	ui_row(S_SAY, 0, &(row_t){ .icon = IC_MIC, .label = "Voice on FM", .flags = R_NEXT });
	if (!ok || !V.aprs.known)
		b[0] = 0;
	else if (!V.aprs.built)
		snprintf(b, sizeof(b), "Not in its firmware");
	else
		snprintf(b, sizeof(b), "%s", V.aprs.call[0] ? V.aprs.call : "No callsign");
	ui_row(S_APRS, 0, &(row_t){ .icon = IC_SEND, .label = "APRS beacon", .value = b, .flags = R_NEXT });
	ui_row(S_WX, 0, &(row_t){ .icon = IC_WEATHER, .label = "Weather to the radio", .value = cfg.wx ? "On" : "Off",
				  .flags = R_NEXT });
	ui_card_end();
	ui_space(4);
	ui_card();
	own_radio_row();
	hw_usb_t u;
	hw_usb_info(&u);
	ui_row(S_CABLE, 0, &(row_t){ .icon = IC_USB, .label = "The cable", .value = u.state == USB_SERIAL ? u.chip :
				     u.state == USB_OTHER ? "Not a cable" : "None", .flags = R_NEXT });
	ui_card_end();
}

static void sum_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case S_GPS: ui_go(&d_gps); break;
	case S_MSGS: ui_go(&d_msgs); break;
	case S_PICS: ui_go(&dm_pics); break;
	case S_SAY: dm_say_open(); break;
	case S_APRS: ui_push(&d_aprs); break;
	case S_WX: ui_push(&d_wx); break;
	case ID_OWN: ui_push(&d_own); break;
	case S_CABLE: ui_push(&d_cable); break;
	case S_KEEP:
		cfg.keep = !cfg.keep;
		cfg_save();
		break;
	default: break;
	}
}

static void sum_show(scr_t *s) { (void)s; dm32_watch(DMW_SUMMARY); }

// ---- Messages: APRS, through the radio's own -----------------------------------------------------------------------
static EXT_BSS dm_msg_t mm[DM_MSGS_MAX];
static int nmm;
static uint32_t mm_serial = 0xFFFFFFFFu;
static void msgs_get(void)
{
	uint32_t s = dm32_msgs_serial();
	if (s == mm_serial)
		return;
	mm_serial = s;
	nmm = dm32_msgs(mm, DM_MSGS_MAX);
}

#define PEERS 60
static struct {
	char call[12];
	int last, unread;		// its newest, a place in mm
} peers[PEERS];
static int npeers;
static void peers_get(void)
{
	msgs_get();
	npeers = 0;
	for (int i = 0; i < nmm; i++) {
		int k = 0;
		while (k < npeers && strcmp(peers[k].call, mm[i].call))
			k++;
		if (k == npeers) {
			if (npeers == PEERS)
				continue;
			snprintf(peers[k].call, sizeof(peers[k].call), "%s", mm[i].call);
			peers[k].last = i;
			peers[k].unread = 0;
			npeers++;
		}
		peers[k].unread += mm[i].state == DMM_IN && !mm[i].read;
	}
}

static char peer[12];
enum { ML_ROW = 1, ML_NEW };

static void new_to(const char *call, void *c)
{
	(void)c;
	char one[12];
	size_t n = 0;
	for (const char *p = call; *p && n < sizeof(one) - 1; p++)
		if (*p != ' ')
			one[n++] = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
	one[n] = 0;
	if (n < 3) {
		if (n)
			ui_toast("That isn't a callsign");
		return;
	}
	snprintf(peer, sizeof(peer), "%s", one);
	ui_push(&d_thread);
}

static void ml_draw(scr_t *s)
{
	(void)s;
	char t[24], sub[80];
	peers_get();
	if (V.state != DM_READY)
		dm_trouble(false);
	else if (V.pkt.known && !V.pkt.built)
		dm_notice(IC_WARN, "This radio's firmware has no messages over the cable", "Update Tropo on the DM-32UV.", true);
	if (!npeers) {
		ui_space(20);
		ui_para("No messages yet. These are APRS text messages, sent and heard by the DM-32UV's own APRS, on its APRS "
			"frequency and under its callsign.");
		static const char *const one[1] = { "Write one" };
		static const uint8_t ic[1] = { IC_EDIT };
		ui_buttons(ML_NEW, one, ic, 1, 0);
		return;
	}
	ui_card();
	for (int i = 0; i < npeers; i++) {
		const dm_msg_t *m = &mm[peers[i].last];
		if (peers[i].unread)
			snprintf(t, sizeof(t), "%d new", peers[i].unread);
		else
			when_text(t, sizeof(t), m->when);
		if (t[0] >= '0' && t[0] <= '9' && !peers[i].unread && strrchr(t, ' '))
			*strrchr(t, ' ') = 0;		// (older than yesterday's: its date is enough here)
		snprintf(sub, sizeof(sub), "%s%s", m->state != DMM_IN ? "You: " : "", m->text);
		ui_row(ML_ROW, i, &(row_t){ .icon = IC_MESSAGE, .label = peers[i].call, .sub = sub, .value = t,
					    .flags = (uint16_t)(peers[i].unread ? R_BADGE | R_STRONG : 0) });
	}
	ui_card_end();
	ui_note(dm_keep_failed() ? "The P4's own memory is full: what is new here is lost when it is switched off." :
		"The radio itself keeps the newest eight, until it is switched off. What was seen here stays, in the P4's own "
		"memory.");
}

static void ml_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == ML_ROW && arg < npeers) {
		snprintf(peer, sizeof(peer), "%s", peers[arg].call);
		ui_push(&d_thread);
	} else if (id == ML_NEW || id == UI_ACT0) {
		ui_edit_text("Who is it to?", "Callsign", "", 9, ED_CALL, "Next", new_to, NULL);
	}
}

static void ml_show(scr_t *s) { (void)s; dm32_watch(DMW_MSGS); }

// ... with one station
enum { TH_WRITE = 1, TH_BUBBLE, TH_ACK };
#define FOOT 96
static uint32_t held_id;

static void th_sent(const char *t, void *c)
{
	(void)c;
	if (!t[0])
		return;
	if (!dm32_msg_send(peer, t, !cfg.no_ack, false))
		ui_toast("That can't go: too many are waiting, or the callsign isn't one");
	d_thread.scroll = 1e6f;
	d_thread.content = 0;
}

static const char *state_text(const dm_msg_t *m)
{
	switch (m->state) {
	case DMM_QUEUED: return V.state == DM_READY ? "waiting for the radio" : "waiting for a radio on the cable";
	case DMM_SENDING: return "sending";
	case DMM_DELIVERED: return "delivered";
	case DMM_SENT: return "sent";
	case DMM_FAILED: return "not delivered";
	case DMM_REJECTED: return "refused by the station";
	case DMM_NOT_TAKEN: return "not taken";
	case DMM_NOT_SENT: return "not sent";
	default: return "";
	}
}

static bool failed(const dm_msg_t *m)
{
	return m->state == DMM_FAILED || m->state == DMM_REJECTED || m->state == DMM_NOT_TAKEN || m->state == DMM_NOT_SENT;
}

static void bubble(const dm_msg_t *m)
{
	bool in = m->state == DMM_IN, bad = failed(m);
	int max = 380, tw = d_textw(&f28, m->text), w = tw < max ? tw : max;
	int th_ = d_wrap(&f28, 0, 0, w, m->text, 0, 0, false, false);
	char t[24], st[90];
	when_text(t, sizeof(t), m->when);
	snprintf(st, sizeof(st), "%s%s%s", t, in || !t[0] ? "" : ui_wide() ? " " T_DOT " " : "  " T_DOT "  ", in ? "" : state_text(m));
	int sw = d_textw(&f24, st), bw = (w > sw ? w : sw) + 40, h = th_ + f24.line + 26;
	if (bw > UI_W)
		bw = UI_W;
	int x = in ? UI_SIDE : UI_SIDE + UI_W - bw, y = ui_y();
	if (ui_visible(y, h)) {
		uint16_t bg = in ? th.card : bad ? d_mix(th.card, th.warn, 5) : th.acc, fg = in || bad ? th.fg : th.accfg;
		if (ui_down(TH_BUBBLE, (int)m->id))
			bg = th.press;
		d_round(x, y, bw, h, 22, bg);
		d_wrap(&f28, x + 20, y + 10, w, m->text, fg, 0, false, true);
		d_text_fit(&f24, x + 20, y + 14 + th_, bw - 36, st, bad ? th.warn : in ? th.dim : d_mix(th.acc, th.accfg, 25));
		ui_zone(TH_BUBBLE, (int)m->id, x, y, bw, h, Z_HOLD);
	}
	ui_space(h + 10);
}

static void th_draw(scr_t *s)
{
	(void)s;
	msgs_get();
	int n = 0;
	for (int i = nmm - 1; i >= 0; i--)
		if (!strcmp(mm[i].call, peer)) {
			bubble(&mm[i]);
			n++;
		}
	if (!n) {
		ui_space(30);
		ui_para("Nothing said yet.");
	}
}

static void th_foot(scr_t *s, int y)
{
	(void)s;
	int x = UI_SIDE, w = UI_W - 190;
	d_round(x, y + 14, w, 68, 34, ui_down(TH_WRITE, 0) ? th.press : th.card);
	d_frame(x, y + 14, w, 68, 34, 2, th.line);
	d_text(&f28, x + 28, y + 30, "Write", th.dim);
	ui_zone(TH_WRITE, 0, x, y, w, FOOT, 0);
	// whether the station is asked to say it got it
	int bx = x + w + 12, bw = 178;
	d_round(bx, y + 14, bw, 68, 34, ui_down(TH_ACK, 0) ? th.press : th.card);
	d_icon(cfg.no_ack ? IC_CLOSE : IC_CHECK, 32, bx + 16, y + 32, cfg.no_ack ? th.dim : th_night ? th.fg : th.acc);
	d_text(&f24, bx + 54, y + 33, cfg.no_ack ? "No ack" : "Ask ack", th.fg);
	ui_zone(TH_ACK, 0, bx, y, bw, FOOT, 0);
}

static char again[DM_MSG_TEXT_MAX + 1];
static void send_again(void *c) { (void)c; th_sent(again, NULL); }

static void th_delete(void *c)
{
	(void)c;
	dm32_msg_delete(held_id);
}

static void th_forget(void *c)
{
	(void)c;
	dm32_msgs_forget(peer);
	ui_pop();
}

static void write_one(const char *begun)
{
	char title[32];
	snprintf(title, sizeof(title), "To %s", peer);
	ui_edit_text(title, NULL, begun, DM_MSG_TEXT_MAX, ED_TEXT, "Send", th_sent, NULL);
}
static bool th_key(scr_t *s, const hw_key_t *k)	// (typing begins an answer)
{
	(void)s;
	const char *t = ui_types(k);
	if (t)
		write_one(t);
	return t != NULL;
}
static void th_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == TH_WRITE) {
		write_one("");
	} else if (id == TH_BUBBLE) {		// one that didn't get there: tapped, it can go again
		for (int i = 0; i < nmm; i++)
			if ((int)mm[i].id == arg && failed(&mm[i])) {
				char ask[200];
				snprintf(again, sizeof(again), "%s", mm[i].text);
				snprintf(ask, sizeof(ask), "%s\n\n%s Send it again?", again, mm[i].state == DMM_NOT_SENT ?
					 "It was still waiting for the radio when the P4 was switched off." : mm[i].state == DMM_NOT_TAKEN ?
					 "The radio wouldn't take it." : mm[i].state == DMM_REJECTED ? "The station refused it." :
					 "No answer came to it.");
				ui_confirm(ask, "Send", false, send_again, NULL);
				break;
			}
	} else if (id == TH_ACK) {
		cfg.no_ack = !cfg.no_ack;
		cfg_save();
		ui_toast(cfg.no_ack ? "Messages go once, with no answer asked for" : "The station is asked to say it got each one");
	} else if (id == UI_ACT0) {
		ui_confirm("Delete everything said with this station? It goes from the radio's list too.", "Delete it", true,
			   th_forget, NULL);
	}
}

static void th_hold(scr_t *s, int id, int arg)
{
	(void)s;
	if (id != TH_BUBBLE)
		return;
	held_id = (uint32_t)arg;
	ui_confirm("Delete this message?", "Delete it", true, th_delete, NULL);
}

static void th_show(scr_t *s)
{
	static char title[24];
	snprintf(title, sizeof(title), "%s", peer);
	s->title = title;
	s->scroll = 1e6f;		// at its end: the newest
	s->content = 0;
	dm32_watch(DMW_MSGS);
	dm32_msg_read(peer);
}

static void th_tick(scr_t *s)
{
	static uint32_t seen;
	uint32_t now = dm32_msgs_serial();
	if (now != seen) {		// one came while it is open: it has been seen
		seen = now;
		dm32_msg_read(peer);
		ui_dirty();
	}
	each_second(s);
}

// ---- GPS: the radio's own ------------------------------------------------------------------------------------------
enum { G_MAP = 1, G_GO, G_WPTS, G_COURSES, G_DAYS, G_ROW };

static void fix_card(void)
{
	char b[80], c[64];
	const dm_nav_t *n = &V.nav;
	bool fix = (n->flags & DMN_FIX) != 0;
	int x = UI_SIDE, y = ui_y(), h = n->had_fix ? 204 : 104, tx = x + 84, tw = UI_W - 104;
	d_round(x, y, UI_W, h, 20, th.card);
	d_icon(IC_LOCATE, 48, x + 18, y + 20, fix ? (th_night ? th.fg : th.acc) : th.dim);
	if (!n->had_fix) {
		ui_text(&f28, tx, y + 18, tw, "No fix since it was switched on", th.fg);
		d_text_fit(&f24, tx, y + 58, tw, "It needs a clear view of the sky", th.dim);
		ui_space(h + 12);
		return;
	}
	fmt_latlon(c, sizeof(c), n->lat, n->lon);
	bool grid = fmt_grid_bare(b, sizeof(b), n->lat, n->lon);
	d_text_fit(&f34b, tx, y + 18, tw, grid ? b : c, th.fg);
	snprintf(b, sizeof(b), ui_wide() ? "NZTM %s" : "NZTM  " T_DOT "  %s", c);
	d_text_fit(&f24, tx, y + 66, tw, grid ? b : "Off New Zealand's grid", th.dim);
	int o = 0;
	if (n->alt_m != INT16_MIN)
		o += snprintf(b + o, sizeof(b) - (size_t)o, "%d m up", n->alt_m);
	if (n->kmh != 0xFFFF)
		o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%u km/h", o ? "  " T_DOT "  " : "", n->kmh);
	snprintf(b + o, sizeof(b) - (size_t)o, "%s%u sats", o ? "  " T_DOT "  " : "", n->sats);
	d_text_fit(&f24, tx, y + 98, tw, b, th.dim);
	uint32_t age = (n->age_ms + (hw_ms() - n->read_ms)) / 1000u;
	if (fix && age < 10) {
		snprintf(b, sizeof(b), "A fix now");
	} else {
		dm_dur_text(c, sizeof(c), age);
		snprintf(b, sizeof(b), "Its last fix: %s ago", c);
	}
	d_text_fit(&f24, tx, y + 130, tw, b, fix ? th.dim : th.warn);
	nav_view_t v;
	if (here(&v)) {
		fmt_away(c, sizeof(c), &v, n->lat, n->lon);
		snprintf(b, sizeof(b), "%s from the P4", c);
	} else {
		snprintf(b, sizeof(b), "The P4 has no fix of its own");
	}
	d_text_fit(&f24, tx, y + 162, tw, b, th.dim);
	ui_space(h + 12);
}

static void gps_draw(scr_t *s)
{
	(void)s;
	char b[64], c[32];
	const dm_nav_t *n = &V.nav;
	if (!dm_trouble(false)) {		// (what was copied from it before is here all the same)
		dm_days_row(G_DAYS);
		return;
	}
	if (!n->known) {
		ui_space(20);
		ui_para("Asking the radio where it is.");
		return;
	}
	if (!n->built) {
		dm_notice(IC_WARN, "This radio's firmware has no navigation", "Update Tropo on the DM-32UV.", true);
		return;
	}
	fix_card();
	static const char *const two[2] = { "Show on map", "Go to it" };
	static const uint8_t two_i[2] = { IC_MAP, IC_GOTO };
	ui_buttons(G_MAP, two, two_i, 2, -1);
	if (!(n->flags & DMN_READY)) {
		ui_note("The radio has no room set aside for a track, waypoints or courses.");
		return;
	}
	ui_card();
	snprintf(b, sizeof(b), "%u", n->wpts);
	ui_row(G_WPTS, 0, &(row_t){ .icon = IC_PIN, .label = "Its waypoints", .value = b, .flags = R_NEXT });
	snprintf(b, sizeof(b), "%u", n->courses);
	ui_row(G_COURSES, 0, &(row_t){ .icon = IC_ROUTE, .label = "Its courses", .value = b, .flags = R_NEXT });
	dm_days_row(G_DAYS);
	ui_card_end();
	ui_head("Its trip");
	ui_card();
	fmt_dist(b, sizeof(b), n->odo_m);
	ui_row(G_ROW, 1, &(row_t){ .label = "Distance", .value = b, .flags = R_STILL });
	dm_dur_text(b, sizeof(b), n->moving_s);
	dm_dur_text(c, sizeof(c), n->stopped_s);
	ui_row(G_ROW, 2, &(row_t){ .label = "Moving", .value = b, .flags = R_STILL });
	ui_row(G_ROW, 3, &(row_t){ .label = "Stopped", .value = c, .flags = R_STILL });
	snprintf(b, sizeof(b), "%u km/h", n->max_kmh);
	ui_row(G_ROW, 4, &(row_t){ .label = "Top speed", .value = b, .flags = R_STILL });
	snprintf(b, sizeof(b), "%u m up, %u m down", (unsigned)n->ascent_m, (unsigned)n->descent_m);
	ui_row(G_ROW, 5, &(row_t){ .label = "Climbed", .value = b, .flags = R_STILL });
	if (n->alt_max != INT16_MIN && n->alt_min != INT16_MIN) {
		snprintf(b, sizeof(b), "%d m to %d m", n->alt_min, n->alt_max);
		ui_row(G_ROW, 6, &(row_t){ .label = "Height", .value = b, .flags = R_STILL });
	}
	ui_card_end();
}

static void gps_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	const dm_nav_t *n = &V.nav;
	switch (id) {
	case G_MAP:
		if (n->had_fix)
			scr_map_spot(n->lat, n->lon, "DM-32");
		else
			ui_toast("The radio has had no fix yet");
		break;
	case G_GO:
		if (!n->had_fix) {
			ui_toast("The radio has had no fix yet");
			break;
		}
		app_lock();
		navigate_goto_point(n->lat, n->lon, "DM-32");
		app_unlock();
		scr_pointer_open();
		break;
	case G_WPTS: ui_push(&d_wpts); break;
	case G_COURSES: ui_push(&d_courses); break;
	case G_DAYS: dm_days_open(); break;
	default: break;
	}
}

static void gps_show(scr_t *s) { (void)s; dm32_watch(DMW_GPS); }

// ... its waypoints and its courses
static EXT_BSS dm_wpt_t wl[DM_WPTS_MAX];
static EXT_BSS dm_course_t cl[DM_COURSES_MAX];
static int nwl, ncl, one_course;
static uint32_t lists_seen = 0xFFFFFFFFu;
static dm_wpt_t picked;
enum { W_ROW = 1 };

static void lists_get(void)
{
	uint32_t serial;
	int st = dm32_lists_state(&serial);
	if (st == DML_NEVER)
		dm32_lists_read();
	if (serial != lists_seen) {
		lists_seen = serial;
		nwl = dm32_wpts(wl, DM_WPTS_MAX);
		ncl = dm32_courses(cl, DM_COURSES_MAX);
	}
}

static void lists_head(int n, const char *what)
{
	char b[80];
	int st = dm32_lists_state(NULL);
	if (st == DML_READING)
		snprintf(b, sizeof(b), "Reading the radio's %s", what);
	else if (st == DML_FAILED)
		snprintf(b, sizeof(b), "The radio's %s couldn't be read%s", what, n ? ": these are from before" : "");
	else if (!n)
		snprintf(b, sizeof(b), "The radio has no %s", what);
	else
		return;
	ui_space(10);
	ui_para(b);
}

static void wpt_name(const dm_wpt_t *w, char *b, size_t n)
{
	if (w->name[0])
		snprintf(b, n, "%s", w->name);
	else
		snprintf(b, n, "Waypoint %03u", w->number);
}

static void wpt_row(int i, const dm_wpt_t *w, const nav_view_t *v)
{
	if (!ui_visible(ui_y(), 118)) {	// (hundreds of them: only those on the screen are worked out; as tall as they are)
		ui_row(W_ROW, i, &(row_t){ .icon = IC_PIN, .label = "", .sub = ".", .flags = R_NEXT });
		return;
	}
	char name[24], grid[48], away[24] = "";
	wpt_name(w, name, sizeof(name));
	fmt_grid(grid, sizeof(grid), w->lat, w->lon);
	if (v->fix)			// how far from the P4 (which way is on its menu's map)
		fmt_dist(away, sizeof(away), nav_distance_m(v->pos.lat, v->pos.lon, w->lat, w->lon));
	ui_row(W_ROW, i, &(row_t){ .icon = w->symbol == 1 ? IC_TARGET : IC_PIN, .label = name, .sub = grid, .value = away,
				   .flags = R_NEXT });
}

static void wl_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	here(&v);
	lists_get();
	lists_head(nwl, "waypoints");
	if (!nwl)
		return;
	for (int i = 0; i < nwl; i++)	// (each a card of its own: there may be hundreds, and one card that long isn't drawn as one)
		wpt_row(i, &wl[i], &v);
}

static void wpt_do(int sel, void *c)
{
	(void)c;
	char name[24];
	wpt_name(&picked, name, sizeof(name));
	if (sel == 0) {
		scr_map_spot(picked.lat, picked.lon, picked.name[0] ? picked.name : "DM-32 WPT");
	} else if (sel == 1) {
		app_lock();
		navigate_goto_point(picked.lat, picked.lon, picked.name[0] ? picked.name : "DM-32 WPT");
		app_unlock();
		scr_pointer_open();
	} else if (sel == 2) {
		app_lock();
		uint16_t n = navigate_mark_at(picked.lat, picked.lon, picked.name);
		app_unlock();
		if (n)
			ui_toast("Copied: the P4's waypoint %03u", n);
		else
			ui_toast("The P4 couldn't keep it");
	}
}

static void wpt_menu(const dm_wpt_t *w)
{
	static char title[24], note[96];
	static const mitem_t it[3] = { { IC_MAP, "Show on the map", NULL, 0 }, { IC_GOTO, "Go to it", NULL, 0 },
				       { IC_PIN_ADD, "Copy to the P4's waypoints", NULL, 0 } };
	char grid[48];
	picked = *w;
	wpt_name(w, title, sizeof(title));
	fmt_grid(grid, sizeof(grid), w->lat, w->lon);
	if (w->alt_m != INT16_MIN)
		snprintf(note, sizeof(note), "%s, %d m up", grid, w->alt_m);
	else
		snprintf(note, sizeof(note), "%s", grid);
	ui_menu(title, note, it, 3, wpt_do, NULL);
}

static void wl_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == W_ROW && arg < nwl)
		wpt_menu(&wl[arg]);
	else if (id == UI_ACT0)
		dm32_lists_read();
}

static void cl_draw(scr_t *s)
{
	(void)s;
	char b[24];
	lists_get();
	lists_head(ncl, "courses");
	if (!ncl)
		return;
	for (int i = 0; i < ncl; i++) {
		char name[24];
		if (cl[i].name[0])
			snprintf(name, sizeof(name), "%s", cl[i].name);
		else
			snprintf(name, sizeof(name), "Course %u", cl[i].number);
		snprintf(b, sizeof(b), "%u waypoints", cl[i].n);
		ui_row(W_ROW, i, &(row_t){ .icon = IC_ROUTE, .label = name, .value = b, .flags = R_NEXT });
	}
}

static void cl_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == W_ROW && arg < ncl) {
		one_course = arg;
		ui_push(&d_course);
	} else if (id == UI_ACT0) {
		dm32_lists_read();
	}
}

static const dm_wpt_t *wpt_by_number(uint16_t number)
{
	for (int i = 0; i < nwl; i++)
		if (wl[i].number == number)
			return &wl[i];
	return NULL;
}

static void co_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	here(&v);
	lists_get();
	if (one_course >= ncl) {
		ui_para("The radio no longer has this course.");
		return;
	}
	const dm_course_t *c = &cl[one_course];
	for (int k = 0; k < c->n && k < DM_COURSE_PTS; k++) {
		const dm_wpt_t *w = wpt_by_number(c->wpt[k]);
		if (w) {
			wpt_row(k, w, &v);
		} else {
			char name[24];
			snprintf(name, sizeof(name), "Waypoint %03u", c->wpt[k]);
			ui_row(W_ROW, k, &(row_t){ .icon = IC_PIN, .label = name, .sub = "Not among the radio's waypoints",
						   .flags = R_STILL });
		}
	}
	if (c->n > DM_COURSE_PTS)
		ui_note("Its first 32 waypoints are shown.");
}

static void co_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id != W_ROW || one_course >= ncl || arg >= cl[one_course].n || arg >= DM_COURSE_PTS)
		return;
	const dm_wpt_t *w = wpt_by_number(cl[one_course].wpt[arg]);
	if (w)
		wpt_menu(w);
}

static void co_show(scr_t *s)
{
	static char title[24];
	lists_get();
	if (one_course < ncl && cl[one_course].name[0])
		snprintf(title, sizeof(title), "%s", cl[one_course].name);
	else
		snprintf(title, sizeof(title), "Course");
	s->title = title;
}

// ---- More: the rest, each a page of its own ------------------------------------------------------------------------
enum { MO_APRS = 1, MO_WX, MO_CABLE, MO_SAY = 5, MO_SATS, MO_PKT, MO_MEMO, MO_DATA, MO_MAIL, MO_CPS, MO_FW, MO_TOPO };

static void more_draw(scr_t *s)
{
	(void)s;
	ui_head("Tools");
	ui_card();
	dm_mail_row(MO_MAIL);
	dm_pkt_row(MO_PKT);
	dm_memo_row(MO_MEMO);
	dm_data_row(MO_DATA, 0);
	dm_data_row(MO_DATA, 1);
	dm_sats_row(MO_SATS);
	ui_row(MO_SAY, 0, &(row_t){ .icon = IC_MIC, .label = "Voice on FM", .flags = R_NEXT });
	ui_row(MO_APRS, 0, &(row_t){ .icon = IC_SEND, .label = "APRS beacon",
				     .value = V.state == DM_READY && V.aprs.built ? V.aprs.call : "", .flags = R_NEXT });
	ui_row(MO_WX, 0, &(row_t){ .icon = IC_WEATHER, .label = "Weather station", .value = cfg.wx ? "To the radio" : "",
				   .flags = R_NEXT });
	ui_card_end();
	ui_head("Radio");
	ui_card();
	dm_cps_row(MO_CPS);
	dm_fw_row(MO_FW);
	dm_topo_row(MO_TOPO);
	ui_row(MO_CABLE, 0, &(row_t){ .icon = IC_USB, .label = "The cable and the radio", .flags = R_NEXT });
	own_radio_row();
	ui_card_end();
}

static void more_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case MO_PKT: dm_pkt_open(); break;
	case MO_MEMO: dm_memo_open(); break;
	case MO_DATA: dm_data_open(arg); break;
	case MO_MAIL: dm_mail_open(); break;
	case MO_CPS: dm_cps_open(); break;
	case MO_FW: dm_fw_open(); break;
	case MO_TOPO: dm_topo_open(); break;
	case MO_SATS: dm_sats_open(); break;
	case MO_SAY: dm_say_open(); break;
	case MO_APRS: ui_push(&d_aprs); break;
	case MO_WX: ui_push(&d_wx); break;
	case MO_CABLE: ui_push(&d_cable); break;
	case ID_OWN: ui_push(&d_own); break;
	default: break;
	}
}

// ... the radio's APRS beacon
enum { AP_SEND = 1, AP_NZ, AP_ROW };

static void set_nz(void *c)
{
	(void)c;
	dm32_aprs_nz();
}

static void ap_draw(scr_t *s)
{
	(void)s;
	char b[64];
	const dm_aprs_t *a = &V.aprs;
	if (!dm_trouble(false))
		return;
	if (!a->known) {
		ui_space(20);
		ui_para("Asking the radio about its APRS.");
		return;
	}
	if (!a->built) {
		dm_notice(IC_WARN, "This radio's firmware has no APRS", "Update Tropo on the DM-32UV.", true);
		return;
	}
	ui_card();
	ui_row(AP_ROW, 0, &(row_t){ .label = "Callsign", .value = a->call[0] ? a->call : "None set", .flags = (uint16_t)(
				    R_STILL | (a->call[0] ? 0 : R_WARN)) });
	dm_mhz_text(b, sizeof(b), a->freq_hz);
	ui_row(AP_ROW, 1, &(row_t){ .label = "Frequency", .value = a->freq_hz ? b : "None set",
				    .sub = a->freq_nz ? NULL : "Not New Zealand's 144.575 MHz", .flags = (uint16_t)(R_STILL |
				    (a->freq_nz ? 0 : R_WARN)) });
	ui_row(AP_ROW, 2, &(row_t){ .label = "Its position", .value = a->pos_valid ? "From its GPS" : "None yet",
				    .flags = R_STILL });
	if (!a->auto_tx)
		snprintf(b, sizeof(b), "Off");
	else if (a->next_s >= 0) {
		char d[24];
		dm_dur_text(d, sizeof(d), (uint32_t)a->next_s);
		snprintf(b, sizeof(b), "Next in %s", d);
	} else {
		snprintf(b, sizeof(b), "On");
	}
	ui_row(AP_ROW, 3, &(row_t){ .label = "Beacons by itself", .value = b, .flags = R_STILL });
	if (a->path[0])
		ui_row(AP_ROW, 4, &(row_t){ .label = "Path", .value = a->path, .flags = R_STILL });
	ui_card_end();
	ui_space(6);
	static const char *const one[1] = { "Send position now" };
	static const uint8_t ic[1] = { IC_SEND };
	ui_buttons(AP_SEND, one, ic, 1, 0);
	if (a->beacon != DMB_IDLE)
		dm_notice(a->beacon == DMB_SENT ? IC_CHECK : a->beacon == DMB_SENDING || a->beacon == DMB_WAITING ? IC_CLOCK : IC_WARN,
		       a->beacon_note, NULL, a->beacon == DMB_FAILED || a->beacon == DMB_REFUSED || a->beacon == DMB_UNKNOWN);
	if (a->last_info[0]) {
		ui_head("The last one it sent");
		ui_note(a->last_info);
	}
	if (!a->freq_nz) {
		ui_space(6);
		static const char *const nz[1] = { "Set New Zealand's frequency" };
		ui_buttons(AP_NZ, nz, NULL, 1, -1);
	}
	ui_note("It goes the way the radio's own Send position now does: on its APRS frequency, whatever channel it is on, "
		"with its callsign, symbol and path.");
}

static void ap_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == AP_SEND)
		dm32_beacon();
	else if (id == AP_NZ)
		ui_confirm("Set the radio's APRS frequency to New Zealand's, 144.575 MHz?", "Set it", false, set_nz, NULL);
}

static void ap_show(scr_t *s) { (void)s; dm32_watch(DMW_APRS); }

// ... a Kestrel's weather, on to the radio
enum { WX_KES = 1, WX_ON, WX_ROW };

static void wx_draw(scr_t *s)
{
	(void)s;
	char b[80], c[32];
	kes_dev_t d;
	kes_status_t st;
	kestrel_dev(&d);
	kestrel_status(&st);
	ui_card();
	ui_row(WX_KES, 0, &(row_t){ .icon = IC_KESTREL, .label = "Kestrel DROP",
				    .value = !d.on ? "Off" : st.failed ? "No Bluetooth" : st.state == KS_READY ? "Connected" :
				    "Looking", .flags = (uint16_t)(R_NEXT | (d.on && st.failed ? R_WARN : 0)) });
	bl_kestrel_t k;
	uint32_t ms;
	if (kestrel_reading(&k, &ms)) {
		int o = 0;
		if (k.have[KD_TEMP])
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%d.%d" DEG "C", k.v[KD_TEMP] < 0 ? T_MINUS : "",
				      abs((int)k.v[KD_TEMP]) / 100, abs((int)k.v[KD_TEMP]) / 10 % 10);
		if (k.have[KD_RH])
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%d%%", o ? "  " T_DOT "  " : "", (int)k.v[KD_RH] / 100);
		if (k.have[KD_PRESS])
			o += snprintf(b + o, sizeof(b) - (size_t)o, "%s%d.%d hPa", o ? "  " T_DOT "  " : "", (int)k.v[KD_PRESS] / 10,
				      (int)k.v[KD_PRESS] % 10);
		if (!o)
			snprintf(b, sizeof(b), "Nothing in it");
		dm_dur_text(c, sizeof(c), (hw_ms() - ms) / 1000u);
		char ago[48];
		snprintf(ago, sizeof(ago), "%s ago", c);
		ui_row(WX_ROW, 0, &(row_t){ .label = "Its reading", .sub = b, .value = ago, .flags = R_STILL });
	} else {
		ui_row(WX_ROW, 0, &(row_t){ .label = "Its reading", .value = "None yet", .flags = R_STILL });
	}
	ui_card_end();
	ui_space(4);
	ui_card();
	ui_row(WX_ON, 0, &(row_t){ .icon = IC_HANDHELD, .label = "Send it to the DM-32",
				   .flags = (uint16_t)(R_SWITCH | (cfg.wx ? R_ON : 0)) });
	if (V.wx_sent) {
		dm_dur_text(c, sizeof(c), (hw_ms() - V.wx_ms) / 1000u);
		snprintf(b, sizeof(b), "%u, the last %s ago", (unsigned)V.wx_sent, c);
	} else {
		snprintf(b, sizeof(b), "None yet");
	}
	ui_row(WX_ROW, 1, &(row_t){ .label = "Readings sent", .value = b, .flags = R_STILL });
	ui_card_end();
	ui_note("Each reading goes down the cable as it comes. The radio shows it as its own weather and can put it in its APRS "
		"beacons, as it does with a Kestrel on Tropo Pi.");
}

static void wx_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == WX_KES) {
		scr_kestrel_open();
	} else if (id == WX_ON) {
		cfg.wx = !cfg.wx;
		cfg_save();
		dm32_wx_on(cfg.wx != 0);
	}
}

// ... the P4's own radio, and whether it is kept off while the DM-32 is used
enum { OW_PROTECT = 1 };

static void own_listen(void *ctx)
{
	(void)ctx;
	cfg.listen = 1;
	cfg_save();
	protect();
}

static void ow_draw(scr_t *s)
{
	(void)s;
	bool warn;
	const char *st = own_radio_state(&warn);
	ui_card();
	char left[40];
	if (held_until && radio_parked()) {	// the cable has gone: how long until it is back on
		snprintf(left, sizeof(left), "Off for %d s more", (int)((held_until - hw_ms()) / 1000u) + 1);
		st = left;
	}
	ui_row(0, 0, &(row_t){ .icon = IC_STATIONS, .label = "Now", .value = st, .flags = (uint16_t)(R_STILL | (warn ? R_WARN : 0)) });
	ui_row(OW_PROTECT, 0, &(row_t){ .label = "Protect the P4's radio",
					.sub = cfg.listen ? "Off: listens beside a DM-32" : "On: off with a DM-32 on USB",
					.flags = (uint16_t)(R_SWITCH | (cfg.listen ? 0 : R_ON)) });
	ui_card_end();
	if (!cfg.listen)
		ui_note("Once a DM-32UV's cable is found in the USB socket, the P4's radio is switched off, its receiver is "
			"taken off its antenna, and the antenna switch is turned to the port not in use: keep an unused MMCX1 "
			"socket empty. The DM-32UV sends 5 W a cable's length away, which on 70 cm is more than the P4's "
			"receiver is made to stand. The radio comes back on 30 seconds after the cable has gone.\n\nUntil a "
			"cable is found, and whenever the USB port is off, the P4's radio is on and nothing protects it. All "
			"of it holds only while the P4 has power.");
	else
		ui_note("The P4's radio listens whenever it is turned on, with a DM-32UV connected too, and nothing protects "
			"its receiver from it. Sending 5 W on 70 cm, the DM-32UV puts into it, by estimate, a little under "
			"what the receiver is made to stand at a metre, and more than that at 30 cm. Keep the two apart, or the "
			"DM-32UV on low power.\n\nTurned off in Settings, the P4's radio is off its antenna as before.");
}

static void ow_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id != OW_PROTECT)
		return;
	if (cfg.listen) {		// back to protected: at once
		cfg.listen = 0;
		cfg_save();
		protect();
	} else {
		ui_confirm("Let the P4's radio listen with a DM-32 connected? Nothing protects its receiver then: keep the "
			   "DM-32UV about a metre away, or on low power, when it sends on 70 cm.", "Let it listen", true,
			   own_listen, NULL);
	}
}

// ... the cable, and the radio on it
static void cb_draw(scr_t *s)
{
	(void)s;
	char b[64];
	hw_usb_t u;
	hw_usb_info(&u);
	dm_trouble(true);
	ui_card();
	if (u.state != USB_NONE) {
		snprintf(b, sizeof(b), "USB %04X:%04X", u.vid, u.pid);
		ui_row(0, 0, &(row_t){ .icon = IC_USB, .label = "In the socket", .sub = b,
				       .value = u.chip[0] ? u.chip : "Not a cable", .flags = R_STILL });
	}
	if (V.state == DM_READY) {
		ui_row(0, 0, &(row_t){ .icon = IC_HANDHELD, .label = "Radio", .value = V.board, .flags = R_STILL });
		snprintf(b, sizeof(b), "%s%s%s", V.release, V.release[0] && V.firmware[0] ? "  " : "", V.firmware);
		ui_row(0, 0, &(row_t){ .label = "Its Tropo", .value = b, .flags = R_STILL });
		if (V.uid[0])
			ui_row(0, 0, &(row_t){ .label = "Its number", .sub = V.uid, .flags = R_STILL });
	}
	snprintf(b, sizeof(b), "%u of %u", (unsigned)V.answered, (unsigned)V.asked);
	ui_row(0, 0, &(row_t){ .label = "Answered", .value = b, .flags = R_STILL });
	if (V.late || V.garbled) {
		snprintf(b, sizeof(b), "%u late, %u garbled", (unsigned)V.late, (unsigned)V.garbled);
		ui_row(0, 0, &(row_t){ .label = "On the way", .value = b, .flags = R_STILL });
	}
	ui_card_end();
	if (V.state == DM_READY) {
		ui_head("The USB socket");
		ui_note(no_power_text);
	}
	ui_head("If the cable drops out");
	ui_note("On this radio the cable's line is its PTT too. The P4 only ever asks, and waits for each answer. A 5 W "
		"transmitter this close can still get into the cable: clip-on ferrites on it help, a USB isolator more.");
}

// ---- Behind every screen ------------------------------------------------------------------------------------------
static void banner_open(void)
{
	if (!up)			// from another app: into this one
		ui_app(&app_dm32);
	if (!up)
		return;
	ui_go(&d_msgs);
	if (peer[0])
		ui_push(&d_thread);
}

void dm_show(void (*open)(void))
{
	if (!up)			// from another app: into this one
		ui_app(&app_dm32);
	if (up)
		open();
}

void dm_thread_open(const char *call)
{
	snprintf(peer, sizeof(peer), "%.9s", call);
	ui_push(&d_thread);
}

void dm32_app_poll(void)
{
	static uint32_t note_seen, wx_ms, msgs_seen;
	dm_air_poll();			// (these with the port off too: what the pages leave behind is let go of there,
	dm_keep_poll();			// what was read or deleted is written down, and the track is where the card is)
	const bool here = linked && V.state == DM_READY;
	dm_days_poll(!here ? "" : V.uid[0] ? V.uid : "radio");
	dm_sats_poll();
	dm_memo_poll();
	dm_pkt_poll();
	dm_data_poll();
	dm_mail_poll();
	dm_cps_poll();
	dm_fw_poll();
	dm_topo_poll();
	if (here && V.uid[0] && strcmp(V.uid, last_uid)) {	// (whose track is shown when there is no radio)
		snprintf(last_uid, sizeof(last_uid), "%s", V.uid);
		hw_kv_set("dm32id", last_uid, sizeof(last_uid));
	}
	cable_poll();
	// (left on, the cable's task goes on, and the P4's own radio stays as it is)
	if (linked && !up && !cfg.keep && !fw_holds() && !dm_topo_busy() && !looking())
		shut();
	if (!linked)
		return;
	protect();
	dm32_view(&V);
	if (V.note_serial != note_seen) {
		note_seen = V.note_serial;
		if (V.note[0])
			ui_toast("%s", V.note);
	}
	// a Kestrel's reading, the moment it comes
	bl_kestrel_t k;
	uint32_t ms;
	if (cfg.wx && kestrel_reading(&k, &ms) && ms != wx_ms) {
		char line[160];
		wx_ms = ms;
		if (bl_kestrel_mda(&k, line, sizeof(line)) > 0)
			dm32_weather(line);
	}
	// a message that came: said over whatever is up, unless it is being read
	uint32_t serial = dm32_msgs_serial();
	if (serial != msgs_seen) {
		msgs_seen = serial;
		int unread = dm32_unread();
		if (unread > unread_was) {
			msgs_get();
			for (int i = 0; i < nmm; i++)
				if (mm[i].state == DMM_IN && !mm[i].read) {
					if (!(ui_shown(&d_thread) && !strcmp(peer, mm[i].call))) {
						if (!ui_shown(&d_thread))
							snprintf(peer, sizeof(peer), "%s", mm[i].call);
						ui_banner(IC_MESSAGE, mm[i].call, mm[i].text, ui_shown(&d_thread) ? NULL : banner_open);
						if (P4.buzz)
							hw_buzz(120);
					}
					break;
				}
		}
		unread_was = unread;
		ui_dirty();
	}
}

static void badges(int n[TAB_N])
{
	n[1] = dm32_unread();
	n[2] = dm_pics_new();
	n[4] = dm_pkt_new() + dm_memo_new() + dm_data_new() + dm_mail_new();
}

static scr_t d_sum = { .title = "DM-32", .draw = sum_draw, .tap = sum_tap, .tick = each_second, .show = sum_show };
static scr_t d_msgs = { .title = "Messages", .draw = ml_draw, .tap = ml_tap, .tick = each_second, .show = ml_show,
			.act = { IC_EDIT } };
static scr_t d_thread = { .title = "", .draw = th_draw, .tap = th_tap, .hold = th_hold, .tick = th_tick, .show = th_show,
			  .key = th_key, .act = { IC_TRASH }, .foot_h = FOOT, .foot = th_foot };
static scr_t d_gps = { .title = "The radio's GPS", .draw = gps_draw, .tap = gps_tap, .tick = each_second, .show = gps_show };
static scr_t d_wpts = { .title = "Its waypoints", .draw = wl_draw, .tap = wl_tap, .tick = each_second,
			.act = { IC_REFRESH } };
static scr_t d_courses = { .title = "Its courses", .draw = cl_draw, .tap = cl_tap, .tick = each_second,
			   .act = { IC_REFRESH } };
static scr_t d_course = { .title = "Course", .draw = co_draw, .tap = co_tap, .tick = each_second, .show = co_show };
static scr_t d_more = { .title = "More", .draw = more_draw, .tap = more_tap, .tick = each_second, .show = watch_none };
static scr_t d_aprs = { .title = "APRS beacon", .draw = ap_draw, .tap = ap_tap, .tick = each_second, .show = ap_show };
static scr_t d_wx = { .title = "Weather station", .draw = wx_draw, .tap = wx_tap, .tick = each_second, .show = watch_none };
static scr_t d_cable = { .title = "The cable and the radio", .draw = cb_draw, .tick = each_second, .show = sum_show };
static scr_t d_own = { .title = "The P4's own radio", .draw = ow_draw, .tap = ow_tap, .tick = each_second, .show = watch_none };

static const ui_tabdef_t tabs[5] = {
	{ "Radio", IC_HANDHELD, &d_sum },
	{ "Messages", IC_MESSAGE, &d_msgs },
	{ "Pictures", IC_PHOTO, &dm_pics },
	{ "GPS", IC_LOCATE, &d_gps },
	{ "More", IC_MORE, &d_more },
};
const ui_app_t app_dm32 = { .name = "DM-32", .tabs = tabs, .n = 5, .apps = true, .badges = badges, .opened = opened,
			    .closed = closed };
