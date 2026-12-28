// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the page of Tropo for the radio (dmfw.h): what the radio runs, what is here, and putting one of those on it
#include "dmfw.h"
#include "../inbox.h"
#include <stdio.h>
#include <string.h>

static scr_t main_, keys_;
enum { M_INSTALL = 1, M_FETCH, M_FILE, M_BUILD, M_STOP, M_OK, M_GO_ON, M_AS_IT_IS, M_KEYS, K_BUILD, K_CODEC, K_GO };

static void when_text(char *b, size_t n, uint32_t utc)
{
	b[0] = 0;
	if (utc)
		fmt_when(b, (int)n, utc + (uint32_t)(nav_nz_utc_q(utc) * 900));
}
static void how_far(char *b, size_t n)
{
	const fw_job_t *j = fw_job();
	if (j->of)
		snprintf(b, n, "%d of %d %s", j->done, j->of, j->unit);
	else
		snprintf(b, n, "..");
}
static bool on_radio(void) { return fw_job()->going && (fw_job()->what == FJ_INSTALL || fw_job()->what == FJ_RESTART || fw_job()->what == FJ_UPDATE) && dm32_fw_going(); }
static bool newer(fb_t *b)		// the newest that is here isn't what the radio runs
{
	const dm_view_t *v = dm_now();
	return fb_at(0, b) && v->state == DM_READY && !fb_same(b->git, v->firmware);
}

