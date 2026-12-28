// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the pages of the codeplug (dmcps.h). Its channels, zones, contacts and RX groups, each a list and a page for one of
// them. What is changed is changed here at once, and stays here until "Write to the radio"; what the radio couldn't have isn't taken
#include "dmcps.h"
#include "../inbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scr_t main_, chans, chan, zones, zone_, people, person, groups, group, radio_, backups, backup, tones, pick;
static const char *const watts[CP_POWERS] = { "0.5 W", "1 W", "2.5 W", "5 W", "All it has" };

// ---- What several pages say -------------------------------------------------------------------------------------------------
static void when_text(char *b, size_t n, uint32_t utc)
{
	b[0] = 0;
	if (utc)
		fmt_when(b, (int)n, utc + (uint32_t)(nav_nz_utc_q(utc) * 900));
}
static void when_within(char *b, size_t n, uint32_t utc)	// ... inside a sentence: "today 17:45"
{
	when_text(b, n, utc);
	if (!strncmp(b, "Today", 5))
		b[0] = 't';
}
static void mhz(char *b, size_t n, uint32_t hz)	// "146.750", or as many figures as it takes
{
	snprintf(b, n, "%u.%05u", (unsigned)(hz / 1000000u), (unsigned)(hz / 10u % 100000u));
	for (size_t k = strlen(b); k > 5 && b[k - 1] == '0' && b[k - 4] != '.'; k--)
		b[k - 1] = 0;
}
static void shift(char *b, size_t n, const cp_chan_t *c)	// how far what it sends on is from what it hears on
{
	const int32_t d = (int32_t)(c->tx - c->rx);
	const uint32_t a = (uint32_t)(d < 0 ? -d : d);
	char t[16];
	if (!d) {
		b[0] = 0;
	} else if (a < 20000000u) {
		mhz(t, sizeof(t), a);
		snprintf(b, n, "%s%s", d < 0 ? T_MINUS : "+", t);
	} else {
		mhz(t, sizeof(t), c->tx);
		snprintf(b, n, "sends on %s", t);
	}
}
static bool a_name(char out[CP_NAME + 1], const char *typed, int most)	// what was typed, as the radio can have it. False: said why not
{
	char u[CP_NAME * 4 + 8];
	d_to_utf8(u, sizeof(u), typed);
	if (cp_name(out, u, most))
		return true;
	ui_toast(u[strspn(u, " ")] ? "The radio has no such letters" : "It needs a name");
	return false;
}
static const char *plural(int n, const char *one, const char *more) { return n == 1 ? one : more; }
static void list_edits(char *b, size_t n, const cp_diffs_t *d)	// "2 channels, 1 zone"
{
	const struct { const cp_diff_t *d; const char *one, *more; } k[] = { { &d->ch, "channel", "channels" }, { &d->zone, "zone", "zones" }, { &d->contact, "contact", "contacts" }, { &d->list, "RX group", "RX groups" } };
	size_t at = 0;
	b[0] = 0;
	for (int i = 0; i < 4 && at < n; i++) {
		const int c = k[i].d->added + k[i].d->changed + k[i].d->gone;
		if (c)
			at += (size_t)snprintf(b + at, n - at, "%s%d %s", at ? ", " : "", c, plural(c, k[i].one, k[i].more));
	}
	if (d->radio && at < n)
		snprintf(b + at, n - at, "%sthe radio's name or DMR ID", at ? ", " : "");
}
static void none_here(void) { ui_para("There is no codeplug here at the moment."); }
static bool stale(uint32_t *seen)	// the codeplug is another since a page of one of its records took that out of it
{
	const bool r = *seen != cps_now()->serial;
	*seen = cps_now()->serial;
	return r;
}

// ---- The codeplug ---------------------------------------------------------------------------------------------------------------
enum { M_RADIO = 1, M_CHANS, M_ZONES, M_PEOPLE, M_GROUPS, M_BACKUPS, M_WRITE, M_DISCARD, M_ANYWAY, M_LEAVE, M_STOP, M_READ, M_FILE, M_SAVE };
static void job_card(void)
{
	const cps_job_t *j = cps_job();
	char b[64];
	if (j->going) {
		if (j->of)
			snprintf(b, sizeof(b), "%d of %d %s", j->done, j->of, plural(j->of, "block", "blocks"));
		else
			snprintf(b, sizeof(b), "..");
		ui_card();
		ui_row(0, 0, &(row_t){ .icon = IC_REFRESH, .label = j->step ? j->step : "", .sub = b, .flags = R_STILL | R_STRONG });
		ui_card_end();
		ui_space(-6);
		ui_bar(UI_SIDE + 20, ui_y(), UI_W - 40, 14, j->of ? j->done * 100 / j->of : 0, th.acc);
		ui_space(28);
	} else if (j->say[0]) {
		dm_job_notice(j->ok, false, j->ask ? "Not written" : "It didn't work", j->say);
		if (j->ask) {
			static const char *const w[2] = { "Write anyway", "Leave it" };
			static const uint8_t ic[2] = { IC_UP, IC_CLOSE };
			ui_note("Written anyway, your changes go in, and what was changed in the same channel, zone or contact on the radio is lost. A backup of it is kept here.");
			ui_buttons(M_ANYWAY, w, ic, 2, -1);
		}
	}
}
static void main_draw(scr_t *s)
{
	(void)s;
	const cps_now_t *n = cps_now();
	char b[160], v[4][12], t[32];
	(void)dm_trouble(false);
	job_card();
	if (!n->there) {
		ui_para("There is no codeplug here yet. With the radio on the cable it is read by itself, a few seconds after it is found, and kept here.");
		return;
	}
	if (n->d.all) {
		list_edits(b, sizeof(b), &n->d);
		if (b[0] >= 'a' && b[0] <= 'z')
			b[0] -= 'a' - 'A';
		dm_notice(IC_EDIT, n->file ? "From a file, not in the radio yet" : "Not in the radio yet", b, false);
		if (n->other && !cps_job()->ask)
			ui_note("The radio's own codeplug has changed since you began.");
		static const char *const w[2] = { "Write", "Discard" };
		static const uint8_t ic[2] = { IC_UP, IC_UNDO };
		if (!cps_job()->going && !cps_job()->ask)
			ui_buttons(M_WRITE, w, ic, 2, 0);
	}
	if (n->r.id)
		snprintf(b, sizeof(b), "DMR ID %lu", (unsigned long)n->r.id);
	else
		snprintf(b, sizeof(b), "No DMR ID");
	snprintf(v[0], sizeof(v[0]), "%d", n->r.channels);
	snprintf(v[1], sizeof(v[1]), "%d", n->r.zones);
	snprintf(v[2], sizeof(v[2]), "%d", n->r.contacts);
	snprintf(v[3], sizeof(v[3]), "%d", n->r.lists);
	ui_card();
	ui_row(M_RADIO, 0, &(row_t){ .icon = IC_HANDHELD, .label = n->r.name[0] ? n->r.name : "No name", .sub = b, .flags = R_NEXT });
	ui_row(M_CHANS, 0, &(row_t){ .icon = IC_RADIO, .label = "Channels", .value = v[0], .flags = R_NEXT });
	ui_row(M_ZONES, 0, &(row_t){ .icon = IC_LAYERS, .label = "Zones", .value = v[1], .flags = R_NEXT });
	ui_row(M_PEOPLE, 0, &(row_t){ .icon = IC_STATIONS, .label = "Contacts", .value = v[2], .flags = R_NEXT });
	ui_row(M_GROUPS, 0, &(row_t){ .icon = IC_MESSAGE, .label = "RX groups", .value = v[3], .flags = R_NEXT });
	ui_card_end();
	when_within(t, sizeof(t), n->utc);
	if (n->file)
		snprintf(b, sizeof(b), "It was opened from a file.");
	else if (n->live)
		snprintf(b, sizeof(b), "The radio's own%s%s. It is looked at again every ten minutes, and backed up when it has changed.", t[0] ? ", read " : "", t);
	else
		snprintf(b, sizeof(b), "The radio's as it was last read%s%s. It can be changed here now, and written when the radio is back on the cable.", t[0] ? ", " : "", t);
	ui_note(b);
	snprintf(v[0], sizeof(v[0]), "%d", cb_count());
	ui_card();
	ui_row(M_BACKUPS, 0, &(row_t){ .icon = IC_HISTORY, .label = "Backups", .value = v[0], .flags = R_NEXT });
	ui_row(M_SAVE, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Save as a file", .sub = "For an editor on a computer", .flags = 0 });
	ui_row(M_FILE, 0, &(row_t){ .icon = IC_CARD, .label = "Open a file", .sub = "One of those, from inbox/", .flags = R_NEXT });
	ui_card_end();
}
static void write_yes(void *c)
{
	const char *why = cps_write(c != NULL);
	if (why)
		ui_toast("%s", why);
}
static void discard_yes(void *c) { (void)c; cps_discard(); }
static void file_picked(const char *name) { cps_from_file(name); ui_pop_to(&main_); }
static void file_yes(void *c)
{
	(void)c;
	dm_files_pick("Which file?", "A .bin file of a DM-32UV's codeplug, as the Codeplug Editor and RadioFoundry's tools save it. It is shown here as changes, and nothing is written yet.", ".bin", 4u << 20, file_picked);
}
static void main_foot(scr_t *s, int y)
{
	(void)s;
	if (cps_job()->going)
		ui_button(M_STOP, 0, UI_SIDE, y + 12, UI_W, 72, IC_STOP, "Stop", B_WARN, false);
	else
		ui_button(M_READ, 0, UI_SIDE, y + 12, UI_W, 72, IC_REFRESH, "Read it from the radio", B_PLAIN, cps_can() != NULL);
}
static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	char b[200], e[120];
	const char *why = NULL;
	switch (id) {
	case M_RADIO: ui_push(&radio_); break;
	case M_CHANS: ui_push(&chans); break;
	case M_ZONES: ui_push(&zones); break;
	case M_PEOPLE: ui_push(&people); break;
	case M_GROUPS: ui_push(&groups); break;
	case M_BACKUPS: ui_push(&backups); break;
	case M_WRITE:
		why = cps_can();
		if (why)
			break;
		list_edits(e, sizeof(e), &cps_now()->d);
		snprintf(b, sizeof(b), "Write this to the radio: %s? What it has now is read and kept here first.", e);
		ui_confirm(b, "Write to the radio", false, write_yes, NULL);
		break;
	case M_DISCARD: ui_confirm("Discard your changes?", "Discard them", true, discard_yes, NULL); break;
	case M_ANYWAY: cps_said(); write_yes((void *)1); break;
	case M_LEAVE: cps_said(); break;
	case M_STOP: cps_stop(); break;
	case M_READ: why = cps_read(); break;
	case M_SAVE: cps_to_file(0); break;
	case M_FILE:
		if (cps_now()->d.all)
			ui_confirm("Your changes go when a file is opened. Open one all the same?", "Open one", true, file_yes, NULL);
		else
			file_yes(NULL);
		break;
	default: break;
	}
	if (why)
		ui_toast("%s", why);
}
static void main_show(scr_t *s)
{
	(void)s;
	dm32_watch(DMW_NONE);
	cps_open();
}
static void plain_show(scr_t *s) { (void)s; dm32_watch(DMW_NONE); }

