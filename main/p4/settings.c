// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The radio's page, the settings, what was found on the board, and About
#include "p4app.h"
#include "wifi.h"
#include "../voice.h"
#include "tcache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void slow_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > 700u) {
		t = hw_ms();
		ui_dirty();
	}
}

// ---- Radio --------------------------------------------------------------------------------------------------------
static scr_t rad;
enum { R_POWERED = 1, R_CALL, R_SSID, R_FREQ, R_POWER, R_ANT, R_CALLING, R_TOP, R_BEACON, R_BTEXT, R_BNOW, R_TRIM,
      R_PEERS };
static const char *const beacon_names[5] = { "Off", "Every 2 minutes", "Every 5 minutes", "Every 10 minutes",
					    "Every 30 minutes" };
static const uint8_t beacon_min[5] = { 0, 2, 5, 10, 30 };

static const char *milliwatts(int dbm)	// what a power in dBm is, near enough to think with
{
	static char b[16];
	static const uint16_t uw10[10] = { 100, 126, 158, 200, 251, 316, 398, 501, 631, 794 };	// 10^(0 .. 0.9), hundredths
	int d = dbm + 30, ten = d / 10;
	uint32_t uw = uw10[d % 10];		// hundredths of a microwatt times 10^ten
	for (int i = 0; i < ten; i++)
		uw *= 10;
	uw /= 100;
	if (uw >= 10000)
		snprintf(b, sizeof(b), "%lu mW", (unsigned long)((uw + 500) / 1000));
	else if (uw >= 1000)
		snprintf(b, sizeof(b), "%lu.%lu mW", (unsigned long)(uw / 1000), (unsigned long)(uw % 1000 / 100));
	else
		snprintf(b, sizeof(b), "0.%lu mW", (unsigned long)(uw / 100));
	return b;
}

// The start of a line that is longer than the room for it here: what comes before stop
static const char *start_of(const char *s, char stop)
{
	static char b[48];
	const char *e = s ? strchr(s, stop) : NULL;
	if (!e)
		return s;
	int n = (int)(e - s);
	while (n > 0 && s[n - 1] == ' ')
		n--;
	snprintf(b, sizeof(b), "%.*s", n, s);
	return b;
}

