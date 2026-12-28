// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the radio's contour map (dm32_topo.c): the file of it, on the card or fetched, and what is done with it. It is the one
// that Tropo Pi has (its pi/maps/north-island.topo). Everything here is for the screens' task, but work()
#include "dmapp.h"
#include "dmcps.h"
#include "dmfw.h"
#include "webnet.h"
#include "webtask.h"
#include "wifi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FROM	"https://raw.githubusercontent.com/cheeseoverdose/tropo-pi/main/pi/maps/north-island.topo"
#define NAME	"north-island.topo"
#define LEAST	4096u
#define MOST	(8u << 20)

static scr_t main_;
static bool started;
enum { TJ_NONE, TJ_FETCH, TJ_LOOK, TJ_LOAD, TJ_REMOVE };
static struct { uint8_t what; bool going, ok, ask; int done, of; const char *step; char say[260]; } J;	// ask: its database needs the room
enum { S_NONE, S_NET, S_READ, S_WAIT, S_GO };
static struct { uint8_t step, again; bool asked, lent, anyway, stop; uint32_t since, have, moved_ms; uint8_t *map; uint32_t n; char uid[26]; } go;
static struct { char uid[26]; dm_topo_t t; } seen;	// a radio's, as it was last looked at

// ---- For the files' task: is it there, and is it whole ----------------------------------------------------------------------------------
static struct { volatile bool due, done; bool load, fresh, ok; uint8_t *map; uint32_t n; char why[120]; } tk;	// fresh: it was just fetched
static bool card_known, on_card, had_card;
static uint32_t card_n;

static bool path_of(char *p, size_t n, bool make)
{
	if (!hw_sd_ok())
		return false;
	if (make && snprintf(p, n, "%s/maps", hw_sd_root()) < (int)n)
		mkdir(p, 0775);
	return snprintf(p, n, "%s/maps/" NAME, hw_sd_root()) < (int)n;
}
static bool whole(uint8_t *b, uint32_t n)	// by what its header says of it (Tropo's core/navigate/topo.h)
{
	const uint32_t all = n >= 64 ? dl_u32(b + 28) : 0, head = n >= 64 ? dl_u32(b + 40) : 0, mark = n >= 64 ? dl_u32(b + 32) : 0;
	const uint32_t table = n >= 64 ? 64u + 4u * b[20] * b[21] : 0;
	if (n < 64 || memcmp(b, "TNTP", 4) || b[4] != 1 || dl_u32(b + 24) != n || table > n || (mark && (mark > n - 16 || memcmp(b + mark, "TNTP still here.", 16))))
		return false;
	dl_p32(b + 28, 0);
	bool ok = cp_crc(b, n) == all;
	dl_p32(b + 40, 0);
	ok = ok && cp_crc(b, table) == head;
	dl_p32(b + 28, all);
	dl_p32(b + 40, head);
	return ok;
}
static bool work(void)
{
	char p[160];
	struct stat st;
	if (!tk.due || tk.done)
		return false;
	tk.map = NULL;
	tk.n = 0;
	tk.why[0] = 0;
	const bool is = path_of(p, sizeof(p), false) && !stat(p, &st) && st.st_size >= (long)LEAST && st.st_size <= (long)MOST;
	tk.ok = is;
	tk.n = is ? (uint32_t)st.st_size : 0;
	if (tk.load && is) {
		FILE *f = fopen(p, "rb");
		tk.map = malloc(tk.n);
		uint32_t at = 0;
		for (size_t k; f && tk.map && at < tk.n && (k = fread(tk.map + at, 1, tk.n - at < 32768 ? tk.n - at : 32768, f)) > 0; at += (uint32_t)k)
			;
		if (f)
			fclose(f);
		tk.ok = f && tk.map && at == tk.n && whole(tk.map, tk.n);
		snprintf(tk.why, sizeof(tk.why), "%s", tk.ok ? "" : !tk.map ? "The P4 has no memory for it at the moment: close the web browser or the 3D map." : at != tk.n ? "The map's file can't be read." :
			 "The map's file isn't whole. Fetch it again.");
		if (!tk.ok) {
			if (tk.fresh && tk.map && at == tk.n)	// (one that was put there by hand is left)
				remove(p);
			free(tk.map);
			tk.map = NULL;
		}
	} else if (tk.load) {
		snprintf(tk.why, sizeof(tk.why), "%s", hw_sd_ok() ? "The map isn't on the card: fetch it first." : "There is no card in the P4.");
	}
	tk.done = true;
	ui_dirty_from_task();
	return true;
}
static bool ask_task(bool load)
{
	if (tk.due || tk.done)
		return false;
	tk.load = load;
	tk.fresh = load && J.what == TJ_FETCH;
	tk.due = true;
	photo_poke();
	return true;
}