// ---- The radio's name and DMR ID ---------------------------------------------------------------------------------------------------
static void radio_name(const char *t, void *c)
{
	(void)c;
	char n[CP_NAME + 1];
	uint8_t *img = cps_edit();
	if (img && a_name(n, t, 8)) {
		cp_radio_put(img, n, cps_now()->r.id);
		cps_edited();
	}
}
static void radio_id(int32_t v, void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	char n[9];
	snprintf(n, sizeof(n), "%s", cps_now()->r.name);
	if (img) {
		cp_radio_put(img, n, (uint32_t)v);
		cps_edited();
	}
}
static void radio_draw(scr_t *s)
{
	(void)s;
	const cps_now_t *n = cps_now();
	char b[16] = "None";
	if (!n->there) {
		none_here();
		return;
	}
	if (n->r.id)
		snprintf(b, sizeof(b), "%lu", (unsigned long)n->r.id);
	ui_card();
	ui_row(1, 0, &(row_t){ .icon = IC_HANDHELD, .label = "Name", .value = n->r.name[0] ? n->r.name : "None", .flags = R_NEXT });
	ui_row(2, 0, &(row_t){ .icon = IC_LIST, .label = "DMR ID", .value = b, .flags = R_NEXT });
	ui_card_end();
	ui_note("The name is what the radio shows when it is switched on: eight letters. Its callsign for APRS is elsewhere, in its Tools > APRS.");
}
static void radio_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	const cps_now_t *n = cps_now();
	if (!n->there)
		return;
	if (id == 1)
		ui_edit_text("The radio's name", "Eight letters at most", n->r.name, 8, ED_TEXT, "OK", radio_name, NULL);
	else if (id == 2)
		ui_edit_num("DMR ID", (int32_t)n->r.id, 0, (int32_t)CP_TOP_ID, 1, 0, "", radio_id, NULL);
}

// ---- Channels ---------------------------------------------------------------------------------------------------------------------------
static EXT_BSS int16_t list[CP_CHANNELS];	// the numbers there are, of whichever list is up
static int nlist;
static char want[20];			// ... with that in the name
static bool has_want(const char *name)
{
	const size_t k = strlen(want);
	for (; *name; name++)
		if (!strncasecmp(name, want, k))
			return true;
	return !k;
}
static void find_done(const char *t, void *c) { (void)c; snprintf(want, sizeof(want), "%s", t); ui_top()->scroll = 0; ui_dirty(); }
static void find(void) { ui_edit_text("Find", "A part of the name", want, 16, ED_PLAIN, "Find", find_done, NULL); }
static bool found_head(int n)		// over a list that is only what was looked for
{
	char b[64];
	if (!want[0])
		return n > 0;
	snprintf(b, sizeof(b), "%d with \"%s\" in %s", n, want, n == 1 ? "its name" : "their names");
	ui_head(b);
	static const char *const w[1] = { "Show all" };
	static const uint8_t ic[1] = { IC_CLOSE };
	ui_buttons(990, w, ic, 1, -1);
	return n > 0;
}
static bool found_tap(int id)
{
	if (id == 990) {
		want[0] = 0;
		ui_dirty();
	}
	return id == 990;
}

static int ch_n;			// the one whose page is up; 0: a new one, that isn't there yet
static cp_chan_t ch;
static void chan_sub(char *b, size_t n, const cp_chan_t *c)
{
	char f[16], o[32], t[8];
	mhz(f, sizeof(f), c->rx);
	shift(o, sizeof(o), c);
	cp_tone_text(t, sizeof(t), c->tx_tone);
	if (c->rx_only)
		snprintf(o, sizeof(o), "receive only");
	if (c->dmr)
		snprintf(b, n, "%s%s%s, DMR, color %u, slot %u", f, o[0] ? " " : "", o, c->cc, c->ts);
	else
		snprintf(b, n, "%s%s%s, FM%s%s%s", f, o[0] ? " " : "", o, c->wide ? "" : " narrow", t[0] ? ", " : "", t);
}
static void chan_open(int n)
{
	ch_n = n;
	if (!n)
		cp_chan_new(&ch);
	else if (!cps_img() || !cp_chan(cps_img(), n, &ch))
		return;
	chan.title = n ? "Channel" : "New channel";
	ui_push(&chan);
}
static void chans_draw(scr_t *s)
{
	(void)s;
	const uint8_t *img = cps_img();
	cp_chan_t c;
	char b[80], v[8];
	if (!img) {
		none_here();
		return;
	}
	nlist = 0;
	for (int n = 1; n <= CP_CHANNELS; n++)
		if (cp_chan(img, n, &c) && has_want(c.name))
			list[nlist++] = (int16_t)n;
	if (!found_head(nlist)) {
		if (!want[0])
			ui_para("There is no channel in it yet.");
		return;
	}
	ui_card();
	for (int i = 0; i < nlist; i++) {
		if (!ui_visible(ui_y(), 108)) {
			ui_row(1, list[i], &(row_t){ .label = "", .sub = " " });
			continue;
		}
		if (!cp_chan(img, list[i], &c))
			continue;
		chan_sub(b, sizeof(b), &c);
		snprintf(v, sizeof(v), "%d", list[i]);
		ui_row(1, list[i], &(row_t){ .label = c.name[0] ? c.name : "No name", .sub = b, .value = v, .flags = R_NEXT });
	}
	ui_card_end();
}
static void chans_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (found_tap(id))
		return;
	if (id == 1)
		chan_open(arg);
	else if (id == UI_ACT0 && cps_img())
		chan_open(0);
	else if (id == UI_ACT1)
		find();
}