static void rad_draw(scr_t *s)
{
	(void)s;
	char b[64], c[64];
	ui_card();
	ui_row(R_POWERED, 0, &(row_t){ .icon = IC_RADIO, .label = "Radio",
				      .sub = !R.present ? "The radio chip wasn't found" : NULL,
				       .flags = (uint16_t)(R_SWITCH | (S.radio_on ? R_ON : 0) | (R.present ? 0 : R_WARN)) });
	ui_row(R_CALL, 0, &(row_t){ .icon = IC_EDIT, .label = "Your callsign", .value = S.call[0] ? S.call : "not set",
				    .flags = (uint16_t)(R_NEXT | (S.call[0] ? 0 : R_WARN)) });
	snprintf(b, sizeof(b), "%s-%u", S.call[0] ? S.call : "call", S.ssid);
	snprintf(c, sizeof(c), "%u", S.ssid);
	ui_row(R_SSID, 0, &(row_t){ .icon = IC_INFO, .label = "SSID", .sub = S.ssid ? b : "Tells your radios apart: 0 to 15",
				   .value = c, .flags = R_NEXT });
	ui_card_end();

	ui_head("Channel");
	ui_card();
	fmt_freq_mhz(c, sizeof(c), S.freq_hz);
	snprintf(b, sizeof(b), "%s MHz", c);
	const freq_spot_t *f = freq_spot(S.freq_hz);
	ui_row(R_FREQ, 0, &(row_t){ .icon = IC_STATIONS, .label = "Frequency",
				   .sub = f ? f->what : "Not in the band plan's list",
				    .value = b, .flags = R_NEXT });
	snprintf(c, sizeof(c), "%d dBm", S.power_dbm);
	ui_row(R_POWER, 0, &(row_t){ .icon = IC_BOLT, .label = "Power", .sub = milliwatts(S.power_dbm), .value = c,
				    .flags = R_NEXT });
	ui_row(R_ANT, 0, &(row_t){ .icon = IC_ANTENNA, .label = "Antenna", .sub = P4.ext_antenna ? "On the MMCX1 socket" :
				  "The one inside the case",
				   .value = P4.ext_antenna ? "outside" : "inside", .flags = R_NEXT });
	ui_card_end();

	ui_head("Speed");
	ui_card();
	ui_row(R_CALLING, 0, &(row_t){ .icon = IC_BELL, .label = "Calls on", .sub = S.calling == TL_L_SHARED ?
				      calling_name(S.calling) : start_of(calling_name(S.calling), '('),
				      .flags = R_NEXT });
	ui_row(R_TOP, 0, &(row_t){ .icon = IC_WSPR, .label = "Fastest level", .sub = start_of(top_note(S.top), ':'),
				  .value = tl_levels[S.top].name, .flags = R_NEXT });
	ui_card_end();

	ui_head("Position beacon");
	ui_card();
	int k = 0;
	for (int i = 0; i < 5; i++)
		if (beacon_min[i] == S.beacon_min)
			k = i;
	ui_row(R_BEACON, 0, &(row_t){ .icon = IC_CLOCK, .label = "Send where I am", .sub = beacon_names[k], .flags = R_NEXT });
	ui_row(R_BTEXT, 0, &(row_t){ .icon = IC_MESSAGE, .label = "Words with it",
				    .sub = S.beacon_text[0] ? S.beacon_text : "None", .flags = R_NEXT });
	ui_row(R_BNOW, 0, &(row_t){ .icon = IC_SEND, .label = "Send it now" });
	ui_card_end();

	ui_head("Now");
	ui_card();
	ui_row(0, 0, &(row_t){ .label = "State", .value = !R.present ? "no radio chip" : R.err[0] ? R.err : !S.radio_on ?
			      "off" : R.state == RADIO_TX ?
			       "sending" : R.state == RADIO_RX ? "receiving" : "listening", .flags = R_STILL });
	snprintf(b, sizeof(b), "%d dBm", R.noise);
	ui_row(0, 0, &(row_t){ .label = "Noise", .value = R.noise ? b : "measuring", .flags = R_STILL });
	if (R.rx_count)
		snprintf(c, sizeof(c), "%d dBm, %s", R.last_rssi, tl_levels[R.last_level].name);
	else
		snprintf(c, sizeof(c), "nothing yet");
	ui_row(0, 0, &(row_t){ .label = "Last heard", .value = c, .flags = R_STILL });
	snprintf(b, sizeof(b), "%lu out, %lu in", (unsigned long)R.tx_count, (unsigned long)R.rx_count);
	ui_row(0, 0, &(row_t){ .label = "Packets", .value = b, .flags = R_STILL });
	snprintf(c, sizeof(c), "%lu:%02lu", (unsigned long)(R.air_ms / 60000u), (unsigned long)(R.air_ms / 1000u % 60u));
	ui_row(0, 0, &(row_t){ .label = "On the air since start", .value = c, .flags = R_STILL });
	ui_row(R_PEERS, 0, &(row_t){ .label = "Stations and levels", .flags = R_NEXT });
	ui_card_end();

	ui_head("This board");
	snprintf(b, sizeof(b), "%s%d.%02d ppm", S.trim_cppm < 0 ? T_MINUS : "+", abs(S.trim_cppm) / 100,
		 abs(S.trim_cppm) % 100);
	ui_row(R_TRIM, 0, &(row_t){ .label = "Frequency trim", .sub = "Plus when it runs high", .value = b, .flags = R_NEXT });
}

static void set_call(const char *t, void *c)
{
	(void)c;
	char base[8] = "";
	int n = 0;
	for (const char *p = t; *p && *p != '-' && n < 6; p++)
		if ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))
			base[n++] = *p;
	base[n] = 0;
	snprintf(S.call, sizeof(S.call), "%s", base);
	const char *d = strchr(t, '-');
	if (d)
		S.ssid = (uint8_t)(atoi(d + 1) & 15);
	settings_save();
	radio_reconfigure();
	app_wx_sources();		// (the weather of "your own stations" goes by it)
}
static void set_ssid(int32_t v, void *c) { (void)c; S.ssid = (uint8_t)v; settings_save(); radio_reconfigure(); }
static void set_power(int32_t v, void *c) { (void)c; S.power_dbm = (int8_t)v; settings_save(); radio_reconfigure(); }
static void set_trim(int32_t v, void *c) { (void)c; S.trim_cppm = (int16_t)v; settings_save(); radio_reconfigure(); }
static void set_btext(const char *t, void *c)
{
	(void)c;
	snprintf(S.beacon_text, sizeof(S.beacon_text), "%s", t);
	settings_save();
}