static void which_keys(int again)		// what is to be done with the radio now
{
	static const char *const w[] = { "Switch the radio off.", "Hold PTT and the side key just below it, both.", "Switch it on with both held: its green light comes on, and its screen stays dark.",
					 "Let go of them. Leave the cable in." };
	if (again)
		dm_notice(IC_WARN, "Once more", "The radio didn't take it to the end. It has to be switched off first, and on again with both keys held: then it begins anew by itself.", true);
	const int x = UI_SIDE, y = ui_y(), tw = UI_W - 96;
	int h = 8;
	for (int i = 0; i < 4; i++)
		h += 16 + d_wrap(&f28, 0, 0, tw, w[i], 0, 0, false, false);
	h += 16;
	if (ui_visible(y, h)) {
		d_round(x, y, UI_W, h, 20, th.card);
		int at = y + 8;
		for (int i = 0; i < 4; i++) {
			const char n[2] = { (char)('1' + i), 0 };
			at += 16;
			d_text(&f28, x + 28, at, n, th_night ? th.fg : th.acc);
			at += d_wrap(&f28, x + 68, at, tw, w[i], th.fg, 0, false, true);
		}
	}
	ui_space(h + 12);
}
static void job_card(void)
{
	const fw_job_t *j = fw_job();
	char b[64];
	if (j->going) {
		const int again = fw_keys();
		if (again >= 0)
			which_keys(again);
		how_far(b, sizeof(b));
		ui_card();
		ui_row(0, 0, &(row_t){ .icon = IC_REFRESH, .label = j->step ? j->step : "", .sub = b, .flags = R_STILL | R_STRONG });
		ui_card_end();
		ui_space(-6);
		ui_bar(UI_SIDE + 20, ui_y(), UI_W - 40, 14, j->of ? j->done * 100 / j->of : 0, th.acc);
		ui_space(28);
		if (j->quiet)
			dm_notice(IC_WARN, again >= 0 ? "The cable is out" : "The radio doesn't answer", again >= 0 ? "Put it back in at both ends." :
				  "Is it on, and is the cable in at both ends? It goes on by itself once it does.", true);
		if (j->what == FJ_INSTALL || (j->what == FJ_UPDATE && again < 0))
			ui_note("Leave the cable in, and the radio and the P4 on, until it says that it is done. This page can be left.");
		if (j->can_stop) {
			static const char *const w[1] = { "Stop" };
			static const uint8_t ic[1] = { IC_STOP };
			ui_buttons(M_STOP, w, ic, 1, -1);
		}
	} else if (j->what) {
		dm_job_notice(j->ok, j->warn, "It didn't work", j->say);
	}
}
static void main_draw(scr_t *s)
{
	(void)s;
	const fw_job_t *j = fw_job();
	const dm_view_t *v = dm_now();
	char b[200], t[32];
	fb_t f, r;
	const bool waits = fw_waits(), here = v->state == DM_READY;
	if (!fw_empty())			// (what became of it then is what is said below)
		job_card();
	if (waits && !j->going) {
		dm_notice(IC_WARN, "The radio is waiting", "Putting Tropo on it was cut short. It does nothing else until that is gone on with, and waits for as long as it is on. "
			  "Don't switch it off, and leave the cable in.", true);
		if (!fb_count())
			ui_note("There is no build here to go on with. Fetch the newest, or take one from a file.");
		static const char *const w[1] = { "Go on with it" }, *const w2[1] = { "Start it as it is" };
		static const uint8_t ic[1] = { IC_DOWNLOAD }, ic2[1] = { IC_HANDHELD };
		if (fb_count())
			ui_buttons(M_GO_ON, w, ic, 1, 0);
		ui_buttons(M_AS_IT_IS, w2, ic2, 1, -1);
	}
	if (fw_empty()) {
		dm_notice(IC_WARN, "The radio has no whole program", "Putting Tropo on it in its update mode was cut short. It doesn't start until that is done to the end.", true);
		static const char *const w[1] = { "Put Tropo on it" };
		static const uint8_t ic[1] = { IC_DOWNLOAD };
		if (!j->going)
			ui_buttons(M_KEYS, w, ic, 1, 0);
	} else if (here && !v->codec[0] && !j->going) {
		dm_notice(IC_WARN, "The radio has no codec", "DMR voice is off without it. Putting Tropo on it in its update mode, below, gives it one.", true);
	}
	ui_card();
	const bool known = here && fb_get(v->firmware, &r);
	ui_row(0, 0, &(row_t){ .icon = IC_HANDHELD, .label = "On the radio", .sub = known && r.subject[0] ? r.subject : NULL,
			       .value = here ? (v->firmware[0] ? v->firmware : "It doesn't say") : on_radio() ? "Being written" : waits ? "Not all there" : fw_empty() ? "Nothing whole" : "Not on the cable", .flags = R_STILL });
	if (fb_at(0, &f))
		ui_row(0, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Newest here", .sub = f.subject[0] ? f.subject : NULL, .value = f.git, .flags = R_STILL });
	else
		ui_row(0, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Newest here", .value = "None yet", .flags = R_STILL });
	ui_card_end();
	if (!j->going && !waits && !fw_empty()) {
		if (newer(&f)) {
			snprintf(b, sizeof(b), "Install %s", f.git);
			const char *const w[1] = { b };
			static const uint8_t ic[1] = { IC_DOWNLOAD };
			ui_buttons(M_INSTALL, w, ic, 1, 0);
		} else if (here && fb_count()) {
			ui_note("The radio runs the newest build that is here.");
		} else if (!here && fb_count()) {
			ui_note("With the radio on the cable it can be put on it from here.");
		}
	}
	bool newest;
	const uint32_t at = fw_looked(&newest);
	when_text(t, sizeof(t), at);
	if (t[0])
		snprintf(b, sizeof(b), "Looked %s%s", t, newest ? ": it is here" : "");
	else
		snprintf(b, sizeof(b), "From GitHub, over Wi-Fi");
	if (!strncmp(b, "Looked T", 8))
		b[7] = 't';
	ui_space(8);
	ui_card();
	ui_row(M_FETCH, 0, &(row_t){ .icon = IC_REFRESH, .label = "Look for a newer build", .sub = b, .flags = (uint16_t)(j->going ? R_OFF : 0) });
	ui_row(M_FILE, 0, &(row_t){ .icon = IC_CARD, .label = "Take one from a file", .sub = "Its .bin and its .json, from inbox/", .flags = (uint16_t)(R_NEXT | (j->going ? R_OFF : 0)) });
	ui_card_end();
	if (fb_count()) {
		ui_head("Builds here");
		ui_card();
		for (int i = 0; fb_at(i, &f); i++) {
			when_text(t, sizeof(t), f.utc);
			ui_row(M_BUILD, i, &(row_t){ .icon = f.file ? IC_CARD : IC_DOWNLOAD, .label = f.git, .sub = f.subject[0] ? f.subject : NULL,
						     .value = here && fb_same(f.git, v->firmware) ? "On the radio" : t, .flags = (uint16_t)(R_NEXT | (j->going ? R_OFF : 0)) });
		}
		ui_card_end();
	}
	ui_note("It goes down the cable with the radio on and running Tropo, and takes a minute or two: no key has to be held. The radio's codeplug, its settings and its codec stay. "
		"Its codeplug is kept here first.");
	ui_card();
	ui_row(M_KEYS, 0, &(row_t){ .icon = IC_HANDHELD, .label = "If the radio doesn't start", .sub = "Tropo put on it in its update mode", .flags = R_NEXT });
	ui_card_end();
}
static char chosen[9];
static void install_yes(void *c)
{
	(void)c;
	const char *why = fw_install(chosen);
	if (why)
		ui_toast("%s", why);
	else
		main_.scroll = 0;
}
static void install(const char *git)
{
	char b[260];
	const dm_view_t *v = dm_now();
	const char *why = fw_can();
	if (why) {
		ui_toast("%s", why);
		return;
	}
	if (git != chosen)
		snprintf(chosen, sizeof(chosen), "%s", git);
	if (fw_waits())
		snprintf(b, sizeof(b), "Go on with %s? Leave the cable in, and the radio and the P4 on, until the radio has started again.", chosen);
	else
		snprintf(b, sizeof(b), "Put %s on the radio%s%s%s? Leave the cable in, and the radio and the P4 on, until it has started again.", chosen,
			 v->firmware[0] ? " in place of " : "", v->firmware, fb_same(chosen, v->firmware) ? ", which is the same" : "");
	ui_confirm(b, fw_waits() ? "Go on" : "Install it", false, install_yes, NULL);
}
static void restart_yes(void *c)
{
	(void)c;
	const char *why = fw_restart();
	if (why)
		ui_toast("%s", why);
}
static void delete_yes(void *c) { (void)c; fb_delete(chosen); }
static void build_did(int sel, void *c)
{
	(void)c;
	if (sel == 0) {
		install(chosen);
	} else if (sel == 1) {
		char b[80];
		snprintf(b, sizeof(b), "Delete %s from the P4?", chosen);
		ui_confirm(b, "Delete it", true, delete_yes, NULL);
	}
}
static void file_picked(const char *name)
{
	const char *why = fw_take(name);
	if (why)
		ui_toast("%s", why);
	ui_pop_to(&main_);
}
// ---- In its update mode -----------------------------------------------------------------------------------------------------------------------
static char upd[9];				// the build that is to go in
static bool which(fb_t *b)
{
	char half[9];
	if (fw_job()->going && fw_job()->git[0] && fb_get(fw_job()->git, b))
		return true;
	if (upd[0] && fb_get(upd, b))
		return true;
	return (fw_empty() && fw_half(half) && fb_get(half, b)) || fb_at(0, b);
}
static void keys_draw(scr_t *s)
{
	(void)s;
	const fw_job_t *j = fw_job();
	fw_codec_t c;
	fb_t f;
	char b[80], t[60];
	job_card();
	if (!j->going)
		ui_note("For a DM-32UV that doesn't start, or that has its maker's firmware. It is switched on with two keys held then, and takes Tropo from its maker's own loader, "
			"which is there whatever else has become of the radio.");
	const bool build = which(&f), codec = fw_codec(&c);
	if (codec) {
		snprintf(b, sizeof(b), "Version %u", c.tag);
		snprintf(t, sizeof(t), "%s%s", c.radio ? "Copied from your radio" : "Out of ", c.radio ? "" : c.name);
	}
	ui_card();
	ui_row(build ? K_BUILD : 0, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Tropo", .sub = build ? (f.subject[0] ? f.subject : NULL) : "Fetch one on the page before this", .value = build ? f.git : "None here",
						  .flags = (uint16_t)(!build ? R_STILL : j->going ? R_NEXT | R_OFF : R_NEXT) });
	ui_row(0, 0, &(row_t){ .icon = IC_MIC, .label = "The radio's codec", .sub = codec ? t : "It is wiped, and has to go back in", .value = codec ? b : "None here", .flags = R_STILL });
	ui_row(K_CODEC, 0, &(row_t){ .icon = IC_CARD, .label = "Take the codec from a file", .sub = "Its maker's firmware, in inbox/", .flags = (uint16_t)(R_NEXT | (j->going ? R_OFF : 0)) });
	ui_card_end();
	if (!j->going && build && codec) {
		static const char *const w[1] = { "Put Tropo on it" };
		static const uint8_t ic[1] = { IC_DOWNLOAD };
		ui_buttons(K_GO, w, ic, 1, 0);
	}
	if (j->going)
		return;
	ui_note("It takes about three minutes. All of the radio's program is wiped and written again; its codeplug and its settings stay. Charge its battery first, if you can.");
	ui_note("DMR's voice needs a codec, which is the maker's and in no build of Tropo. When Tropo is put on a radio that has it, a copy of it is kept here. "
		"Otherwise it comes out of the maker's firmware file, as DM32.01.01.049.bin.");
}
static void update_yes(void *c)
{
	(void)c;
	const char *why = fw_update(upd);
	if (why)
		ui_toast("%s", why);
	else
		keys_.scroll = 0;
}
static void codec_picked(const char *name)
{
	const char *why = fw_codec_take(name);
	if (why)
		ui_toast("%s", why);
	ui_pop_to(&keys_);
	keys_.scroll = 0;
}
static void upd_did(int sel, void *c)
{
	(void)c;
	fb_t f;
	if (fb_at(sel, &f))
		snprintf(upd, sizeof(upd), "%s", f.git);
	ui_dirty();
}
static void keys_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	fb_t f;
	switch (id) {
	case K_BUILD: {
		static mitem_t it[FB_KEEP + 1];
		static fb_t b[FB_KEEP + 1];
		int n = 0;
		for (; n < FB_KEEP + 1 && fb_at(n, &b[n]); n++)
			it[n] = (mitem_t){ IC_DOWNLOAD, b[n].git, NULL, 0 };
		if (n)
			ui_menu("Which build?", NULL, it, n, upd_did, NULL);
		break;
	}
	case K_CODEC:
		dm_files_pick("Which file?", "The firmware file of the DM-32UV's maker, as it comes: a .bin of some 870 KB that starts with BFUV32-V2.", ".bin", 1u << 20, codec_picked);
		break;
	case K_GO: {
		const char *why = fw_update_can();
		const dm_view_t *v = dm_now();
		char b[260];
		if (why || !which(&f)) {
			ui_toast("%s", why ? why : "There is no build here");
			break;
		}
		snprintf(upd, sizeof(upd), "%s", f.git);
		snprintf(b, sizeof(b), "%sWipe the radio's program and put %s on it? Have the radio at hand: it is to be switched off and on with two keys held.",
			 v->state == DM_READY ? "The radio is on and runs Tropo: the page before this puts another on it without keys. " : "", upd);
		ui_confirm(b, "Go on", true, update_yes, NULL);
		break;
	}
	case M_STOP: fw_stop(); break;
	default: break;
	}
}
static void keys_close(scr_t *s) { (void)s; upd[0] = 0; }
static scr_t keys_ = { .title = "In its update mode", .draw = keys_draw, .tap = keys_tap, .close = keys_close };