enum { C_NAME = 1, C_RX, C_TX, C_MODE, C_POWER, C_TXTONE, C_RXTONE, C_WIDE, C_BURST, C_CC, C_TS, C_WHO, C_GROUP, C_DMO, C_TOT, C_RXONLY, C_SKIP, C_VOX, C_DEL };
static void chan_put(void)		// it is another now: into the codeplug, if the radio can have it so
{
	uint8_t *img = cps_edit();
	if (img && !cp_chan_wrong(&ch)) {
		if (!ch_n) {
			ch_n = cp_chan_free(img);
			if (!ch_n) {
				ui_toast("The codeplug is full: 1024 channels");
				return;
			}
			chan.title = "Channel";
			ui_toast("It is channel %d", ch_n);
		}
		cp_chan_put(img, ch_n, &ch);
		cps_edited();
	}
	ui_dirty();
}
static void tone_text(char *b, size_t n, uint16_t w)
{
	cp_tone_text(b, n, w);
	if (!b[0])
		snprintf(b, n, "None");
}
static void chan_draw(scr_t *s)
{
	(void)s;
	char b[64], f[16], o[32], t[8], u[8], w[16];
	const uint8_t *img = cps_img();
	if (!img) {
		none_here();
		return;
	}
	const char *why = cp_chan_wrong(&ch);
	static uint32_t seen;
	if (stale(&seen) && ch_n && !why && !cp_chan(img, ch_n, &ch)) {
		ui_para("There is no such channel any more.");
		return;
	}
	if (why)
		dm_notice(ch_n ? IC_WARN : IC_INFO, ch_n ? "It can't be like that" : "Not there yet", ch.rx || ch_n ? why : "Give it a name, and a frequency to receive on", ch_n > 0);
	ui_card();
	ui_row(C_NAME, 0, &(row_t){ .icon = IC_EDIT, .label = "Name", .value = ch.name[0] ? ch.name : "None yet", .flags = R_NEXT });
	mhz(f, sizeof(f), ch.rx);
	ui_row(C_RX, 0, &(row_t){ .icon = IC_DOWN, .label = "Receives", .value = ch.rx ? f : "Not set", .flags = R_NEXT });
	mhz(o, sizeof(o), ch.tx);
	shift(b, sizeof(b), &ch);
	ui_row(C_TX, 0, &(row_t){ .icon = IC_UP, .label = "Sends", .value = ch.rx_only ? "Never" : !ch.rx ? "The same" : o, .sub = ch.rx_only || !ch.rx || !b[0] || b[0] == 's' ? NULL : b,
				  .flags = (uint16_t)(ch.rx_only || !ch.rx ? R_OFF : R_NEXT) });
	ui_row(C_RXONLY, 0, &(row_t){ .icon = IC_LOCK, .label = "Receive only", .flags = (uint16_t)(R_SWITCH | (ch.rx_only ? R_ON : 0)) });
	ui_card_end();
	if (ch.tx && !ch.rx_only && !cp_ham(ch.tx))
		ui_note("It sends outside the 2 m and 70 cm amateur bands.");
	ui_card();
	ui_row(C_MODE, 0, &(row_t){ .icon = IC_RADIO, .label = "Mode", .value = ch.dmr ? "DMR" : "FM", .flags = R_NEXT });
	ui_row(C_POWER, 0, &(row_t){ .icon = IC_BOLT, .label = "Power", .value = ch.power < 0 ? "The radio's own" : watts[ch.power], .flags = R_NEXT });
	if (ch.dmr) {
		cp_contact_t p;
		cp_list_t g;
		snprintf(b, sizeof(b), "%u", ch.cc);
		snprintf(w, sizeof(w), "%u", ch.ts);
		ui_row(C_CC, 0, &(row_t){ .icon = IC_LIST, .label = "Color code", .value = b, .flags = R_NEXT });
		ui_row(C_TS, 0, &(row_t){ .icon = IC_CLOCK, .label = "Timeslot", .value = w, .flags = R_NEXT });
		ui_row(C_WHO, 0, &(row_t){ .icon = IC_STATIONS, .label = "Contact", .value = !ch.contact ? "None" : cp_contact(img, ch.contact, &p) ? p.name : "Gone", .flags = R_NEXT });
		ui_row(C_GROUP, 0, &(row_t){ .icon = IC_MESSAGE, .label = "RX group", .value = !ch.list ? "None" : cp_list(img, ch.list, &g) ? g.name : "Gone", .flags = R_NEXT });
		ui_row(C_DMO, 0, &(row_t){ .icon = IC_ROUTE, .label = "Direct mode", .sub = "Around the repeater", .flags = (uint16_t)(R_SWITCH | (ch.dmo ? R_ON : 0)) });
	} else {
		tone_text(t, sizeof(t), ch.tx_tone);
		tone_text(u, sizeof(u), ch.rx_tone);
		ui_row(C_TXTONE, 0, &(row_t){ .icon = IC_VOLUME, .label = "Tone sent", .value = t, .flags = R_NEXT });
		ui_row(C_RXTONE, 0, &(row_t){ .icon = IC_LOCK, .label = "Tone needed", .value = u, .flags = R_NEXT });
		ui_row(C_WIDE, 0, &(row_t){ .icon = IC_WAVES, .label = "Bandwidth", .value = ch.wide ? "25 kHz" : "12.5 kHz", .flags = R_NEXT });
		ui_row(C_BURST, 0, &(row_t){ .icon = IC_BELL, .label = "1750 Hz burst", .sub = "Each time it is keyed", .flags = (uint16_t)(R_SWITCH | (ch.burst ? R_ON : 0)) });
	}
	ui_card_end();
	ui_card();
	if (ch.tot)
		dm_dur_text(b, sizeof(b), ch.tot);
	if (ch.tot % 60 && ch.tot > 60)
		snprintf(b, sizeof(b), "%u:%02u min", ch.tot / 60, ch.tot % 60);
	ui_row(C_TOT, 0, &(row_t){ .icon = IC_HISTORY, .label = "Time-out", .value = ch.tot ? b : "None", .flags = R_NEXT });
	ui_row(C_SKIP, 0, &(row_t){ .icon = IC_NEXT, .label = "Skip in scans", .flags = (uint16_t)(R_SWITCH | (ch.skip ? R_ON : 0)) });
	ui_row(C_VOX, 0, &(row_t){ .icon = IC_MIC, .label = "VOX", .sub = "Your voice keys it", .flags = (uint16_t)(R_SWITCH | (ch.vox ? R_ON : 0)) });
	ui_card_end();
	if (ch_n) {
		static const char *const d[1] = { "Delete it" };
		static const uint8_t ic[1] = { IC_TRASH };
		ui_buttons(C_DEL, d, ic, 1, -1);
	}
}
static void ch_name(const char *t, void *c)
{
	(void)c;
	char n[CP_NAME + 1];
	if (a_name(n, t, CP_NAME)) {
		snprintf(ch.name, sizeof(ch.name), "%s", n);
		chan_put();
	}
}
static void ch_rx(int32_t v, void *c)
{
	(void)c;
	const int32_t off = ch.rx ? (int32_t)(ch.tx - ch.rx) : 0;	// (what it sends on goes with it)
	ch.rx = (uint32_t)v * 10u;
	ch.tx = (uint32_t)((int32_t)ch.rx + off);
	chan_put();
}
static void ch_tx(int32_t v, void *c) { (void)c; ch.tx = (uint32_t)v * 10u; chan_put(); }
static const int32_t offs[] = { 0, -600000, 600000, -5000000, 5000000 };
static int asked;			// which row a menu is for
static void ch_pick(int i, void *c)
{
	(void)c;
	switch (asked) {
	case C_TX:
		if (i == 5) {
			ui_edit_num("Sends on", (int32_t)(ch.tx / 10u), 6500000, 74000000, 1, 5, "MHz", ch_tx, NULL);
			return;
		}
		ch.tx = (uint32_t)((int32_t)ch.rx + offs[i]);
		break;
	case C_MODE: ch.dmr = i == 1; break;
	case C_POWER: ch.power = (int8_t)(i - 1); break;
	case C_WIDE: ch.wide = i == 1; break;
	case C_CC: ch.cc = (uint8_t)i; break;
	case C_TS: ch.ts = (uint8_t)(i + 1); break;
	case C_TOT: ch.tot = (uint16_t)(i * 30); break;
	default: break;
	}
	chan_put();
}
static void tone_open(bool sent);
static void pick_open(int what);
enum { PK_CONTACT, PK_GROUP, PK_CHANNELS, PK_MEMBERS };
static void del_chan(void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	if (img && ch_n) {
		cp_chan_delete(img, ch_n);
		cps_edited();
	}
	ui_pop();
}
static void chan_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	static char lab[17][20];
	mitem_t it[17];
	memset(it, 0, sizeof(it));
	asked = id;
	if (!cps_img())
		return;
	switch (id) {
	case C_NAME: ui_edit_text("Its name", "Sixteen letters at most", ch.name, CP_NAME, ED_TEXT, "OK", ch_name, NULL); break;
	case C_RX: ui_edit_num("Receives on", (int32_t)((ch.rx ? ch.rx : 144000000u) / 10u), 6500000, 74000000, 1, 5, "MHz", ch_rx, NULL); break;
	case C_TX: {
		static const char *const l[6] = { "The same", T_MINUS "0.6 MHz", "+0.6 MHz", T_MINUS "5 MHz", "+5 MHz", "Another frequency" };
		bool any = false;
		for (int i = 0; i < 6; i++) {
			snprintf(lab[i], sizeof(lab[0]), "%s", l[i]);
			const bool on = i < 5 && (int32_t)(ch.tx - ch.rx) == offs[i];
			any |= on;
			it[i] = (mitem_t){ i == 5 ? IC_EDIT : IC_NONE, lab[i], i == 1 || i == 2 ? "2 m repeaters" : i == 3 || i == 4 ? "70 cm repeaters" : NULL, (uint8_t)(on || (i == 5 && !any) ? MI_ON : 0) };
		}
		ui_menu("Sends on", NULL, it, 6, ch_pick, NULL);
		break;
	}
	case C_RXONLY: ch.rx_only = !ch.rx_only; chan_put(); break;
	case C_MODE:
		it[0] = (mitem_t){ IC_RADIO, "FM", NULL, ch.dmr ? 0 : MI_ON };
		it[1] = (mitem_t){ IC_MESSAGE, "DMR", NULL, ch.dmr ? MI_ON : 0 };
		ui_menu("Mode", NULL, it, 2, ch_pick, NULL);
		break;
	case C_POWER:
		it[0] = (mitem_t){ IC_HANDHELD, "The radio's own setting", NULL, ch.power < 0 ? MI_ON : 0 };
		for (int i = 0; i < CP_POWERS; i++)
			it[i + 1] = (mitem_t){ IC_BOLT, watts[i], i == CP_POWERS - 1 ? "8 W on 70 cm, 9 W on 2 m" : NULL, ch.power == i ? MI_ON : 0 };
		ui_menu("Power", NULL, it, CP_POWERS + 1, ch_pick, NULL);
		break;
	case C_TXTONE: tone_open(true); break;
	case C_RXTONE: tone_open(false); break;
	case C_WIDE:
		it[0] = (mitem_t){ IC_WAVES, "12.5 kHz", "Narrow", ch.wide ? 0 : MI_ON };
		it[1] = (mitem_t){ IC_WAVES, "25 kHz", "Wide", ch.wide ? MI_ON : 0 };
		ui_menu("Bandwidth", NULL, it, 2, ch_pick, NULL);
		break;
	case C_BURST: ch.burst = !ch.burst; chan_put(); break;
	case C_CC:
		for (int i = 0; i < 16; i++) {
			snprintf(lab[i], sizeof(lab[0]), "%d", i);
			it[i] = (mitem_t){ IC_NONE, lab[i], NULL, ch.cc == i ? MI_ON : 0 };
		}
		ui_menu("Color code", NULL, it, 16, ch_pick, NULL);
		break;
	case C_TS:
		it[0] = (mitem_t){ IC_NONE, "1", NULL, ch.ts == 1 ? MI_ON : 0 };
		it[1] = (mitem_t){ IC_NONE, "2", NULL, ch.ts == 2 ? MI_ON : 0 };
		ui_menu("Timeslot", NULL, it, 2, ch_pick, NULL);
		break;
	case C_WHO: pick_open(PK_CONTACT); break;
	case C_GROUP: pick_open(PK_GROUP); break;
	case C_DMO: ch.dmo = !ch.dmo; chan_put(); break;
	case C_TOT:
		for (int i = 0; i <= 10; i++) {
			if (!i)
				snprintf(lab[i], sizeof(lab[0]), "None");
			else if (i == 1)
				snprintf(lab[i], sizeof(lab[0]), "30 s");
			else
				snprintf(lab[i], sizeof(lab[0]), i % 2 ? "%d min 30 s" : "%d min", i / 2);
			it[i] = (mitem_t){ IC_NONE, lab[i], NULL, ch.tot == i * 30 ? MI_ON : 0 };
		}
		ui_menu("It stops sending after", NULL, it, 11, ch_pick, NULL);
		break;
	case C_SKIP: ch.skip = !ch.skip; chan_put(); break;
	case C_VOX: ch.vox = !ch.vox; chan_put(); break;
	case C_DEL: ui_confirm("Delete this channel? It goes from its zones too.", "Delete it", true, del_chan, NULL); break;
	default: break;
	}
}