static void set_freq(int32_t v, void *c)	// in hundreds of hertz
{
	(void)c;
	uint32_t hz = (uint32_t)v * 100u;
	if (hz < 430000000u || hz > 440000000u) {
		ui_toast("The 70 cm band is 430 to 440 MHz");
		return;
	}
	S.freq_hz = hz;
	settings_save();
	radio_reconfigure();
}

static void pick_freq(int i, void *c)
{
	(void)c;
	if (i < FREQ_SPOTS)
		set_freq((int32_t)(freq_spots[i].hz / 100u), NULL);
	else
		ui_edit_num("Frequency", (int32_t)(S.freq_hz / 100), 4300000, 4400000, 125, 4, "MHz", set_freq, NULL);
}

static void pick_power(int i, void *c)
{
	(void)c;
	static const int8_t p[5] = { 22, 17, 14, 10, 0 };
	if (i < 5)
		set_power(p[i], NULL);
	else
		ui_edit_num("Power", S.power_dbm, hw_rf_min_dbm(), hw_rf_max_dbm(), 1, 0, "dBm", set_power, NULL);
}

static void pick_calling(int i, void *c)
{
	(void)c;
	S.calling = calling_levels[i];
	settings_save();
	radio_reconfigure();
	if (tl_wide(S.calling))
		ui_toast("No DM-32UV hears this; about 150 kHz wide");
	else if (S.calling != TL_L_SHARED)
		ui_toast(CALLING_NO_DM32 ": LilyGO radios only");
}

static void pick_top(int i, void *c)
{
	(void)c;
	S.top = tl_ladder[TL_LADDER_FAST + i];
	settings_save();
	radio_reconfigure();
	if (top_note(S.top))
		ui_toast("%s", top_note(S.top));
}

static void pick_beacon(int i, void *c) { (void)c; S.beacon_min = beacon_min[i]; settings_save(); }

static void peers_sheet(void)
{
	static char txt[400];
	int o = snprintf(txt, sizeof(txt), "The level each station last asked for:\n");
	int n = 0;
	app_lock();
	for (unsigned i = 0; i < TL_MAX_PEERS && o < (int)sizeof(txt) - 48; i++) {
		const tl_peer_t *p = &LINK.peers[i];
		if (!p->used || !p->heard_ms)
			continue;
		o += snprintf(txt + o, sizeof(txt) - (size_t)o, "\n%s: %s, top %s, %d dBm", p->call, tl_levels[p->level].name,
			      tl_levels[p->top].name, p->rssi);
		n++;
	}
	app_unlock();
	ui_tell("Stations and levels", n ? txt : "No station has been heard on the link yet.");
}