// ---- The job ---------------------------------------------------------------------------------------------------------------------------------
static void step(int s, const char *what)
{
	go.step = (uint8_t)s;
	go.asked = false;
	go.since = hw_ms();
	J.step = what;
	J.done = J.of = 0;
	ui_dirty();
}
static void over(bool ok, const char *say)
{
	if (go.lent)
		webtask_lend(&J, false);
	free(go.map);
	memset(&go, 0, sizeof(go));
	J.going = false;
	J.ok = ok;
	snprintf(J.say, sizeof(J.say), "%s", say);
	card_known = false;		// (looked at again)
	if (!ui_shown(&main_) && (J.what == TJ_LOAD || J.what == TJ_FETCH))
		ui_toast("%s", J.what == TJ_FETCH ? (ok ? "The radio's contour map is on the card" : "The radio's contour map didn't come") :
			 ok ? "The contour map is in the radio, all of it" : "The contour map isn't all in the radio");
	ui_dirty();
}
bool dm_topo_busy(void) { return J.going && J.what != TJ_FETCH; }
bool dm_topo_fetches(void) { return J.going && J.what == TJ_FETCH; }
static const char *can(void)
{
	const dm_view_t *v = dm_now();
	return v->state != DM_READY ? "There is no DM-32 on the cable" : !dm32_cps_can() ? "The radio's firmware can't take it this way: put a newer Tropo on it" :
	       fw_job()->going ? "The Firmware page is at work: once that is done" :
	       cps_job()->going && cps_job()->what != CJ_LOOK ? "The codeplug is being read or written: once that is done" : NULL;
}
static void begin(int what, bool anyway)
{
	const char *why = J.going ? "Something is being done already" : what == TJ_FETCH ? (!hw_sd_ok() ? "It goes on the card, and there is none in the P4" : !net_up() ?
			  "The P4 isn't on the internet: pick a network in Settings > Wi-Fi" : fw_job()->going ? "The Firmware page is at work: once that is done" : NULL) : can();
	if (why) {
		ui_toast("%s", why);
		return;
	}
	memset(&J, 0, sizeof(J));
	memset(&go, 0, sizeof(go));
	J.what = (uint8_t)what;
	J.going = true;
	go.anyway = anyway;
	snprintf(go.uid, sizeof(go.uid), "%s", dm_now()->uid);
	main_.scroll = 0;
	step(what == TJ_FETCH ? S_NET : what == TJ_REMOVE ? S_WAIT : S_READ, what == TJ_FETCH ? "Fetching the map" : "Getting ready");
}
static void comes(void)
{
	char p[160];
	web_save_t s;
	net_use();
	if (!go.asked) {
		if (go.stop || !path_of(p, sizeof(p), true)) {
			over(false, go.stop ? "Stopped." : "There is no card in the P4.");
			return;
		}
		if (webtask_lend(&J, true)) {
			go.lent = true;
			webnet_save_stop();
			go.asked = webnet_save(FROM, NULL, p, NAME);
			go.have = 0;
			go.moved_ms = hw_ms();
		}
		if (!go.asked && hw_ms() - go.since > 15000u)	// (the browser may be opening or closing just now, or fetching a file)
			over(false, "The P4's web part is busy. Try again in a moment.");
		return;
	}
	webnet_saving(&s);
	if (s.state == SAVE_GOING && !go.stop && s.have <= MOST && s.all <= MOST && (s.have != go.have || hw_ms() - go.moved_ms < 60000u)) {
		if (s.have != go.have) {
			go.have = s.have;
			go.moved_ms = hw_ms();
			J.done = (int)(s.have / 1024u);
			J.of = (int)(s.all / 1024u);
			ui_dirty();
		}
		return;
	}
	char b[200];
	const bool there = s.state == SAVE_DONE;
	snprintf(b, sizeof(b), "%.150s", go.stop ? "Stopped." : s.state == SAVE_BROKE && s.why[0] ? s.why : "It didn't come.");
	webnet_save_stop();
	if (there && !go.stop)
		step(S_READ, "Looking it over");
	else if (!go.stop && s.state == SAVE_BROKE && go.again++ < 2)	// (the browser was closed, or the Wi-Fi went away for a moment)
		step(S_NET, "Fetching the map");
	else
		over(false, b);
}
static void with_radio(void)
{
	const int what = J.what == TJ_LOOK ? DMTP_LOOK : J.what == TJ_LOAD ? DMTP_LOAD : DMTP_REMOVE;
	dm_topo_t t;
	if (!go.asked) {
		const char *why = can();
		if (!why)
			why = dm32_topo_go(what, go.map, go.n, go.anyway);
		if (why) {
			char b[200];
			snprintf(b, sizeof(b), "%s.", why);
			over(false, b);
			return;
		}
		go.asked = true;
	}
	dm32_topo(&t);
	if (t.state == DMTPS_GOES) {
		const char *const w = J.what == TJ_REMOVE ? "Taking it off" : J.what == TJ_LOOK || !t.blocks ? "Looking at what it has" : t.checks ? "Checking all of it" : "Loading it";
		if (J.done != t.done || J.of != t.of || J.step != w) {
			J.done = t.done;
			J.of = t.of;
			J.step = w;
			ui_dirty();
		}
		return;
	}
	if (t.on_radio != DMTPM_UNKNOWN) {
		if (!t.db_known) {		// (taking it off doesn't look at that)
			t.db_known = seen.t.db_known;
			t.db_count = seen.t.db_count;
			t.db_fits = seen.t.db_fits;
		}
		seen.t = t;
		snprintf(seen.uid, sizeof(seen.uid), "%s", go.uid);
	}
	J.ask = t.database;
	over(t.state == DMTPS_DONE, t.state != DMTPS_DONE ? t.why : J.what == TJ_REMOVE ? "The radio has no contour map now." : J.what == TJ_LOAD ?
	     "The radio has the whole map, and each part of it was checked. Navigation settings > Contour lines shows them." : t.on_radio == DMTPM_WHOLE ? "The radio has this map, all of it." :
	     t.on_radio == DMTPM_PART ? "The radio has a part of this map." : t.on_radio == DMTPM_OTHER ? "The radio has another map, or an older one." : "The radio has no contour map.");
}
static void run(void)
{
	dm_cps_t c;
	switch (go.step) {
	case S_NET: comes(); break;
	case S_READ:
		if (!go.asked && go.stop) {
			over(false, "Stopped.");
			break;
		}
		if (!go.asked) {
			go.asked = ask_task(true);
			break;
		}
		if (!tk.done || !tk.load)
			break;
		go.map = tk.map;
		go.n = tk.n;
		tk.map = NULL;
		tk.due = tk.done = false;
		if (!go.map || go.stop)
			over(false, go.map ? "Stopped." : tk.why);
		else if (J.what == TJ_FETCH)
			over(true, "The map is on the P4's card now, and whole.");
		else
			step(S_WAIT, "Getting ready");
		break;
	case S_WAIT:				// (the codeplug may be being looked at just now: that is soon over)
		dm32_cps(&c);
		if (go.stop)
			over(false, "Stopped.");
		else if (!cps_job()->going && (c.what == CPJ_NONE || c.state > CPJ_GOES))
			step(S_GO, "Looking at what it has");
		break;
	case S_GO: with_radio(); break;
	default: break;
	}
}
void dm_topo_start(void)
{
	photo_also(work);
	started = true;
}
void dm_topo_poll(void)
{
	if (!started)
		return;
	if (tk.done && !tk.load) {		// (before the job: it may wait for its turn with the files' task)
		on_card = tk.ok;
		card_n = tk.n;
		card_known = true;
		tk.due = tk.done = false;
		ui_dirty();
	}
	if (go.step)
		run();
	if (had_card != hw_sd_ok()) {
		had_card = !had_card;
		card_known = false;
	}
	if (ui_shown(&main_) && !card_known && !go.step)
		(void)ask_task(false);
	if (tk.due && !tk.done)
		photo_poke();
}