// ---- A tone: all there are ----------------------------------------------------------------------------------------------------------------
static bool tone_sent;
static void tone_open(bool sent)
{
	tone_sent = sent;
	tones.title = sent ? "Tone sent" : "Tone needed";
	ui_push(&tones);
}
static uint16_t tone_at(int i)
{
	char t[8];
	uint16_t w = CP_NO_TONE;
	if (i >= 1 && i <= cp_nctcss)
		snprintf(t, sizeof(t), "%u.%u", cp_ctcss[i - 1] / 10u, cp_ctcss[i - 1] % 10u);
	else if (i > cp_nctcss)
		snprintf(t, sizeof(t), "D%03u%c", cp_dcs[(i - 1 - cp_nctcss) % cp_ndcs] % 1000u, i - 1 - cp_nctcss < cp_ndcs ? 'N' : 'I');
	else
		t[0] = 0;
	(void)cp_tone_word(t, &w);
	return w;
}
static void tones_draw(scr_t *s)
{
	(void)s;
	const uint16_t now = tone_sent ? ch.tx_tone : ch.rx_tone;
	char t[8];
	ui_note(tone_sent ? "Sent under your voice, as many repeaters want it." : "The radio stays quiet for anybody who doesn't send this.");
	ui_card();
	for (int i = 0; i < 1 + cp_nctcss + 2 * cp_ndcs; i++) {
		if (i == 1 || i == 1 + cp_nctcss || i == 1 + cp_nctcss + cp_ndcs) {
			ui_card_end();
			ui_head(i == 1 ? "CTCSS, Hz" : i == 1 + cp_nctcss ? "DCS" : "DCS, inverted");
			ui_card();
		}
		if (!ui_visible(ui_y(), 88)) {
			ui_row(1, i, &(row_t){ .label = "" });
			continue;
		}
		const uint16_t w = tone_at(i);
		tone_text(t, sizeof(t), w);
		ui_row(1, i, &(row_t){ .label = t, .flags = (uint16_t)(w == now ? R_CHECK : 0) });
	}
	ui_card_end();
}
static void tones_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id != 1)
		return;
	*(tone_sent ? &ch.tx_tone : &ch.rx_tone) = tone_at(arg);
	ui_pop();
	chan_put();
}