static void rad_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	mitem_t it[12];
	switch (id) {
	case R_POWERED:
		S.radio_on = !S.radio_on;
		settings_save();
		break;
	case R_CALL: ui_edit_text("Your callsign", "Without the SSID: that is set beside it", S.call, 6, ED_CALL, "Save",
				  set_call, NULL); break;
	case R_SSID: ui_edit_num("SSID, 0 for none", S.ssid, 0, 15, 1, 0, "", set_ssid, NULL); break;
	case R_FREQ: {
		static char lab[FREQ_SPOTS][24];
		for (int i = 0; i < FREQ_SPOTS; i++) {
			char f[16];
			fmt_freq_mhz(f, sizeof(f), freq_spots[i].hz);
			snprintf(lab[i], sizeof(lab[i]), "%s MHz", f);
			it[i] = (mitem_t){ IC_NONE, lab[i], freq_spots[i].what, S.freq_hz == freq_spots[i].hz ? MI_ON : 0 };
		}
		it[FREQ_SPOTS] = (mitem_t){ IC_NONE, "Another", "430 to 440 MHz", freq_spot(S.freq_hz) ? 0 : MI_ON };
		ui_menu("Frequency", "New Zealand's band plan for 70 cm. Every radio on the link is on the same one.", it,
			FREQ_SPOTS + 1, pick_freq, NULL);
		break;
	}
	case R_POWER: {
		static const char *const lab[5] = { "22 dBm", "17 dBm", "14 dBm", "10 dBm", "0 dBm" };
		static const char *const sub[5] = { "160 mW: the most there is", "50 mW", "25 mW", "10 mW", "1 mW: on the bench" };
		static const int8_t p[5] = { 22, 17, 14, 10, 0 };
		bool one = false;
		for (int i = 0; i < 5; i++) {
			it[i] = (mitem_t){ IC_NONE, lab[i], sub[i], S.power_dbm == p[i] ? MI_ON : 0 };
			one |= S.power_dbm == p[i];
		}
		it[5] = (mitem_t){ IC_NONE, "Another", NULL, one ? 0 : MI_ON };
		ui_menu("Power", NULL, it, 6, pick_power, NULL);
		break;
	}
	case R_ANT: p4_antenna_ask(); break;
	case R_CALLING:
		for (int i = 0; i < CALLING_N; i++)
			it[i] = (mitem_t){ IC_NONE, calling_short(calling_levels[i]), calling_name(calling_levels[i]),
					  S.calling == calling_levels[i] ? MI_ON : 0 };
		ui_menu("Calls on", "The level this radio listens and calls on. Radios that talk to each other use the same one.",
			it, CALLING_N, pick_calling, NULL);
		break;
	case R_TOP: {
		static char wide[TL_LADDER_FAST_LEN][40];
		for (int i = 0; i < TL_LADDER_FAST_LEN; i++) {
			uint8_t l = tl_ladder[TL_LADDER_FAST + i];
			snprintf(wide[i], sizeof(wide[i]), "%s", top_note(l) ? start_of(top_note(l), ':') : "");
			it[i] = (mitem_t){ IC_NONE, tl_levels[l].name, wide[i], S.top == l ? MI_ON : 0 };
		}
		ui_menu("Fastest level", "The receiver picks the level for each burst, up to this one.", it, TL_LADDER_FAST_LEN,
			pick_top, NULL);
		break;
	}
	case R_BEACON:
		for (int i = 0; i < 5; i++)
			it[i] = (mitem_t){ IC_NONE, beacon_names[i], NULL, S.beacon_min == beacon_min[i] ? MI_ON : 0 };
		ui_menu("Send where I am", NULL, it, 5, pick_beacon, NULL);
		break;
	case R_BTEXT: ui_edit_text("Words with the position", NULL, S.beacon_text, 35, ED_TEXT, "Save", set_btext,
				   NULL); break;
	case R_BNOW: p4_beacon(); break;
	case R_TRIM: ui_edit_num("Trim, plus if it runs high", S.trim_cppm, -2000, 2000, 5, 2, "ppm", set_trim, NULL); break;
	case R_PEERS: peers_sheet(); break;
	default: break;
	}
}

void scr_radio_open(void)
{
	rad = (scr_t){ .title = "Radio", .draw = rad_draw, .tap = rad_tap, .tick = slow_tick };
	ui_push(&rad);
}

// ---- Settings -----------------------------------------------------------------------------------------------------
static scr_t set;
// ---- The microSD card ----------------------------------------------------------------------------------------------
static void card_size(char *b, size_t n, uint64_t bytes, bool tenths)	// as it says on the card: 1 GB is 1000 MB
{
	if (bytes < 1000000000ull)
		snprintf(b, n, "%u MB", (unsigned)(bytes / 1000000u));
	else if (bytes >= 999500000000ull)
		snprintf(b, n, "%u.%u TB", (unsigned)(bytes / 1000000000000ull), (unsigned)(bytes / 100000000000ull % 10u));
	else if (tenths && bytes < 100000000000ull)
		snprintf(b, n, "%u.%u GB", (unsigned)(bytes / 1000000000ull), (unsigned)(bytes / 100000000ull % 10u));
	else
		snprintf(b, n, "%u GB", (unsigned)((bytes + 500000000ull) / 1000000000ull));
}

// What is in the slot, in a line (short enough for the second line of a row), by what is known of it
void card_line(char *t, size_t n, const sd_info_t *i)
{
	static const char *const seen[] = { "Unreadable", "Unreadable", "Blank", "NTFS", "Linux format", "Mac format" };
	char all[16], fr[16];
	switch (i->state) {
	case SD_OK:
		card_size(all, sizeof(all), i->size, false);
		card_size(fr, sizeof(fr), i->free, true);
		if (i->ro)		// (a card at the end of its life: the map on it still works)
			snprintf(t, n, "Worn out. It can only be read");
		else if (i->free_known)
			snprintf(t, n, "%s free of %s", fr, all);
		else
			snprintf(t, n, "%s. Counting what is free", all);
		break;
	case SD_FORMAT:		// (a computer formats it: nothing here wipes a card)
		snprintf(t, n, "%s: use exFAT or FAT32", seen[i->seen <= SD_SEEN_MAC ? i->seen : 0]);
		break;
	case SD_FAULT: snprintf(t, n, "It is failing"); break;
	default: snprintf(t, n, "None found");
	}
}