static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	const char *why = NULL;
	fb_t f;
	char half[9];
	switch (id) {
	case M_INSTALL:
		if (newer(&f))
			install(f.git);
		break;
	case M_GO_ON:
		if (fw_half(half) && fb_get(half, &f))
			install(f.git);
		else if (fb_at(0, &f))
			install(f.git);
		break;
	case M_AS_IT_IS:
		ui_confirm("Start the radio with what is in it now? If writing it had begun, it doesn't start any more, and then takes Tropo only in its update mode. To go on with it is the better way.",
			   "Start it", true, restart_yes, NULL);
		break;
	case M_FETCH: why = fw_fetch(); break;
	case M_KEYS: ui_push(&keys_); break;
	case M_FILE:
		dm_files_pick("Which build?", "The .bin of a build of Tropo for the DM-32UV. The .json that goes with it has to be in inbox/ too.", ".bin", 1u << 20, file_picked);
		break;
	case M_STOP: fw_stop(); break;
	case M_BUILD:
		if (!fb_at(arg, &f))
			break;
		{
			char t[60], w[32];
			when_text(w, sizeof(w), f.utc);
			snprintf(t, sizeof(t), "%s%s%s", f.git, w[0] ? ", " : "", w);
			snprintf(chosen, sizeof(chosen), "%s", f.git);
			const mitem_t it[2] = { { IC_DOWNLOAD, "Put it on the radio", NULL, 0 }, { IC_TRASH, "Delete it", NULL, MI_WARN } };
			ui_menu(t, f.subject[0] ? f.subject : NULL, it, 2, build_did, NULL);
		}
		break;
	default: break;
	}
	if (why)
		ui_toast("%s", why);
}
static void main_show(scr_t *s) { (void)s; dm32_watch(DMW_NONE); }
static void main_close(scr_t *s) { (void)s; fw_said(); }
static scr_t main_ = { .title = "Firmware", .draw = main_draw, .tap = main_tap, .show = main_show, .close = main_close };