// ---- Zones ------------------------------------------------------------------------------------------------------------------------------------
static int z_n = -1;			// the one whose page is up; -1: a new one
static cp_zone_t zn;
static void zone_open(int slot)
{
	z_n = slot;
	memset(&zn, 0, sizeof(zn));
	if (slot >= 0 && (!cps_img() || !cp_zone(cps_img(), slot, &zn)))
		return;
	zone_.title = slot >= 0 ? "Zone" : "New zone";
	ui_push(&zone_);
}
static void zones_draw(scr_t *s)
{
	(void)s;
	static cp_zone_t z;
	const uint8_t *img = cps_img();
	char b[40];
	if (!img) {
		none_here();
		return;
	}
	if (!cps_now()->r.zones) {
		ui_para("There is no zone in it yet. The radio shows channels a zone at a time: a channel in none of them is in All channels only.");
		return;
	}
	ui_card();
	for (int i = 0; i < CP_ZONES; i++) {
		if (!cp_zone(img, i, &z))
			continue;
		snprintf(b, sizeof(b), "%d %s", z.n, plural(z.n, "channel", "channels"));
		ui_row(1, i, &(row_t){ .icon = IC_LAYERS, .label = z.name, .sub = b, .flags = R_NEXT });
	}
	ui_card_end();
	ui_note("In the order in which the radio goes through them.");
}
static void zones_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == 1)
		zone_open(arg);
	else if (id == UI_ACT0 && cps_img())
		zone_open(-1);
}
enum { Z_NAME = 1, Z_PLACE, Z_CHAN, Z_ADD, Z_DEL };
static void zone_put(void)
{
	uint8_t *img = cps_edit();
	if (img && zn.name[0]) {
		if (z_n < 0) {
			z_n = cp_zone_free(img);
			if (z_n < 0) {
				ui_toast("The codeplug is full: 68 zones");
				return;
			}
			zone_.title = "Zone";
		}
		cp_zone_put(img, z_n, &zn);
		cps_edited();
	}
	ui_dirty();
}
static void zone_place(int *at, int *of)	// which of them it is, from 1
{
	static cp_zone_t z;
	*at = *of = 0;
	for (int i = 0; i < CP_ZONES; i++)
		if (cp_zone(cps_img(), i, &z)) {
			++*of;
			if (i == z_n)
				*at = *of;
		}
}
static void zone_draw(scr_t *s)
{
	(void)s;
	const uint8_t *img = cps_img();
	char b[80], v[8];
	int at, of;
	cp_chan_t c;
	if (!img) {
		none_here();
		return;
	}
	static uint32_t seen;
	if (stale(&seen) && z_n >= 0 && !cp_zone(img, z_n, &zn)) {
		ui_para("There is no such zone any more.");
		return;
	}
	zone_place(&at, &of);
	ui_card();
	ui_row(Z_NAME, 0, &(row_t){ .icon = IC_EDIT, .label = "Name", .value = zn.name[0] ? zn.name : "None yet", .flags = R_NEXT });
	if (z_n >= 0 && of > 1) {
		snprintf(b, sizeof(b), "%d of %d", at, of);
		ui_row(Z_PLACE, 0, &(row_t){ .icon = IC_LAYERS, .label = "Its place", .value = b, .flags = R_NEXT });
	}
	ui_card_end();
	if (z_n < 0) {
		ui_note("Give it a name first.");
		return;
	}
	ui_head("Its channels, in order");
	if (zn.n)
		ui_card();
	for (int i = 0; i < zn.n; i++) {
		const bool there = cp_chan(img, zn.ch[i], &c);
		chan_sub(b, sizeof(b), &c);
		snprintf(v, sizeof(v), "%u", zn.ch[i]);
		ui_row(Z_CHAN, i, &(row_t){ .label = there ? c.name : "It isn't there", .sub = there ? b : " ", .value = v, .flags = R_NEXT });
	}
	if (zn.n)
		ui_card_end();
	else
		ui_note("None yet.");
	static const char *const w[2] = { "Channels", "Delete it" };
	static const uint8_t ic[2] = { IC_ADD, IC_TRASH };
	ui_buttons(Z_ADD, w, ic, 2, 0);
}
static void z_name(const char *t, void *c)
{
	(void)c;
	char n[CP_NAME + 1];
	if (a_name(n, t, CP_NAME)) {
		snprintf(zn.name, sizeof(zn.name), "%s", n);
		zone_put();
	}
}
static int z_at;
static void z_chan(int i, void *c)
{
	(void)c;
	if (z_at >= zn.n)
		return;
	const uint16_t was = zn.ch[z_at];
	if (i == 0) {
		chan_open(was);
	} else if (i == 1 && z_at) {
		zn.ch[z_at] = zn.ch[z_at - 1];
		zn.ch[z_at - 1] = was;
	} else if (i == 2 && z_at + 1 < zn.n) {
		zn.ch[z_at] = zn.ch[z_at + 1];
		zn.ch[z_at + 1] = was;
	} else if (i == 3) {
		memmove(&zn.ch[z_at], &zn.ch[z_at + 1], sizeof(zn.ch[0]) * (size_t)(zn.n - z_at - 1));
		zn.n--;
	}
	if (i)
		zone_put();
}
static void z_move(int i, void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	if (img) {
		z_n = cp_zone_move(img, z_n, i ? 1 : -1);
		cps_edited();
	}
}
static void del_zone(void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	if (img && z_n >= 0) {
		cp_zone_delete(img, z_n);
		cps_edited();
	}
	ui_pop();
}
static void zone_tap(scr_t *s, int id, int arg)
{
	(void)s;
	int at, of;
	if (!cps_img())
		return;
	switch (id) {
	case Z_NAME: ui_edit_text("Its name", "Sixteen letters at most", zn.name, CP_NAME, ED_TEXT, "OK", z_name, NULL); break;
	case Z_PLACE: {
		zone_place(&at, &of);
		const mitem_t it[2] = { { IC_UP, "Earlier", NULL, at > 1 ? 0 : MI_OFF }, { IC_DOWN, "Later", NULL, at < of ? 0 : MI_OFF } };
		ui_menu("Its place among the zones", NULL, it, 2, z_move, NULL);
		break;
	}
	case Z_CHAN: {
		static char name[CP_NAME + 1];
		cp_chan_t c;
		z_at = arg;
		const bool there = cp_chan(cps_img(), zn.ch[arg], &c);
		snprintf(name, sizeof(name), "%s", there ? c.name : "It isn't there");
		const mitem_t it[4] = { { IC_RADIO, "Open the channel", NULL, there ? 0 : MI_OFF }, { IC_UP, "Up", NULL, arg ? 0 : MI_OFF }, { IC_DOWN, "Down", NULL, arg + 1 < zn.n ? 0 : MI_OFF },
					{ IC_CLOSE, "Take it out", "The channel itself stays", MI_WARN } };
		ui_menu(name, NULL, it, 4, z_chan, NULL);
		break;
	}
	case Z_ADD: pick_open(PK_CHANNELS); break;
	case Z_ADD + 1: ui_confirm("Delete this zone? Its channels stay.", "Delete it", true, del_zone, NULL); break;
	default: break;
	}
}