// ... brief: for its row in Settings, which a tap looks into again; or for the Hardware page
void card_text(char *t, size_t n, bool brief)
{
	static const char *const kinds[] = { "", "FAT12", "FAT16", "FAT32", "exFAT" };
	sd_info_t i;
	char all[16];
	hw_sd_info(&i, brief);
	if (brief && i.state == SD_FAULT) {
		snprintf(t, n, "It is failing. Tap to try again");
	} else if (brief && i.state != SD_OK && i.state != SD_FORMAT) {
		snprintf(t, n, "None found. Put one in");
	} else if (brief || i.state != SD_OK) {
		card_line(t, n, &i);
	} else {
		card_size(all, sizeof(all), i.card, true);
		// (and how many reads or writes had to be tried again or failed, or that it is no longer written)
		int k = snprintf(t, n, "%s %s, %d MHz", all, kinds[i.fs <= SD_FS_EXFAT ? i.fs : 0], i.khz / 1000);
		unsigned wrong = (unsigned)(i.put_right + i.failed);
		if (k > 0 && (size_t)k < n && i.ro)
			snprintf(t + k, n - (size_t)k, ", read only");
		else if (k > 0 && (size_t)k < n && wrong)
			snprintf(t + k, n - (size_t)k, ", %u slip%s", wrong > 999 ? 999 : wrong, wrong == 1 ? "" : "s");
	}
}

static bool card_asked;
static uint32_t card_asked_at;
static void card_look(void)
{
	sd_info_t i;
	hw_sd_info(&i, false);
	card_asked = true;
	card_asked_at = i.looks;
	hw_sd_retry();
}

// A card going in or coming out, noticed by its own task (sdcard.h): said here, and the photos are looked for where
// they now are. (The map's packs are opened again by the task that reads them, p4_main.c)
void card_poll(void)
{
	static sd_info_t was;
	static bool begun;
	sd_info_t i;
	hw_sd_info(&i, false);
	if (!begun) {			// what was there when the radio started is no news
		begun = true;
		was = i;
		return;
	}
	bool news = i.state != was.state || i.gen != was.gen;
	if (i.ro && !was.ro)
		ui_toast("The card can't be written any more");
	else if (i.gen != was.gen && i.state == SD_OK)
		ui_toast(i.ro ? "The card is in, for reading only" : "The card is in");
	else if (i.state != was.state && i.state == SD_FORMAT)
		ui_toast("This card can't be read: Settings says why");
	else if (i.state != was.state && i.state == SD_FAULT)
		ui_toast("The card failed: starting it again");
	else if (i.state != was.state && i.state == SD_NONE && was.state == SD_OK)
		ui_toast("The card is out");
	if (card_asked && i.looks != card_asked_at) {
		card_asked = false;
		if (!news && i.state == SD_NONE)
			ui_toast("No card found");
	}
	if (news)
		photo_look();
	if (news || i.free_known != was.free_known || i.free != was.free || i.put_right != was.put_right ||
	    i.failed != was.failed || i.ro != was.ro)
		ui_dirty();
	was = i;
}

enum { S_BRIGHT = 1, S_NIGHT, S_SLEEP, S_BEEP, S_BUZZ, S_VOL, S_MAPS, S_CARD, S_HW, S_DEL, S_ABOUT, S_COMPASS, S_TURNS, S_KEYS_LIGHT, S_KEYS, S_WIFI, S_TABLET, S_DM32 };
static const char *const turn_names[TURNS_N] = { "With the radio", "Stays upright", "Stays sideways" };
static const uint16_t sleeps[6] = { 30, 60, 120, 300, 600, 0 };
static const char *const sleep_names[6] = { "30 seconds", "1 minute", "2 minutes", "5 minutes", "10 minutes", "Never" };
const char *p4_turns_option(int i, int *v) { *v = i; return i < TURNS_N ? turn_names[i] : NULL; }
const char *p4_sleep_option(int i, int *v) { *v = i < 6 ? sleeps[i] : 0; return i < 6 ? sleep_names[i] : NULL; }