// ---- The page ---------------------------------------------------------------------------------------------------------------------------------
enum { M_LOAD = 1, M_FETCH, M_LOOK, M_REMOVE, M_STOP, M_ANYWAY };
static const dm_topo_t *of_this(void)		// what is known of the one that is on the cable, or was
{
	const dm_view_t *v = dm_now();
	return seen.t.on_radio && (v->state != DM_READY || !strcmp(seen.uid, v->uid)) ? &seen.t : NULL;
}
static void main_draw(scr_t *s)
{
	(void)s;
	char b[80], d[60], m[60];
	const dm_topo_t *t = of_this();
	const bool there = dm_trouble(false);
	if (J.going) {
		if (J.of)
			snprintf(b, sizeof(b), J.what == TJ_FETCH ? "%d of %d KB" : "%d of %d blocks", J.done, J.of);
		else
			snprintf(b, sizeof(b), "..");
		ui_card();
		ui_row(0, 0, &(row_t){ .icon = IC_REFRESH, .label = J.step ? J.step : "", .sub = b, .flags = R_STILL | R_STRONG });
		ui_card_end();
		ui_space(-6);
		ui_bar(UI_SIDE + 20, ui_y(), UI_W - 40, 14, J.of ? J.done * 100 / J.of : 0, th.acc);
		ui_space(28);
		if (J.what == TJ_LOAD)
			ui_note("It takes about 20 minutes. This page can be left, and everything else with the radio goes on meanwhile. Leave the radio on, and the cable in.");
		static const char *const w[1] = { "Stop" };
		static const uint8_t ic[1] = { IC_STOP };
		ui_buttons(M_STOP, w, ic, 1, -1);
	} else if (J.what) {
		dm_job_notice(J.ok, false, J.ask ? "Not loaded" : "It didn't work", J.say);
		if (J.ask) {
			static const char *const w[1] = { "Load it anyway" };
			static const uint8_t ic[1] = { IC_UP };
			ui_buttons(M_ANYWAY, w, ic, 1, -1);
		}
	}
	if (!t)
		snprintf(b, sizeof(b), "Not looked at yet");
	else if (t->on_radio == DMTPM_PART)
		snprintf(b, sizeof(b), "%u of %u blocks", t->have, t->blocks);
	else
		snprintf(b, sizeof(b), "%s", t->on_radio == DMTPM_WHOLE ? "All of it" : t->on_radio == DMTPM_OTHER ? "Another map" : "None");
	if (!t || !t->db_known)
		snprintf(d, sizeof(d), "Not known");
	else if (!t->db_count)
		snprintf(d, sizeof(d), "None");
	else if (t->db_count < 1000u)
		snprintf(d, sizeof(d), "%u", (unsigned)t->db_count);
	else
		snprintf(d, sizeof(d), "%u,%03u", (unsigned)(t->db_count / 1000u), (unsigned)(t->db_count % 1000u));
	if (!card_known)
		snprintf(m, sizeof(m), "..");
	else if (on_card)
		snprintf(m, sizeof(m), "%u.%u MB", (unsigned)(card_n / 1000000u), (unsigned)(card_n / 100000u % 10u));
	else
		snprintf(m, sizeof(m), "None");
	ui_card();
	ui_row(0, 0, &(row_t){ .icon = IC_HANDHELD, .label = "On the radio", .value = b, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_LIST, .label = "DMR callsigns", .sub = t && t->db_known && t->db_count ? (t->db_fits ? "They fit beside the map" : "They need the map's room") : NULL, .value = d, .flags = R_STILL });
	ui_row(0, 0, &(row_t){ .icon = IC_MAP, .label = "On the P4's card", .sub = card_known && on_card ? "The North Island" : NULL, .value = m, .flags = R_STILL });
	ui_card_end();
	if (!J.going) {
		if (there && card_known && on_card) {
			const bool all = t && t->on_radio == DMTPM_WHOLE;
			const char *const w[2] = { "Look at it", t && t->on_radio == DMTPM_PART ? "Go on" : all ? "Again" : "Load it" };
			static const uint8_t ic[2] = { IC_SEARCH, IC_UP };
			ui_buttons(M_LOOK * 10, w, ic, 2, all ? -1 : 1);
		}
		ui_space(4);
		ui_card();
		ui_row(M_FETCH, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = card_known && on_card ? "Fetch it again" : "Fetch the map", .sub = "6.5 MB from GitHub, over Wi-Fi", .flags = 0 });
		if (there && t && t->on_radio != DMTPM_NONE)
			ui_row(M_REMOVE, 0, &(row_t){ .icon = IC_TRASH, .label = "Take it off the radio", .flags = R_WARN });
		ui_card_end();
	}
	ui_note("Tropo draws the contour lines on the radio's own map from this: heights of the North Island. It is the file that Tropo Pi has too, and can as well be put on the card as maps/" NAME ".");
	ui_note("Loading it takes about 20 minutes. One that was cut short is gone on with. It takes the room of the second part of the radio's DMR callsigns: some 17,000 of them fit beside it. "
		"It stays when another Tropo is put on the radio.");
}
static void load_yes(void *c) { begin(TJ_LOAD, c != NULL); }
static void remove_yes(void *c) { (void)c; begin(TJ_REMOVE, false); }
static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	switch (id) {
	case M_LOOK * 10: begin(TJ_LOOK, false); break;
	case M_LOOK * 10 + 1: ui_confirm("Load the contour map into the radio? It takes about 20 minutes: leave the radio on, and the cable in.", "Load it", false, load_yes, NULL); break;
	case M_ANYWAY:
		ui_confirm("Load the map and wipe the radio's DMR callsigns? Some 17,000 of them or fewer can be put beside it afterwards, from a computer.", "Load it", true, load_yes, (void *)1);
		break;
	case M_REMOVE: ui_confirm("Take the contour map off the radio? Its contour lines are gone until it is loaded again.", "Take it off", true, remove_yes, NULL); break;
	case M_FETCH: begin(TJ_FETCH, false); break;
	case M_STOP:
		go.stop = true;
		if (go.step == S_GO)
			dm32_topo_stop();
		break;
	default: break;
	}
}
static void main_show(scr_t *s)
{
	(void)s;
	dm32_watch(DMW_NONE);
	card_known = false;
}
static void main_close(scr_t *s)
{
	(void)s;
	if (!J.going)
		memset(&J, 0, sizeof(J));
}
static scr_t main_ = { .title = "Contour map", .draw = main_draw, .tap = main_tap, .show = main_show, .close = main_close };
void dm_topo_open(void)
{
	if (ui_top() != &main_)
		ui_push(&main_);
}
void dm_topo_row(int id)
{
	char b[32] = "";
	if (J.going && J.of && J.what != TJ_LOOK)
		snprintf(b, sizeof(b), "%d %%", J.done * 100 / J.of);
	else if (J.what && !J.going)
		snprintf(b, sizeof(b), "%s", J.ok ? "Done" : "Not done");
	else if (J.going)
		snprintf(b, sizeof(b), "Under way");
	ui_row(id, 0, &(row_t){ .icon = IC_MAP, .label = "Contour map", .value = b, .flags = R_NEXT });
}