// ---- Contacts ----------------------------------------------------------------------------------------------------------------------------------
static int p_n;				// the one whose page is up; 0: a new one
static cp_contact_t pn;
static void person_sub(char *b, size_t n, const cp_contact_t *c)
{
	if (c->type == CPC_ALL)
		snprintf(b, n, "Everybody");
	else
		snprintf(b, n, "%s %lu%s", c->type == CPC_GROUP ? "Talkgroup" : "DMR ID", (unsigned long)c->id, !c->ts ? "" : c->ts == 1 ? ", slot 1" : ", slot 2");
}
static int person_icon(const cp_contact_t *c) { return c->type == CPC_GROUP ? IC_STATIONS : c->type == CPC_PRIVATE ? IC_HANDHELD : IC_WORLD; }
static void person_open(int n)
{
	p_n = n;
	memset(&pn, 0, sizeof(pn));
	if (n && (!cps_img() || !cp_contact(cps_img(), n, &pn)))
		return;
	person.title = n ? "Contact" : "New contact";
	ui_push(&person);
}
static void people_draw(scr_t *s)
{
	(void)s;
	const uint8_t *img = cps_img();
	cp_contact_t c;
	char b[40];
	if (!img) {
		none_here();
		return;
	}
	nlist = 0;
	for (int n = 1; n <= CP_CONTACTS; n++)
		if (cp_contact(img, n, &c) && has_want(c.name))
			list[nlist++] = (int16_t)n;
	if (!found_head(nlist)) {
		if (!want[0])
			ui_para("There is no contact in it yet: a talkgroup or somebody's DMR ID, for DMR channels.");
		return;
	}
	ui_card();
	for (int i = 0; i < nlist; i++) {
		if (!ui_visible(ui_y(), 108)) {
			ui_row(1, list[i], &(row_t){ .label = "", .sub = " " });
			continue;
		}
		if (!cp_contact(img, list[i], &c))
			continue;
		person_sub(b, sizeof(b), &c);
		ui_row(1, list[i], &(row_t){ .icon = (uint8_t)person_icon(&c), .label = c.name[0] ? c.name : "No name", .sub = b, .flags = R_NEXT });
	}
	ui_card_end();
}
static void people_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (found_tap(id))
		return;
	if (id == 1)
		person_open(arg);
	else if (id == UI_ACT0 && cps_img())
		person_open(0);
	else if (id == UI_ACT1)
		find();
}
static bool person_ok(void) { return pn.name[0] && (pn.type == CPC_ALL || pn.id); }
static void person_put(void)
{
	uint8_t *img = cps_edit();
	if (img && person_ok()) {
		if (!p_n) {
			p_n = cp_contact_free(img);
			if (!p_n) {
				ui_toast("The codeplug is full: 1024 contacts");
				return;
			}
			person.title = "Contact";
		}
		cp_contact_put(img, p_n, &pn);
		cps_edited();
	}
	ui_dirty();
}
static void person_draw(scr_t *s)
{
	(void)s;
	static const char *const kind[CPC_N] = { "A talkgroup", "One person", "Everybody" };
	char b[16];
	if (!cps_img()) {
		none_here();
		return;
	}
	static uint32_t seen;
	if (stale(&seen) && p_n && person_ok() && !cp_contact(cps_img(), p_n, &pn)) {
		ui_para("There is no such contact any more.");
		return;
	}
	if (!person_ok())
		dm_notice(p_n ? IC_WARN : IC_INFO, p_n ? "It can't be like that" : "Not there yet", "It needs a name and a number", p_n > 0);
	snprintf(b, sizeof(b), "%lu", (unsigned long)pn.id);
	ui_card();
	ui_row(1, 0, &(row_t){ .icon = IC_EDIT, .label = "Name", .value = pn.name[0] ? pn.name : "None yet", .flags = R_NEXT });
	ui_row(2, 0, &(row_t){ .icon = (uint8_t)person_icon(&pn), .label = "It is", .value = kind[pn.type < CPC_N ? pn.type : 0], .flags = R_NEXT });
	if (pn.type != CPC_ALL)
		ui_row(3, 0, &(row_t){ .icon = IC_LIST, .label = pn.type == CPC_GROUP ? "Talkgroup" : "DMR ID", .value = pn.id ? b : "Not set", .flags = R_NEXT });
	ui_row(4, 0, &(row_t){ .icon = IC_CLOCK, .label = "Timeslot", .value = !pn.ts ? "The channel's" : pn.ts == 1 ? "1" : "2", .flags = R_NEXT });
	ui_card_end();
	if (p_n) {
		static const char *const d[1] = { "Delete it" };
		static const uint8_t ic[1] = { IC_TRASH };
		ui_buttons(5, d, ic, 1, -1);
	}
}
static void pn_name(const char *t, void *c)
{
	(void)c;
	char n[CP_NAME + 1];
	if (a_name(n, t, CP_NAME)) {
		snprintf(pn.name, sizeof(pn.name), "%s", n);
		person_put();
	}
}
static void pn_id(int32_t v, void *c) { (void)c; pn.id = (uint32_t)v; person_put(); }
static void pn_pick(int i, void *c)
{
	(void)c;
	if (asked == 2)
		pn.type = (uint8_t)i;
	else
		pn.ts = (uint8_t)i;
	if (pn.type != CPC_ALL && pn.id == CP_ALL_CALL)
		pn.id = 0;
	person_put();
}
static void del_person(void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	if (img && p_n) {
		cp_contact_delete(img, p_n);
		cps_edited();
	}
	ui_pop();
}
static void person_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	asked = id;
	if (!cps_img())
		return;
	if (id == 1) {
		ui_edit_text("Its name", "Sixteen letters at most", pn.name, CP_NAME, ED_TEXT, "OK", pn_name, NULL);
	} else if (id == 2) {
		const mitem_t it[3] = { { IC_STATIONS, "A talkgroup", NULL, pn.type == CPC_GROUP ? MI_ON : 0 }, { IC_HANDHELD, "One person", "By their DMR ID", pn.type == CPC_PRIVATE ? MI_ON : 0 },
					{ IC_WORLD, "Everybody", "An all call", pn.type == CPC_ALL ? MI_ON : 0 } };
		ui_menu("It is", NULL, it, 3, pn_pick, NULL);
	} else if (id == 3) {
		ui_edit_num(pn.type == CPC_GROUP ? "Talkgroup" : "DMR ID", (int32_t)(pn.id ? pn.id : 1), 1, (int32_t)CP_TOP_ID, 1, 0, "", pn_id, NULL);
	} else if (id == 4) {
		const mitem_t it[3] = { { IC_NONE, "The channel's", NULL, !pn.ts ? MI_ON : 0 }, { IC_NONE, "1", NULL, pn.ts == 1 ? MI_ON : 0 }, { IC_NONE, "2", NULL, pn.ts == 2 ? MI_ON : 0 } };
		ui_menu("Timeslot", NULL, it, 3, pn_pick, NULL);
	} else if (id == 5) {
		ui_confirm("Delete this contact? The channels and RX groups that have it let go of it.", "Delete it", true, del_person, NULL);
	}
}