static void set_draw(scr_t *s)
{
	(void)s;
	char b[64];
	ui_head("Screen");
	ui_card();
	snprintf(b, sizeof(b), "%u", S.brightness);
	ui_slider(S_BRIGHT, "Brightness", b, S.brightness, 1, 16);
	ui_row(S_NIGHT, 0, &(row_t){ .icon = IC_MOON, .label = "Night colors", .sub = "Red on black",
				    .flags = (uint16_t)(R_SWITCH | (S.night ? R_ON : 0)) });
	const char *sl = "Never";
	for (int i = 0; i < 6; i++)
		if (sleeps[i] == P4.sleep_s)
			sl = sleep_names[i];
	ui_row(S_SLEEP, 0, &(row_t){ .icon = IC_CLOCK, .label = "Turn off after", .value = sl, .flags = R_NEXT });
	ui_row(S_TURNS, 0, &(row_t){ .icon = IC_TURN, .label = "Turns", .value = turn_names[P4.turns < TURNS_N ? P4.turns : 0],
				    .flags = R_NEXT });
	ui_card_end();
	ui_note("The P4 BOOT button on the side turns the screen off and on, and takes the photo on the camera's page. The radio "
		"and the track go on without the screen; the GPS rests when nothing needs it.");

	if (hw_kb_there()) {		// LilyGO's keyboard board is on
		const int l = kb_light_set();
		ui_head("Keyboard");
		ui_card();
		snprintf(b, sizeof(b), l ? "%d" : "Off", l);
		ui_slider(S_KEYS_LIGHT, "Its light", b, l, 0, 10);
		ui_row(S_KEYS, 0, &(row_t){ .icon = IC_KEY, .label = "What its keys do", .flags = R_NEXT });
		ui_card_end();
		ui_note("The keys are lit for half a minute after the last key or touch, and hardly at all in the night colors.");
	}

	ui_head("Wi-Fi");
	net_line(b, sizeof(b));
	ui_row(S_WIFI, 0, &(row_t){ .icon = IC_WIFI, .label = "Wi-Fi and hotspot", .sub = b, .flags = R_NEXT });

	ui_head("On a USB cable");
	ui_card();
	tablet_line(b, sizeof(b));
	ui_row(S_TABLET, 0, &(row_t){ .icon = IC_USB, .label = "Tablet", .sub = b, .flags = R_NEXT });
	ui_row(S_DM32, 0, &(row_t){ .icon = IC_HANDHELD, .label = "Always show the DM-32", .sub = "Not only with its cable in",
				    .flags = (uint16_t)(R_SWITCH | (P4.dm32_always ? R_ON : 0)) });
	ui_card_end();

	ui_head("When a message comes");
	ui_card();
	ui_row(S_BEEP, 0, &(row_t){ .icon = IC_BELL, .label = "Beep",
				   .flags = (uint16_t)(R_SWITCH | (S.beep_msg ? R_ON : 0)) });
	ui_row(S_BUZZ, 0, &(row_t){ .icon = IC_PHONE, .label = "Buzz", .flags = (uint16_t)(R_SWITCH | (P4.buzz ? R_ON : 0)) });
	snprintf(b, sizeof(b), "%u", VOICE.volume);
	ui_slider(S_VOL, "Volume", b, VOICE.volume, 1, VOICE_VOL_MAX);
	ui_card_end();

	ui_head("Maps");
	ui_card();
	ui_row(S_MAPS, 0, &(row_t){ .icon = IC_LAYERS, .label = "Map shown", .sub = map_layer_name(), .flags = R_NEXT });
	card_text(b, sizeof(b), true);
	ui_row(S_CARD, 0, &(row_t){ .icon = IC_CARD, .label = "microSD card", .sub = b,
				   .flags = hw_sd_ok() ? R_STILL : R_WARN });
	ui_row(0, 0, &(row_t){ .icon = IC_MOUNTAIN, .label = "Topo maps", .sub = map_info(), .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_SATELLITE, .label = "Aerial photos", .sub = map_aerial_info(), .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_WAVES, .label = "Sea floor", .sub = map_sea_info(), .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_WORLD, .label = "The world", .sub = map_world_info(), .flags = R_STILL });
	ui_card_end();

	ui_head("The rest");
	ui_card();
	ui_row(S_COMPASS, 0, &(row_t){ .icon = IC_COMPASS, .label = "Compass", .value = !hw_motion_present() ? "none found" :
				      P4.calibrated ? "calibrated" : "calibrate it",
				       .flags = R_NEXT });
	ui_row(S_HW, 0, &(row_t){ .icon = IC_CHIP, .label = "Hardware", .sub = "What answered at the start",
				 .flags = R_NEXT });
	ui_row(S_DEL, 0, &(row_t){ .icon = IC_TRASH, .label = "Delete all messages", .color = th.warn });
	ui_row(S_ABOUT, 0, &(row_t){ .icon = IC_INFO, .label = "About", .flags = R_NEXT });
	ui_card_end();
}