// ---- From the rest of the app --------------------------------------------------------------------------------------------------------------
void dm_fw_open(void)
{
	if (ui_top() != &main_)
		ui_push(&main_);
}
void dm_fw_row(int id)
{
	fb_t f;
	const char *t = fw_job()->going ? "Under way" : fw_waits() ? "The radio waits" : fw_empty() ? "Not whole" : newer(&f) ? "A newer one is here" : "";
	ui_row(id, 0, &(row_t){ .icon = IC_DOWNLOAD, .label = "Firmware", .value = t, .flags = (uint16_t)(R_NEXT | (fw_waits() || fw_empty() ? R_WARN : 0)) });
}
bool dm_fw_notice(void)
{
	char b[120], t[64];
	if (fw_keys() >= 0) {
		dm_notice(IC_WARN, "Switch the radio on with its two keys held", "PTT and the side key just below it: it is waited for in its update mode. More > Firmware has the rest.", false);
		return true;
	}
	if (on_radio()) {
		how_far(t, sizeof(t));
		snprintf(b, sizeof(b), "%s%s%s. More > Firmware has the rest.", fw_job()->step, fw_job()->of ? ": " : "", fw_job()->of ? t : "");
		dm_notice(IC_DOWNLOAD, "Tropo is being put on the radio", b, false);
		return true;
	}
	if (fw_waits()) {
		dm_notice(IC_WARN, "The radio is waiting", "Putting Tropo on it was cut short. Go on with it in More > Firmware, and don't switch it off until then.", true);
		return true;
	}
	if (fw_empty()) {
		dm_notice(IC_WARN, "The radio has no whole program", "It doesn't start until Tropo is put on it to the end: More > Firmware.", true);
		return true;
	}
	return false;
}