// ---- RX groups ------------------------------------------------------------------------------------------------------------------------------------
static int g_n;
static cp_list_t gr;
static void group_open(int n)
{
	g_n = n;
	memset(&gr, 0, sizeof(gr));
	if (n && (!cps_img() || !cp_list(cps_img(), n, &gr)))
		return;
	group.title = n ? "RX group" : "New RX group";
	ui_push(&group);
}
static void groups_draw(scr_t *s)
{
	(void)s;
	const uint8_t *img = cps_img();
	cp_list_t g;
	char b[40];
	if (!img) {
		none_here();
		return;
	}
	if (!cps_now()->r.lists) {
		ui_para("There is no RX group in it yet: the talkgroups that a DMR channel lets you hear.");
		return;
	}
	ui_card();
	for (int n = 1; n <= CP_LISTS; n++) {
		if (!cp_list(img, n, &g))
			continue;
		snprintf(b, sizeof(b), "%d %s", g.n, plural(g.n, "contact", "contacts"));
		ui_row(1, n, &(row_t){ .icon = IC_MESSAGE, .label = g.name[0] ? g.name : "No name", .sub = b, .flags = R_NEXT });
	}
	ui_card_end();
}
static void groups_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == 1)
		group_open(arg);
	else if (id == UI_ACT0 && cps_img())
		group_open(0);
}
static void group_put(void)
{
	uint8_t *img = cps_edit();
	if (img && gr.name[0]) {
		if (!g_n) {
			g_n = cp_list_free(img);
			if (!g_n) {
				ui_toast("The codeplug is full: 76 RX groups");
				return;
			}
			group.title = "RX group";
		}
		cp_list_put(img, g_n, &gr);
		cps_edited();
	}
	ui_dirty();
}
static void group_draw(scr_t *s)
{
	(void)s;
	const uint8_t *img = cps_img();
	cp_contact_t c;
	char b[40];
	if (!img) {
		none_here();
		return;
	}
	static uint32_t seen;
	if (stale(&seen) && g_n && !cp_list(img, g_n, &gr)) {
		ui_para("There is no such RX group any more.");
		return;
	}
	ui_card();
	ui_row(1, 0, &(row_t){ .icon = IC_EDIT, .label = "Name", .value = gr.name[0] ? gr.name : "None yet", .flags = R_NEXT });
	ui_card_end();
	if (!g_n) {
		ui_note("Give it a name first.");
		return;
	}
	ui_head("What it lets you hear");
	if (gr.n)
		ui_card();
	for (int i = 0; i < gr.n; i++) {
		const bool there = cp_contact(img, gr.c[i], &c);
		if (there)
			person_sub(b, sizeof(b), &c);
		ui_row(0, i, &(row_t){ .icon = (uint8_t)(there ? person_icon(&c) : IC_WARN), .label = there ? c.name : "It isn't there", .sub = there ? b : " ", .flags = R_STILL });
	}
	if (gr.n)
		ui_card_end();
	else
		ui_note("Nobody yet.");
	static const char *const w[2] = { "Contacts", "Delete it" };
	static const uint8_t ic[2] = { IC_ADD, IC_TRASH };
	ui_buttons(3, w, ic, 2, 0);
}
static void g_name(const char *t, void *c)
{
	(void)c;
	char n[CP_NAME + 1];
	if (a_name(n, t, CP_NAME)) {
		snprintf(gr.name, sizeof(gr.name), "%s", n);
		group_put();
	}
}
static void del_group(void *c)
{
	(void)c;
	uint8_t *img = cps_edit();
	if (img && g_n) {
		cp_list_delete(img, g_n);
		cps_edited();
	}
	ui_pop();
}
static void group_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (!cps_img())
		return;
	if (id == 1)
		ui_edit_text("Its name", "Sixteen letters at most", gr.name, CP_NAME, ED_TEXT, "OK", g_name, NULL);
	else if (id == 3)
		pick_open(PK_MEMBERS);
	else if (id == 4)
		ui_confirm("Delete this RX group? The channels that have it let go of it.", "Delete it", true, del_group, NULL);
}

// ---- One or several of a list, for something else ---------------------------------------------------------------------------------------------------
static int picks;			// PK_*
static void pick_open(int what)
{
	static const char *const t[] = { "Which contact?", "Which RX group?", "Which channels?", "Who is in it?" };
	picks = what;
	want[0] = 0;
	pick.title = t[what];
	pick.act[0] = what == PK_GROUP ? 0 : IC_SEARCH;
	ui_push(&pick);
}
static int among(const uint16_t *a, int n, int what)
{
	for (int i = 0; i < n; i++)
		if (a[i] == what)
			return i;
	return -1;
}
static bool pick_text(int n, char *name, size_t k, char *sub, size_t m, bool *on)	// false: there is none with that number
{
	const uint8_t *img = cps_img();
	cp_chan_t c;
	cp_contact_t p;
	cp_list_t g;
	if (picks == PK_CHANNELS) {
		if (!cp_chan(img, n, &c))
			return false;
		snprintf(name, k, "%s", c.name);
		chan_sub(sub, m, &c);
		*on = among(zn.ch, zn.n, n) >= 0;
	} else if (picks == PK_GROUP) {
		if (!cp_list(img, n, &g))
			return false;
		snprintf(name, k, "%s", g.name);
		snprintf(sub, m, "%d %s", g.n, plural(g.n, "contact", "contacts"));
		*on = ch.list == n;
	} else {
		if (!cp_contact(img, n, &p))
			return false;
		snprintf(name, k, "%s", p.name);
		person_sub(sub, m, &p);
		*on = picks == PK_CONTACT ? ch.contact == n : among(gr.c, gr.n, n) >= 0;
	}
	return true;
}
static void pick_draw(scr_t *s)
{
	(void)s;
	char name[CP_NAME + 1], sub[80];
	bool on;
	if (!cps_img()) {
		none_here();
		return;
	}
	const int most = picks == PK_CHANNELS ? CP_CHANNELS : picks == PK_GROUP ? CP_LISTS : CP_CONTACTS;
	nlist = 0;
	for (int n = 1; n <= most; n++)
		if (pick_text(n, name, sizeof(name), sub, sizeof(sub), &on) && has_want(name))
			list[nlist++] = (int16_t)n;
	const bool one = picks == PK_CONTACT || picks == PK_GROUP, any = found_head(nlist);
	if (one && !want[0]) {
		ui_card();
		ui_row(1, 0, &(row_t){ .icon = IC_CLOSE, .label = "None", .flags = (uint16_t)(!(picks == PK_CONTACT ? ch.contact : ch.list) ? R_CHECK : 0) });
		ui_card_end();
	}
	if (!any) {
		if (!want[0])
			ui_note(picks == PK_CHANNELS ? "There is no channel in the codeplug yet." : picks == PK_GROUP ? "There is no RX group in the codeplug yet: make one under RX groups." :
								    "There is no contact in the codeplug yet: make one under Contacts.");
		return;
	}
	ui_card();
	for (int i = 0; i < nlist; i++) {
		if (!ui_visible(ui_y(), 108)) {
			ui_row(1, list[i], &(row_t){ .label = "", .sub = " " });
			continue;
		}
		if (pick_text(list[i], name, sizeof(name), sub, sizeof(sub), &on))
			ui_row(1, list[i], &(row_t){ .label = name[0] ? name : "No name", .sub = sub, .flags = (uint16_t)(on ? R_CHECK : 0) });
	}
	ui_card_end();
}
static void toggle(uint16_t *a, int *n, int most, int what)
{
	const int i = among(a, *n, what);
	if (i >= 0) {
		memmove(&a[i], &a[i + 1], sizeof(a[0]) * (size_t)(*n - i - 1));
		--*n;
	} else if (*n == most) {
		ui_toast("%d is the most", most);
	} else {
		a[(*n)++] = (uint16_t)what;
	}
}
static void pick_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (found_tap(id) || !cps_img())
		return;
	if (id == UI_ACT0) {
		find();
	} else if (id == 1 && picks == PK_CHANNELS) {
		toggle(zn.ch, &zn.n, CP_IN_ZONE, arg);
		zone_put();
	} else if (id == 1 && picks == PK_MEMBERS) {
		toggle(gr.c, &gr.n, CP_IN_LIST, arg);
		group_put();
	} else if (id == 1) {
		if (picks == PK_CONTACT)
			ch.contact = (uint16_t)arg;
		else
			ch.list = (uint8_t)arg;
		ui_pop();
		chan_put();
	}
}
static void lists_show(scr_t *s)	// (come back to from an editor it is as it was; opened, it has all of them)
{
	(void)s;
	dm32_watch(DMW_NONE);
}
static void lists_close(scr_t *s) { (void)s; want[0] = 0; }