static void del_msgs(void *c) { (void)c; msg_delete_all(); ui_toast("Messages deleted"); }

static void pick_sleep(int i, void *c)
{
	(void)c;
	P4.sleep_s = sleeps[i];
	p4_save();
	ui_sleep_after(p4_sleep_s());
}

static void pick_turns(int i, void *c)
{
	(void)c;
	P4.turns = (uint8_t)i;
	p4_save();
	ui_dirty();
}

static void turns_menu(void)
{
	static const char *const sub[TURNS_N] = { NULL, "However it is held", "The way it was last held sideways" };
	mitem_t it[TURNS_N];
	for (int i = 0; i < TURNS_N; i++)
		it[i] = (mitem_t){ IC_NONE, turn_names[i], sub[i], P4.turns == i ? MI_ON : 0 };
	ui_menu("The screen turns", hw_motion_present() ? NULL : "No motion sensor answered: it can't feel how it is held.", it, TURNS_N,
		pick_turns, NULL);
}

void p4_sleep_menu(void)
{
	mitem_t it[6];
	for (int i = 0; i < 6; i++)
		it[i] = (mitem_t){ IC_NONE, sleep_names[i], NULL, P4.sleep_s == sleeps[i] ? MI_ON : 0 };
	ui_menu("Turn the screen off after", saver_on() ? "The battery saver is on: 30 seconds until it is off again." : NULL, it,
		6, pick_sleep, NULL);
}

// ---- What the keys of LilyGO's keyboard do ----
static scr_t kbp;
static void key_line(const char *keys, const char *what)
{
	const int x = UI_SIDE + 14, w = 150, y = ui_y();
	const int h = d_wrap(&f24, 0, 0, UI_W - 28 - w, what, 0, 0, false, false);
	d_text_fit(&f24, x, y, w - 10, keys, th_night ? th.fg : th.acc);
	d_wrap(&f24, x + w, y, UI_W - 28 - w, what, th.fg, 0, false, true);
	ui_space(h + 8);
}
static void kbp_draw(scr_t *s)
{
	(void)s;
	ui_head("Anywhere");
	key_line("Arrows", "Mark one thing after another. Left and right move a slider");
	key_line("Enter", "Presses what is marked, held as a finger holds it. So does the space bar");
	key_line("Esc", "Back");
	key_line("Tab", "The next tab; with Shift the one before");
	key_line("F1 to F5", "Each of the tabs");
	key_line("Window", "The apps");
	key_line("Fn + arrows", "A page on or back, or to the start or the end");
	ui_head("On a map");
	key_line("Arrows", "Move it. With Shift: to its buttons, and in 3D turn and tilt it");
	key_line("I, O", "Nearer and farther. So do + and -");
	key_line("C, space", "To where you are");
	key_line("Enter", "What is in the middle, or how deep it is there in 3D");
	key_line("G, M", "Go to that; mark a waypoint there");
	key_line("L, A", "The maps there are; the next of them");
	key_line("N, V", "In 3D: north up, and from straight above");
	ui_head("Messages");
	key_line("Any letter", "Begins an answer to the station whose messages are open. Enter sends it, Esc leaves it");
	key_line("Microphone", "Says it instead: a voice memo");
	ui_head("CW");
	key_line("Space", "The hand key. Set to paddles, they are the arrows left and right");
	key_line("Any letter", "Begins a text to send in Morse");
	ui_head("Voice, camera and photos");
	key_line("Space", "Hold it and talk; or take the photo. So does the key with the microphone");
	key_line("Left, right", "The photos before and after this one");
	ui_note("Its small lights: green for Caps Lock, red while the radio sends, yellow for a message you haven't read.");
}
static void kbp_open(void)
{
	kbp = (scr_t){ .title = "What the keys do", .draw = kbp_draw };
	ui_push(&kbp);
}