// ---- Backups -------------------------------------------------------------------------------------------------------------------------------------------
static uint32_t b_id;
static const char *const reasons[CBR_N] = { "Kept by itself", "You asked for it", "Before a write", "After a write", "Before its Tropo was changed" };
static void backups_draw(scr_t *s)
{
	(void)s;
	cb_t b;
	char t[32], u[80];
	if (!cb_count()) {
		ui_para("There is none yet. One is made whenever the radio's codeplug isn't what it was, a few seconds after the radio is found on the cable, and before and after anything is written to it.");
		return;
	}
	ui_card();
	for (int i = 0; cb_at(i, &b); i++) {
		when_text(t, sizeof(t), b.utc);
		snprintf(u, sizeof(u), "%s, %u %s", b.name[0] ? b.name : "No name", b.channels, plural(b.channels, "channel", "channels"));
		ui_row(1, (int)b.id, &(row_t){ .icon = b.reason == CBR_BEFORE || b.reason == CBR_FIRMWARE ? IC_UNDO : b.reason == CBR_AFTER ? IC_UP : IC_HISTORY, .label = t[0] ? t : "Time not known", .sub = u, .flags = R_NEXT });
	}
	ui_card_end();
	ui_note("The newest 30 of each radio stay.");
}
static void backups_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == 1) {
		b_id = (uint32_t)arg;
		ui_push(&backup);
	}
}
static void backup_draw(scr_t *s)
{
	(void)s;
	cb_t b;
	char t[32], u[60], v[24];
	if (!cb_get(b_id, &b)) {
		ui_para("It has been deleted.");
		return;
	}
	when_text(t, sizeof(t), b.utc);
	snprintf(u, sizeof(u), "%u %s, %u %s", b.channels, plural(b.channels, "channel", "channels"), b.zones, plural(b.zones, "zone", "zones"));
	snprintf(v, sizeof(v), "DMR ID %lu", (unsigned long)b.dmr_id);
	ui_card();
	ui_row(0, 0, &(row_t){ .icon = IC_HISTORY, .label = t[0] ? t : "Time not known", .sub = reasons[b.reason], .flags = R_STILL | R_STRONG });
	ui_row(0, 0, &(row_t){ .icon = IC_HANDHELD, .label = b.name[0] ? b.name : "No name", .sub = b.dmr_id ? v : "No DMR ID", .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_LIST, .label = u, .sub = b.firmware[0] ? b.firmware : NULL, .flags = R_STILL });
	ui_card_end();
	ui_card();
	ui_row(1, 0, &(row_t){ .icon = IC_UP, .label = "Write it to the radio", .sub = "All of it, as it was", .flags = R_NEXT });
	ui_row(2, 0, &(row_t){ .icon = IC_EDIT, .label = "Open it here", .sub = "To look at, or change", .flags = R_NEXT });
	ui_row(3, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Save as a file", .sub = "For an editor on a computer", .flags = 0 });
	ui_card_end();
	static const char *const d[1] = { "Delete it" };
	static const uint8_t ic[1] = { IC_TRASH };
	ui_buttons(4, d, ic, 1, -1);
}
static void restore_yes(void *c)
{
	(void)c;
	const char *why = cps_restore(b_id);
	if (why)
		ui_toast("%s", why);
	else
		ui_pop_to(&main_);
}
static void open_yes(void *c)
{
	(void)c;
	if (cps_now()->d.all)
		cps_discard();
	cps_from_backup(b_id);
	ui_pop_to(&main_);
}
static void del_backup(void *c) { (void)c; cb_delete(b_id); ui_pop(); }
static void backup_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	cb_t b;
	char t[32], u[240];
	if (!cb_get(b_id, &b))
		return;
	when_within(t, sizeof(t), b.utc);
	if (id == 1) {
		const char *why = cps_can();
		if (why) {
			ui_toast("%s", why);
			return;
		}
		snprintf(u, sizeof(u), "Write the backup of %s to the radio? All of the radio's codeplug becomes what it was then, its own settings in it too. What it has now is read and kept here first.%s",
			 t[0] ? t : "an unknown time", cps_now()->d.all ? " Your changes here go." : "");
		ui_confirm(u, "Write it to the radio", true, restore_yes, NULL);
	} else if (id == 2) {
		if (cps_now()->d.all)
			ui_confirm("Your changes go when a backup is opened. Open it all the same?", "Open it", true, open_yes, NULL);
		else
			open_yes(NULL);
	} else if (id == 3) {
		cps_to_file(b_id);
	} else if (id == 4) {
		ui_confirm("Delete this backup?", "Delete it", true, del_backup, NULL);
	}
}

// ---- From the rest of the app ---------------------------------------------------------------------------------------------------------------------------
void dm_cps_start(void) { cps_begin(); }
void dm_cps_poll(void) { cps_poll(); }
void dm_cps_open(void)
{
	if (ui_top() != &main_)
		ui_push(&main_);
}
void dm_cps_row(int id)
{
	const cps_now_t *n = cps_now();
	char b[40] = "";
	if (cps_job()->going)
		snprintf(b, sizeof(b), "Under way");
	else if (n->d.all)
		snprintf(b, sizeof(b), "%d %s", n->d.all, plural(n->d.all, "change", "changes"));
	ui_row(id, 0, &(row_t){ .icon = IC_LIST, .label = "Codeplug", .value = b, .flags = R_NEXT });
}

static scr_t main_ = { .title = "Codeplug", .draw = main_draw, .tap = main_tap, .show = main_show, .foot_h = 96, .foot = main_foot };
static scr_t radio_ = { .title = "The radio", .draw = radio_draw, .tap = radio_tap, .show = plain_show };
static scr_t chans = { .title = "Channels", .draw = chans_draw, .tap = chans_tap, .show = lists_show, .close = lists_close, .act = { IC_ADD, IC_SEARCH } };
static scr_t chan = { .title = "Channel", .draw = chan_draw, .tap = chan_tap, .show = plain_show };
static scr_t tones = { .title = "Tone", .draw = tones_draw, .tap = tones_tap, .show = plain_show };
static scr_t zones = { .title = "Zones", .draw = zones_draw, .tap = zones_tap, .show = plain_show, .act = { IC_ADD } };
static scr_t zone_ = { .title = "Zone", .draw = zone_draw, .tap = zone_tap, .show = plain_show };
static scr_t people = { .title = "Contacts", .draw = people_draw, .tap = people_tap, .show = lists_show, .close = lists_close, .act = { IC_ADD, IC_SEARCH } };
static scr_t person = { .title = "Contact", .draw = person_draw, .tap = person_tap, .show = plain_show };
static scr_t groups = { .title = "RX groups", .draw = groups_draw, .tap = groups_tap, .show = plain_show, .act = { IC_ADD } };
static scr_t group = { .title = "RX group", .draw = group_draw, .tap = group_tap, .show = plain_show };
static scr_t pick = { .title = "Which?", .draw = pick_draw, .tap = pick_tap, .show = lists_show, .close = lists_close };
static scr_t backups = { .title = "Backups", .draw = backups_draw, .tap = backups_tap, .show = plain_show };
static scr_t backup = { .title = "Backup", .draw = backup_draw, .tap = backup_tap, .show = plain_show };