static void set_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case S_KEYS: kbp_open(); break;
	case S_WIFI: scr_wifi_open(); break;
	case S_TABLET: scr_tablet_open(); break;
	case S_DM32:
		P4.dm32_always = !P4.dm32_always;
		p4_save();
		break;
	case S_NIGHT:
		S.night = !S.night;
		d_theme(S.night);
		settings_save();
		break;
	case S_SLEEP: p4_sleep_menu(); break;
	case S_TURNS: turns_menu(); break;
	case S_BEEP:
		S.beep_msg = !S.beep_msg;
		settings_save();
		break;
	case S_BUZZ:
		P4.buzz = !P4.buzz;
		p4_save();
		if (P4.buzz)
			hw_buzz(120);
		break;
	case S_MAPS: map_layers_menu(); break;
	case S_CARD:
		card_look();
		break;
	case S_COMPASS: scr_compass_open(); break;
	case S_HW: scr_hardware_open(); break;
	case S_DEL: ui_confirm("Delete every message?", "Delete", true, del_msgs, NULL); break;
	case S_ABOUT: scr_about_open(); break;
	default: break;
	}
}

static void set_slide(scr_t *s, int id, int v, bool done)
{
	(void)s;
	if (id == S_BRIGHT) {
		S.brightness = (uint8_t)v;
		hw_backlight(p4_backlight_level());
		if (done)
			settings_save();
	} else if (id == S_KEYS_LIGHT) {
		P4.kb_light = (uint8_t)(v + 1);
		if (done)
			p4_save();
	} else if (id == S_VOL) {
		VOICE.volume = (uint8_t)v;
		if (done) {
			voice_save();
			hw_beep(1200, 120);	// how loud that is
		}
	}
}

void scr_settings_open(void)
{
	set = (scr_t){ .title = "Settings", .draw = set_draw, .tap = set_tap, .slide = set_slide };
	ui_push(&set);
}

// ---- Hardware -----------------------------------------------------------------------------------------------------
static scr_t hwp;
static void hwp_draw(scr_t *s)
{
	(void)s;
	ui_note("Each part of the T-Display P4, and whether it answered when the radio started. One that didn't may be "
		"another version of the board, a loose cable, or a bug in this firmware.");
	ui_card();
	for (int i = 0; i < HW_REPORT_N; i++) {
		const char *name;
		char t[64];
		bool ok;
		if (!hw_report(i, &name, t, sizeof(t), &ok))
			continue;
		ui_row(0, 0, &(row_t){ .icon = ok ? IC_CHECK : IC_WARN, .label = name, .sub = t, .flags = R_STILL, .color = ok ? 0 :
				      th.warn });
	}
	ui_card_end();
}

void scr_hardware_open(void)
{
	hwp = (scr_t){ .title = "Hardware", .draw = hwp_draw, .tick = slow_tick };
	ui_push(&hwp);
}

// ---- About --------------------------------------------------------------------------------------------------------
static scr_t about;
static void about_draw(scr_t *s)
{
	(void)s;
	ui_space(6);
	d_text(&f44b, UI_SIDE + 14, ui_y(), APP_NAME " " APP_VERSION, th.fg);
	ui_space(f44b.line + 4);
	ui_para("For the LilyGO T-Display P4 with the TFT screen and the SX1262 radio.");
	ui_para("It talks to DM-32UVs running Tropo on the shared level. Between LilyGO radios each burst goes at the level "
		"the receiver asks for.");
	ui_para("Carry a map and a compass in the hills.");
	ui_head("On the map");
	ui_note("Drag to move, pinch to zoom, tap twice to zoom in, tap with two fingers to zoom out. Hold a finger down on "
		"a spot to mark it or to go there.");
	ui_head("Whose work is in it");
	ui_note("Maps: Topo50 and Topo250, sourced from Toitu Te Whenua LINZ, CC BY 4.0. Sea floor: LINZ and DOC, CC BY 4.0; "
		"NIWA.\n"
		"Navigation, APRS and weather: Tropo, Tramper Nav Basic and RadioFoundry, MIT.\n"
		"Wi-Fi and Bluetooth: ESP-IDF and ESP-Hosted by Espressif, Apache-2.0.\n"
		"Letters: Atkinson Hyperlegible Next by the Braille Institute, OFL-1.1. Icons: Tabler Icons, MIT.\n"
		"Magnetic variation: World Magnetic Model 2025, NCEI and BGS.\n"
		"This firmware: MIT.");
}

void scr_about_open(void)
{
	about = (scr_t){ .title = "About", .draw = about_draw };
	ui_push(&about);
}
