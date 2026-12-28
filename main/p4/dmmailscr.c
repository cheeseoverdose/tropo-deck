// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: the pages of mail (dmmail.h). What has come, what still waits at home, what waits here to go and what has gone; one
// email; the one that is being written, with how much of its minute on the air it takes; and how it is all set up. The check-in's
// button is always at the foot of the first
#include "dmmail.h"
#include "ddbox.h"
#include "navigate/nav_nz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scr_t main_, one, wr, set;
#define FOOT	96
#define SHOWN	40			// rows of the inbox; the rest come with "Show more"

// ---- Words ----------------------------------------------------------------------------------------------------------
static void time_text(char *b, size_t n, uint32_t utc)	// "14:05", or with its day
{
	char t[24] = "";
	if (utc)
		fmt_when(t, sizeof(t), utc + (uint32_t)(nav_nz_utc_q(utc) * 900));
	snprintf(b, n, "%s", !strncmp(t, "Today ", 6) ? t + 6 : t);
}
static void say(char *b, size_t n, const char *utf8) { d_from_utf8(b, n, (const uint8_t *)utf8, (int)strlen(utf8)); }
static void sec_text(char *b, size_t n, uint32_t ms)
{
	const unsigned s = (unsigned)((ms + 500u) / 1000u);
	if (s < 60)
		snprintf(b, n, "%u s", s);
	else
		snprintf(b, n, "%u min %02u s", s / 60, s % 60);
}
static void kb_text(char *b, size_t n, uint32_t bytes)
{
	if (bytes < 1000)
		snprintf(b, n, "%lu B", (unsigned long)bytes);
	else
		snprintf(b, n, "%.1f KB", (double)bytes / 1024.0);
}
static void who_text(char *b, size_t n, const mail_t *m)
{
	char t[MF_ADDRESS + ML_WHO];
	say(t, sizeof(t), m->box == MB_IN && m->name[0] ? m->name : m->who);
	if (m->others)				// (there is no room for all of an address then)
		snprintf(b, n, "%.*s and %d more", (int)strcspn(t, "@"), t, m->others);
	else
		snprintf(b, n, "%s", t);
}
static const char *way_text(void)	// what mail goes by
{
	const mail_cfg_t *c = mail_cfg();
	return c->role == MLR_RELAY || c->way == ML_FM ? "FM packet" : c->way == ML_DMR ? "DMR data" : "70 cm link";
}
static bool going(const ml_state_t *s) { return s->state == MLS_CALLING || s->state == MLS_GOING || s->state == MLS_PASSING; }

static void step_text(char *b, size_t n, const ml_state_t *s)	// what a check-in is at
{
	const char *thr = s->via[0] ? " through " : "";
	size_t k = 0;
	if (mail_asking()) {
		snprintf(b, n, "Getting the radio ready");
	} else if (s->state == MLS_PASSING) {
		snprintf(b, n, "Passing a check-in on");
	} else if (s->state == MLS_CALLING) {
		snprintf(b, n, "Calling %s%s%s%s", s->peer, thr, s->via, s->again ? ", again" : "");
	} else if (!s->to_come && !s->to_send) {
		snprintf(b, n, "Nothing either way");
	} else {
		if (s->to_come)
			k = (size_t)snprintf(b, n, "%u of %u in", s->came, s->to_come);
		if (s->to_send && k < n)
			snprintf(b + k, n - k, "%s%u of %u out", k ? ", " : "", s->sent, s->to_send);
	}
}
static void last_text(char *b, size_t n, const ml_state_t *s)	// how the last one ended
{
	char t[24];
	if (s->state == MLS_FAILED) {
		snprintf(b, n, "%s", s->why);
	} else if (s->state == MLS_STOPPED) {
		snprintf(b, n, "Stopped%s%s", s->why[0] && strcmp(s->why, "Stopped") ? ": " : "", s->why[0] && strcmp(s->why, "Stopped") ? s->why : "");
	} else if (s->role == MLR_RELAY) {
		sec_text(t, sizeof(t), s->tx_ms);
		snprintf(b, n, "%u frames passed on, %s on the air%s%s", s->passed, t, s->why[0] ? ". " : "", s->why);
	} else {
		sec_text(t, sizeof(t), s->tx_ms);
		snprintf(b, n, "%u in, %u out, %s on the air%s%s", s->came, s->sent, t, s->via[0] ? " through " : "", s->via);
	}
}

// ---- Mail -------------------------------------------------------------------------------------------------------------
enum { H_FIELD = 1, H_RELAY, H_MAIL, H_WAIT, H_DRAFT, H_MORE, H_SET, H_CHECK, H_WRITE, H_STOP };
static int shown = SHOWN;

static void check_card(void)		// the check-in there is, or the last one
{
	ml_state_t s;
	uint32_t utc;
	char b[64], t[24], a[24], sub[ML_WHY + 40];
	mail_state(&s, &utc);
	if (mail_asking() || going(&s)) {
		step_text(b, sizeof(b), &s);
		sec_text(a, sizeof(a), s.tx_ms);
		sec_text(t, sizeof(t), s.budget_ms ? s.budget_ms : ML_CHECKIN_MS);
		if (s.state == MLS_PASSING)
			snprintf(sub, sizeof(sub), "%s and %s, %s on the air", s.peer, s.home, a);
		else
			snprintf(sub, sizeof(sub), "%s of %s on the air", a, t);
		ui_card();
		ui_row(0, 0, &(row_t){ .icon = IC_ANTENNA, .label = b, .sub = sub, .flags = R_STILL | R_STRONG });
		ui_card_end();
		ui_space(-6);
		ui_bar(UI_SIDE + 20, ui_y(), UI_W - 40, 14, s.of_pieces ? s.pieces * 100 / s.of_pieces : s.state == MLS_GOING ? 100 : 0, th.acc);
		ui_space(28);
		return;
	}
	if (s.state == MLS_NONE)
		return;
	last_text(sub, sizeof(sub), &s);
	time_text(t, sizeof(t), utc);
	snprintf(b, sizeof(b), "%s%s%s", s.role == MLR_RELAY ? "The last one passed on" : "Last check-in", t[0] ? ", " : "", t);
	dm_notice(s.state == MLS_FAILED ? IC_WARN : s.state == MLS_STOPPED ? IC_STOP : IC_CHECK, b, sub, s.state == MLS_FAILED);
}

static void mail_row(const mail_t *m)
{
	char who[MF_ADDRESS + ML_WHO + 16], subject[MF_SUBJECT], t[24], sub[MF_SUBJECT + 40];
	who_text(who, sizeof(who), m);
	say(subject, sizeof(subject), m->subject);
	time_text(t, sizeof(t), m->utc);
	const char *st = m->box != MB_SENT ? "" : m->state == MS_MAILED ? "Mailed: " : m->state == MS_FAILED ? "Didn't go: " : "At home: ";
	snprintf(sub, sizeof(sub), "%s%s", st, subject[0] ? subject : "No subject");
	const bool new_ = m->box == MB_IN && !m->read;
	ui_row(H_MAIL, (int)m->id, &(row_t){ .icon = m->state == MS_FAILED ? IC_WARN : m->box == MB_IN ? new_ ? IC_BELL : IC_MAIL : m->box == MB_OUT ? IC_CLOCK : IC_SEND,
					     .label = who, .sub = sub, .value = t,
					     .flags = (uint16_t)(R_NEXT | (new_ ? R_STRONG : 0) | (m->state == MS_FAILED ? R_WARN : 0)) });
}

static void field_draw(void)
{
	static EXT_BSS mail_t m;
	static EXT_BSS ml_wait_t w[ML_WAITING];
	char b[200], a[80], c[MF_ADDRESS];
	int unread, held;
	uint32_t utc;
	const mail_draft_t *d = mail_draft();
	const char *why = mail_missing(), *warn = why ? NULL : mail_warning();
	(void)dm_trouble(false);
	if (why || warn)
		dm_notice(IC_WARN, why ? "Not ready yet" : "Check the numbers", why ? why : warn, true);
	check_card();
	const int n = mail_count(MB_IN, &unread);
	ui_head("Inbox");
	if (!n)
		ui_note("Nothing yet. Mail comes at a check-in.");
	else
		ui_card();
	for (int i = 0; i < n && i < shown && mail_at(MB_IN, i, &m); i++)
		mail_row(&m);
	if (n > shown)
		ui_row(H_MORE, 0, &(row_t){ .icon = IC_MORE, .label = "Show more", .flags = R_NEXT });
	if (n)
		ui_card_end();

	const int nw = mail_waits(w, ML_WAITING, &held, &utc);
	if (nw || held) {
		ui_head("Waiting at home");
		if (nw)
			ui_card();
		for (int i = 0; i < nw; i++) {
			const bool first = mail_wanted(w[i].num);
			say(a, sizeof(a), w[i].from);
			say(c, sizeof(c), w[i].subject);
			snprintf(b, sizeof(b), "%s%s%s%s", first ? "Comes first next time: " : "", c[0] ? c : "No subject", w[i].photo ? ", photo" : "", w[i].file ? ", file" : "");
			char s[16];
			snprintf(s, sizeof(s), "%u s", w[i].air_s ? w[i].air_s : 1);
			ui_row(H_WAIT, w[i].num, &(row_t){ .icon = first ? IC_CHECK : IC_WORLD, .label = a, .sub = b, .value = s });
		}
		if (nw)
			ui_card_end();
		time_text(a, sizeof(a), utc);
		b[0] = 0;
		if (nw)
			snprintf(b, sizeof(b), "At the last check-in (%s). Tap one to have it come first at the next.", a);
		if (held)
			snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s%d more stay%s at home: not from anybody you approved, or not for the air.", b[0] ? " " : "", held, held == 1 ? "s" : "");
		ui_note(b);
	}

	const int no = mail_count(MB_OUT, NULL), ns = mail_count(MB_SENT, NULL);
	if (no || d->there) {
		ui_head("Goes at the next check-in");
		ui_card();
		if (d->there) {
			snprintf(b, sizeof(b), "%s", d->subject[0] ? d->subject : d->text[0] ? d->text : "Nothing in it yet");
			b[strcspn(b, "\n")] = 0;
			ui_row(H_DRAFT, 0, &(row_t){ .icon = IC_EDIT, .label = d->to[0] ? d->to : "To nobody yet", .sub = b, .value = "Being written", .flags = R_NEXT });
		}
		for (int i = no - 1; i >= 0; i--)	// (the first to go is the first)
			if (mail_at(MB_OUT, i, &m))
				mail_row(&m);
		ui_card_end();
	}
	if (ns) {
		ui_head("Gone");
		ui_card();
		for (int i = 0; i < ns && mail_at(MB_SENT, i, &m); i++)
			mail_row(&m);
		ui_card_end();
	}
}

static void relay_draw(void)
{
	const mail_cfg_t *c = mail_cfg();
	const dm_view_t *v = dm_now();
	char me[PK_CALL], b[160], a[24];
	const char *why = mail_missing();
	mail_me(me);
	dm_mhz_text(a, sizeof(a), c->hz);
	if (dm_trouble(true)) {
		const uint32_t off = v->pkt.rx_hz > c->hz ? v->pkt.rx_hz - c->hz : c->hz - v->pkt.rx_hz;
		if (why) {
			dm_notice(IC_WARN, "Not ready yet", why, true);
		} else if (off > 2500) {
			snprintf(b, sizeof(b), "Put the radio on %s, and leave it there.", a);
			dm_notice(IC_WARN, "The radio isn't on the mail channel", b, true);
		} else if (!v->pkt.on) {
			dm_notice(IC_CLOCK, "Packet mode is coming on", NULL, false);
		} else {
			snprintf(b, sizeof(b), "On %s as %s, for your field station to begin a check-in.", a, me);
			dm_notice(IC_CHECK, "Listening", b, false);
		}
	}
	check_card();
	ui_note("It passes on only the frames of your own field and home stations, a turn at a time, within a check-in that the field station began. It sends nothing by "
		"itself. The DM-32's USB port has to stay on for it: there is a switch for that at the top of Radio.");
}

static void off_draw(void)
{
	dm_notice(IC_MAIL, "Email over the radio", "Written here, it goes through the radio to your home station, and from there out as email. What has come for you comes back the same way.", false);
	ui_card();
	ui_row(H_FIELD, 0, &(row_t){ .icon = IC_HANDHELD, .label = "In the field", .sub = "This P4 checks in with home", .flags = R_NEXT });
	ui_row(H_RELAY, 0, &(row_t){ .icon = IC_ROUTE, .label = "A relay", .sub = "It passes check-ins on", .flags = R_NEXT });
	ui_card_end();
	ui_note("The home station is a Tropo Pi with a DM-32UV of its own, on the internet, set up as one under its More, Mail: it reads and sends the mail. It has to be on "
		"all the time, so that isn't a part for a P4. A relay is for when the two can't hear each other.\n\nMail goes on the air in the open: anyone listening can read it.");
}

static void main_draw(scr_t *s)
{
	(void)s;
	const int role = mail_cfg()->role;
	if (role == MLR_FIELD)
		field_draw();
	else if (role == MLR_RELAY)
		relay_draw();
	else
		off_draw();
}

static void main_foot(scr_t *s, int y)
{
	(void)s;
	ml_state_t st;
	uint32_t utc;
	mail_state(&st, &utc);
	const int x = UI_SIDE, w = UI_W;
	if (mail_asking() || going(&st)) {
		ui_button(H_STOP, 0, x, y + 12, w, 72, IC_STOP, "Stop the check-in", B_WARN, false);
	} else if (mail_cfg()->role == MLR_FIELD) {
		ui_button(H_CHECK, 0, x, y + 12, w * 3 / 5 - 6, 72, IC_ANTENNA, "Check in now", B_MAIN, false);
		ui_button(H_WRITE, 0, x + w * 3 / 5 + 6, y + 12, w - w * 3 / 5 - 6, 72, IC_EDIT, mail_draft()->there ? "Go on" : "Write", B_PLAIN, false);
	}
}
static void feet(void)			// (nothing to press: no strip for it)
{
	ml_state_t st;
	uint32_t utc;
	mail_state(&st, &utc);
	main_.foot_h = mail_cfg()->role == MLR_FIELD || going(&st) ? FOOT : 0;
}

static void role_yes(void *c)
{
	mail_cfg_t k = *mail_cfg();
	k.role = (uint8_t)(intptr_t)c;
	const char *why = mail_cfg_set(&k);
	if (why)
		ui_toast("%s", why);
	feet();
	ui_dirty();
	if (!why && k.role && !k.home[0])
		ui_push(&set);
}
static void role_to(int role)
{
	if (role == MLR_RELAY)
		ui_confirm("Make this P4 a relay? Its DM-32UV then stays in packet mode, listening on the mail channel, and passes your field station's check-ins on to your home station and "
			   "back.", "Make it a relay", false, role_yes, (void *)(intptr_t)role);
	else
		role_yes((void *)(intptr_t)role);
}

static void one_open(uint32_t id);
static void wr_open(void);
static void main_tap(scr_t *s, int id, int arg)
{
	(void)s;
	switch (id) {
	case H_FIELD: role_to(MLR_FIELD); break;
	case H_RELAY: role_to(MLR_RELAY); break;
	case H_MAIL: one_open((uint32_t)arg); break;
	case H_WAIT: {
		const bool first = !mail_wanted((uint16_t)arg);
		mail_want((uint16_t)arg, first);
		ui_toast(first ? "It comes first at the next check-in" : "It comes in its turn");
		break;
	}
	case H_MORE: shown += SHOWN; ui_dirty(); break;
	case H_DRAFT: wr_open(); break;
	case H_WRITE:
		if (!mail_draft()->there)
			mail_draft_new("", "");
		wr_open();
		break;
	case H_CHECK: {
		const char *why = mail_checkin();
		if (why)
			ui_toast("%s", why);
		break;
	}
	case H_STOP: mail_stop(); break;
	case UI_ACT0: ui_push(&set); break;
	default: break;
	}
}
static void main_tick(scr_t *s)
{
	static uint32_t sec;
	const int was = s->foot_h;
	const char *t = mail_draft_said();	// (somebody who left Write before it was in the outbox)
	if (t)
		ui_toast("%s", t[0] ? t : "It goes at the next check-in");
	feet();
	if (hw_ms() / 1000u != sec || was != s->foot_h) {
		sec = hw_ms() / 1000u;
		ui_dirty();
	}
}
static void main_show(scr_t *s)
{
	(void)s;
	dm32_watch(DMW_MAIL);
	feet();
}

// ---- One email --------------------------------------------------------------------------------------------------------
enum { O_REPLY = 1, O_REST, O_PIC, O_FILE, O_DEL };
static uint32_t open_id;
static void put_pic(int x, int y, const mail_view_t *v, int i, uint16_t behind)
{
	const int w = v->pic[i].w, h = v->pic[i].h;
	d_image(x, y, w, h, v->pic[i].px, w);
	if (th_night)
		d_redden(x, y, w, h, RED_PHOTO);
	ui_corners(x, y, w, h, 14, behind);
}
static void one_draw(scr_t *s)
{
	(void)s;
	static EXT_BSS mail_t m;
	static EXT_BSS char body[MF_TEXT * 3 + 1];
	char b[200], t[24], a[24];
	if (!mail_get(open_id, &m)) {
		ui_para("It has been deleted.");
		return;
	}
	const mail_view_t *v = mail_view();
	ui_card();
	char who[MF_ADDRESS + ML_WHO];
	say(who, sizeof(who), m.who);
	if (m.box == MB_IN) {
		say(b, sizeof(b), m.name[0] ? m.name : m.who);
		ui_row(0, 0, &(row_t){ .icon = IC_MAIL, .label = b, .sub = strcmp(b, who) ? who : NULL, .flags = R_STILL | R_STRONG });
	} else {
		if (v && !v->gone)
			say(b, sizeof(b), v->e.to);
		else
			snprintf(b, sizeof(b), "%s", who);
		ui_row(0, 0, &(row_t){ .icon = IC_SEND, .label = "To", .sub = b, .flags = R_STILL });
	}
	time_text(t, sizeof(t), m.utc);
	kb_text(a, sizeof(a), m.bytes);
	snprintf(b, sizeof(b), "%s, %u s on the air", a, (unsigned)((mf_air_ms(m.bytes) + 500) / 1000));
	ui_row(0, 0, &(row_t){ .icon = IC_CLOCK, .label = t[0] ? t : "Time not known", .sub = b, .flags = R_STILL });
	if (m.box == MB_OUT) {
		ui_row(0, 0, &(row_t){ .icon = IC_ANTENNA, .label = "Goes at the next check-in", .flags = R_STILL });
	} else if (m.box == MB_SENT) {
		const bool bad = m.state == MS_FAILED;
		say(b, sizeof(b), m.why);
		ui_row(0, 0, &(row_t){ .icon = bad ? IC_WARN : IC_CHECK, .label = m.state == MS_MAILED ? "Mailed" : bad ? "It didn't go" : "At home, and going out",
				       .sub = b[0] ? b : m.state == MS_AT_HOME ? "The next check-in says how it went" : NULL, .flags = (uint16_t)(R_STILL | (bad ? R_WARN : 0)) });
	}
	ui_card_end();
	say(b, sizeof(b), m.subject);
	ui_space(6);
	const char *const about = b[0] ? b : "No subject";
	const int hs = d_wrap(&f34b, 0, 0, UI_W - 8, about, 0, 0, false, false);
	if (ui_visible(ui_y(), hs))
		d_wrap(&f34b, UI_SIDE + 4, ui_y(), UI_W - 8, about, th.fg, 0, false, true);
	ui_keep();
	ui_space(hs + 6);
	if (m.box == MB_IN && m.state == MS_FAILED) {
		ui_para(m.why);
	} else if (!v) {
		ui_para("..");
	} else if (v->gone) {
		ui_para("It can't be read any more: its file has gone.");
	} else {
		d_from_utf8(body, sizeof(body), (const uint8_t *)v->e.text, (int)strlen(v->e.text));
		if (body[0])
			ui_para(body);
		else if (!v->e.natt)
			ui_para("Nothing in it.");
		for (int i = 0; i < v->e.natt; i++) {
			const mf_att_t *at = &v->e.att[i];
			if (at->photo && v->pic[i].px) {
				const int y = ui_y() + 6, x = UI_SIDE + (UI_W - v->pic[i].w) / 2;
				if (ui_visible(y, v->pic[i].h)) {
					put_pic(x, y, v, i, th.bg);
					if (v->kept[i][0])
						ui_zone(O_PIC, i, x, y, v->pic[i].w, v->pic[i].h, 0);
				}
				ui_space(v->pic[i].h + 18);
			}
		}
		bool files = false;
		for (int i = 0; i < v->e.natt; i++) {
			const mf_att_t *at = &v->e.att[i];
			if (at->photo && v->pic[i].px)
				continue;
			if (!files)
				ui_card();
			files = true;
			char name[MF_NAME + 1], sub[90];
			say(name, sizeof(name), at->name);
			kb_text(a, sizeof(a), at->photo ? at->n : v->size[i]);
			snprintf(sub, sizeof(sub), "%s", m.box != MB_IN ? at->photo ? "A photo that can't be shown" : "A file" : v->kept[i][0] ? v->kept[i] : "It couldn't be kept");
			ui_row(O_FILE, i, &(row_t){ .icon = at->photo ? IC_PHOTO : IC_LIST, .label = name, .sub = sub, .value = a, .flags = R_STILL });
		}
		if (files)
			ui_card_end();
		if (v->e.notes[0]) {
			char notes[400];
			say(notes, sizeof(notes), v->e.notes);
			ui_note(notes);
		}
	}
	if (m.box == MB_IN && m.more) {
		const bool asked = mail_rest_asked(m.num);
		snprintf(b, sizeof(b), "%lu more letters of it are still at home.%s", (unsigned long)m.more, asked ? " They come at the next check-in." : "");
		ui_note(b);
		static const char *const w[1] = { "Get the rest next time" };
		static const uint8_t ic[1] = { IC_DOWNLOAD };
		if (!asked)
			ui_buttons(O_REST, w, ic, 1, -1);
	}
	ui_space(6);
	if (m.box == MB_IN && strchr(m.who, '@')) {
		ui_button(O_REPLY, 0, UI_SIDE, ui_y(), UI_W / 2 - 6, 72, IC_REPLY, "Answer", B_MAIN, false);
		ui_button(O_DEL, 0, UI_SIDE + UI_W / 2 + 6, ui_y(), UI_W / 2 - 6, 72, IC_TRASH, "Delete", B_PLAIN, false);
	} else {
		ui_button(O_DEL, 0, UI_SIDE, ui_y(), UI_W, 72, IC_TRASH, m.box == MB_OUT ? "Don't send it" : "Delete", B_PLAIN, false);
	}
	ui_space(84);
}
static void one_gone(void *c)
{
	(void)c;
	mail_delete(open_id);
	ui_pop_to(&main_);
}
static void answer(void *c)
{
	(void)c;
	mail_t m;
	char to[MF_ADDRESS], subject[MF_SUBJECT], b[MF_SUBJECT + 8];
	if (!mail_get(open_id, &m))
		return;
	say(to, sizeof(to), m.who);
	say(subject, sizeof(subject), m.subject);
	snprintf(b, sizeof(b), "%s%s", !strncasecmp(subject, "re:", 3) ? "" : "Re: ", subject);
	mail_draft_new(to, b);
	wr_open();
}
static void one_tap(scr_t *s, int id, int arg)
{
	(void)s;
	mail_t m;
	const mail_view_t *v = mail_view();
	if (!mail_get(open_id, &m))
		return;
	switch (id) {
	case O_REPLY:
		if (mail_draft()->there)
			ui_confirm("Another email is being written. Throw that one away, and write this answer?", "Throw it away", true, answer, NULL);
		else
			answer(NULL);
		break;
	case O_REST:
		mail_rest(m.num);
		ui_toast("The rest comes at the next check-in");
		break;
	case O_PIC:
		if (v && arg < v->e.natt && !strncmp(v->kept[arg], "inbox/", 6)) {
			photo_id_t p = { .came = PHOTO_CAME };
			snprintf(p.name, sizeof(p.name), "%s", v->kept[arg] + 6);
			scr_photo_open(&p);
		}
		break;
	case O_DEL:
		ui_confirm(m.box == MB_OUT ? "Don't send this email? It is deleted." : "Delete this email? A photo or a file that came with it stays where it is.",
			   m.box == MB_OUT ? "Delete it" : "Delete", true, one_gone, NULL);
		break;
	default: break;
	}
}
static void one_tick(scr_t *s)
{
	(void)s;
	static bool was;
	const bool is = mail_view() != NULL;
	if (is != was) {
		was = is;
		ui_dirty();
	}
}
static void one_show(scr_t *s)
{
	(void)s;
	dm32_watch(DMW_MAIL);
}
static void one_close(scr_t *s)
{
	(void)s;
	mail_open(0);
}
static void one_open(uint32_t id)
{
	mail_t m;
	static char title[MF_ADDRESS];
	if (!mail_get(id, &m))
		return;
	open_id = id;
	mail_open(id);
	if (m.box == MB_IN) {
		mail_read(id);
		say(title, sizeof(title), m.name[0] ? m.name : m.who);
	}
	one.title = m.box == MB_IN ? title : m.box == MB_OUT ? "To go" : "Gone";
	ui_push(&one);
}

// ---- Writing one ------------------------------------------------------------------------------------------------------
enum { W_TO = 1, W_SUBJECT, W_TEXT, W_ATT, W_PHOTO, W_FILE, W_APPROVE, W_SEND, W_AWAY };
static void wr_draw(scr_t *s)
{
	(void)s;
	const mail_draft_t *d = mail_draft();
	char b[120], a[24], c[24];
	if (!d->there) {
		ui_para("There is none being written.");
		return;
	}
	ui_card();
	ui_row(W_TO, 0, &(row_t){ .icon = IC_SEND, .label = "To", .sub = d->to[0] ? d->to : "Say who it is to", .flags = R_NEXT });
	ui_row(W_SUBJECT, 0, &(row_t){ .icon = IC_LIST, .label = "Subject", .sub = d->subject[0] ? d->subject : "None yet", .flags = R_NEXT });
	ui_card_end();
	// what it says, as it stands: a tap goes on with it
	const int w = UI_W - 40, h_ = d->text[0] ? d_wrap(&f28, 0, 0, w, d->text, 0, 0, false, false) : f28.line, h = (h_ > 3 * f28.line ? h_ : 3 * f28.line) + 32, y = ui_y();
	if (ui_visible(y, h)) {
		d_round(UI_SIDE, y, UI_W, h, 22, ui_down(W_TEXT, 0) ? th.press : th.card);
		if (d->text[0])
			d_wrap(&f28, UI_SIDE + 20, y + 14, w, d->text, th.fg, 0, false, true);
		else
			d_text(&f28, UI_SIDE + 20, y + 14, "Tap to write", th.dim);
		ui_zone(W_TEXT, 0, UI_SIDE, y, UI_W, h, 0);
	}
	ui_space(h + 12);
	if (d->natt) {
		ui_card();
		for (int i = 0; i < d->natt; i++) {
			const mail_att_t *t = &d->att[i];
			char name[MF_NAME + 1];
			static const char *const sz[MZ_N] = { "Small", "Medium", "Large" };
			say(name, sizeof(name), t->name);
			kb_text(a, sizeof(a), t->n);
			snprintf(c, sizeof(c), "%u s", (unsigned)(t->n / MF_PIECE * mf_frame_ms(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) / 1000u + 1));
			if (t->photo)
				snprintf(b, sizeof(b), "%s, %u x %u, %s", sz[t->size], t->w, t->h, a);
			else
				snprintf(b, sizeof(b), "%s once it is packed", a);
			ui_row(W_ATT, i, &(row_t){ .icon = t->photo ? IC_PHOTO : IC_LIST, .label = name, .sub = b, .value = c, .flags = R_NEXT });
		}
		ui_card_end();
	}
	static const char *const add[2] = { "Add a photo", "Add a file" };
	static const uint8_t ic[2] = { IC_PHOTO, IC_LIST };
	if (mail_draft_busy())
		ui_note("Being made ready ..");
	else
		ui_buttons(W_PHOTO, add, ic, 2, -1);
	ui_card();
	ui_row(W_APPROVE, 0, &(row_t){ .icon = IC_CHECK, .label = "Let them answer", .sub = "Home approves them", .flags = (uint16_t)(R_SWITCH | (d->approve ? R_ON : 0)) });
	ui_card_end();
	const uint32_t ms = mf_air_ms(d->bytes);
	const bool over = ms > MF_EMAIL_MS;
	sec_text(a, sizeof(a), ms);
	snprintf(b, sizeof(b), "%s of a minute on the air", a);
	ui_text(&f24, UI_SIDE + 4, ui_y(), UI_W - 8, b, over ? th.warn : th.dim);
	ui_space(f24.line + 4);
	ui_bar(UI_SIDE, ui_y(), UI_W, 14, over ? 100 : (int)(ms * 100u / MF_EMAIL_MS), over ? th.warn : th.acc);
	ui_space(26);
	ui_note(over ? "That is too much for one email: take something out of it." : "A minute is the most for one email. It waits in the outbox for the next check-in.");
}
static void wr_foot(scr_t *s, int y)
{
	(void)s;
	const bool off = !mail_draft()->there || mail_draft_busy();
	ui_button(W_SEND, 0, UI_SIDE, y + 12, UI_W * 3 / 5 - 6, 72, IC_SEND, "To the outbox", B_MAIN, off);
	ui_button(W_AWAY, 0, UI_SIDE + UI_W * 3 / 5 + 6, y + 12, UI_W - UI_W * 3 / 5 - 6, 72, IC_TRASH, "Throw away", B_PLAIN, off);
}

static char book[12][MF_ADDRESS];
static int nbook;
static void to_done(const char *t, void *c) { (void)c; mail_draft_to(t); }
static void to_type(void) { ui_edit_text("To", "An address; a comma or a space between two", mail_draft()->to, 380, ED_PLAIN, "OK", to_done, NULL); }
static void to_pick(int i, void *c)
{
	(void)c;
	char b[400];
	const char *was = mail_draft()->to;
	if (i >= nbook) {
		to_type();
		return;
	}
	char a[MF_ADDRESS];
	say(a, sizeof(a), book[i]);
	if (was[0] && !strstr(was, a))
		snprintf(b, sizeof(b), "%s, %s", was, a);
	else
		snprintf(b, sizeof(b), "%s", was[0] ? was : a);
	mail_draft_to(b);
}
static void subject_done(const char *t, void *c) { (void)c; mail_draft_subject(t); }
static void text_done(const char *t, void *c) { (void)c; mail_draft_text(t); }

static photo_id_t pic;
static int in_place_of;
static void size_done(int i, void *c)
{
	(void)c;
	mail_draft_photo(&pic, i, in_place_of);
	ui_pop_to(&wr);
	ui_dirty();
}
static void size_ask(void)
{
	static char sub[MZ_N][48];
	static const char *const name[MZ_N] = { "Small", "Medium", "Large" };
	mitem_t it[MZ_N];
	const uint32_t room = mail_draft_room(in_place_of);
	for (int i = 0; i < MZ_N; i++) {
		snprintf(sub[i], sizeof(sub[0]), "%.1f KB, about %u s on the air", (double)mail_sizes[i] / 1024.0,
			 (unsigned)(mail_sizes[i] / MF_PIECE * mf_frame_ms(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) / 1000u + 1));
		it[i] = (mitem_t){ IC_PHOTO, name[i], sub[i], (uint8_t)(i && mail_sizes[i - 1] >= room ? MI_OFF : in_place_of >= 0 && mail_draft()->att[in_place_of].size == i ? MI_ON : 0) };
	}
	ui_menu("How big?", "It is made as sharp as so many bytes let it be, or as are left in this email.", it, MZ_N, size_done, NULL);
}
static void photo_picked(const photo_id_t *id)
{
	pic = *id;
	in_place_of = -1;
	size_ask();
}
static void file_picked(const char *name)
{
	mail_draft_file(name);
	ui_pop_to(&wr);
	ui_dirty();
}
static int att_at;
static void att_done(int i, void *c)
{
	(void)c;
	const mail_draft_t *d = mail_draft();
	if (att_at >= d->natt)
		return;
	if (i == 0) {
		pic = d->att[att_at].from;
		in_place_of = att_at;
		size_ask();
	} else {
		mail_draft_drop(att_at);
	}
}
static void away_yes(void *c)
{
	(void)c;
	mail_draft_away();
	ui_pop_to(&main_);
}

static void wr_tap(scr_t *s, int id, int arg)
{
	(void)s;
	const mail_draft_t *d = mail_draft();
	if (!d->there)
		return;
	switch (id) {
	case W_TO:
		nbook = mail_book(book, 12);
		if (nbook) {
			mitem_t it[13];
			for (int i = 0; i < nbook; i++)
				it[i] = (mitem_t){ IC_MAIL, book[i], NULL, strstr(d->to, book[i]) ? MI_ON : 0 };
			it[nbook] = (mitem_t){ IC_EDIT, d->to[0] ? "Change what is there" : "Another address", NULL, MI_LINE };
			ui_menu("Who is it to?", NULL, it, nbook + 1, to_pick, NULL);
		} else {
			to_type();
		}
		break;
	case W_SUBJECT: ui_edit_text("Subject", NULL, d->subject, MF_SUBJECT - 4, ED_TEXT, "OK", subject_done, NULL); break;
	case W_TEXT: ui_edit_text("What it says", NULL, d->text, MF_TEXT, ED_LETTER, "OK", text_done, NULL); break;
	case W_PHOTO:
		if (d->natt == MF_ATTS)
			ui_toast("%d is the most", MF_ATTS);
		else if (mail_draft_room(-1) < 1000)
			ui_toast("There is no room left in this email for a photo");
		else
			scr_photos_pick("Which photo?", photo_picked);
		break;
	case W_FILE:
		if (d->natt == MF_ATTS)
			ui_toast("%d is the most", MF_ATTS);
		else
			dm_files_pick("Which file?", "5 KB is the most, once it is packed: a GPX file or a text packs to a fraction of its size. Photos are made smaller instead.", NULL, 0, file_picked);
		break;
	case W_ATT: {
		att_at = arg;
		const bool can = d->att[arg].photo && d->att[arg].from.name[0];
		static char name[MF_NAME + 1];
		say(name, sizeof(name), d->att[arg].name);
		const mitem_t it[2] = { { IC_PHOTO, "Another size", NULL, can ? 0 : MI_OFF }, { IC_TRASH, "Take it out", NULL, MI_WARN } };
		ui_menu(name, NULL, it, 2, att_done, NULL);
		break;
	}
	case W_APPROVE: mail_draft_approve(!d->approve); break;
	case W_SEND: {
		const char *why = mail_draft_send();
		if (why)
			ui_toast("%s", why);
		break;
	}
	case W_AWAY: ui_confirm("Throw this email away?", "Throw it away", true, away_yes, NULL); break;
	default: break;
	}
}
static void wr_tick(scr_t *s)
{
	(void)s;
	static bool was;
	const char *t = mail_draft_said();
	if (t && t[0]) {
		ui_toast("%s", t);
	} else if (t) {
		ui_toast("It goes at the next check-in");
		ui_pop_to(&main_);
	}
	if (mail_draft_busy() != was) {
		was = !was;
		ui_dirty();
	}
}
static bool wr_key(scr_t *s, const hw_key_t *k)	// a letter begins, or goes on with, what it says
{
	(void)s;
	const char *t = ui_types(k);
	char b[MF_TEXT + 2];
	if (!t || k->key == ' ' || !mail_draft()->there)
		return false;
	snprintf(b, sizeof(b), "%s%s", mail_draft()->text, t);
	ui_edit_text("What it says", NULL, b, MF_TEXT, ED_LETTER, "OK", text_done, NULL);
	return true;
}
static void wr_open(void)
{
	if (ui_top() == &wr)
		return;
	if (ui_top() == &one)
		ui_pop_to(&main_);
	ui_push(&wr);
}

// ---- How it is set up -------------------------------------------------------------------------------------------------
enum { S_ROLE = 1, S_HOME, S_SSID, S_HZ, S_WAY, S_THROUGH, S_RELAY, S_FIELD, S_POWER, S_PEER };
static const char *const watts[DM_LEVELS] = { "0.5 W", "1 W", "2.5 W", "5 W", "8 W" };
static const char *level_text(int i)	// (its top level is 8 W on 70 cm and 9 W on 2 m)
{
	const mail_cfg_t *c = mail_cfg();
	dm_power_t p;
	dm32_power(&p);
	const uint32_t hz = c->role == MLR_RELAY || c->way == ML_FM ? c->hz : c->way == ML_70CM ? 432000000u : p.tx_hz;
	return i < DM_LEVELS - 1 ? watts[i] : !hz ? "8 or 9 W" : hz < 300000000u ? "9 W" : watts[i];
}
static void set_draw(scr_t *s)
{
	(void)s;
	const mail_cfg_t *c = mail_cfg();
	char me[PK_CALL], b[200], a[24];
	dm_power_t p;
	const char *why = c->role ? mail_missing() : NULL, *warn = c->role && !why ? mail_warning() : NULL;
	dm32_power(&p);
	mail_me(me);
	if (why || warn)
		dm_notice(IC_WARN, why ? "Not ready yet" : "Check the numbers", why ? why : warn, true);
	ui_card();
	ui_row(S_ROLE, 0, &(row_t){ .icon = c->role == MLR_RELAY ? IC_ROUTE : IC_HANDHELD, .label = "This P4 is", .value = c->role == MLR_FIELD ? "In the field" : c->role == MLR_RELAY ? "A relay" :
				    "Off", .flags = R_NEXT });
	ui_card_end();
	if (!c->role)
		return;
	ui_head("The stations");
	ui_card();
	ui_row(S_HOME, 0, &(row_t){ .icon = IC_WORLD, .label = "Home station", .value = c->home[0] ? c->home : "Not set", .flags = (uint16_t)(R_NEXT | (c->home[0] ? 0 : R_WARN)) });
	if (c->role == MLR_RELAY) {
		char f[PK_CALL];
		snprintf(f, sizeof(f), "%s", c->field);
		if (!f[0])
			snprintf(f, sizeof(f), "%.*s-7", (int)strcspn(me[0] ? me : "ZL1ABC", "-"), me[0] ? me : "ZL1ABC");
		ui_row(S_FIELD, 0, &(row_t){ .icon = IC_HANDHELD, .label = "Field station", .value = f, .flags = R_NEXT });
	}
	snprintf(a, sizeof(a), "-%u", c->role == MLR_RELAY ? c->relay_ssid : c->ssid);
	ui_row(S_SSID, 0, &(row_t){ .icon = IC_STATIONS, .label = "This station", .value = me[0] ? me : a, .sub = "The number is mail's", .flags = R_NEXT });
	ui_card_end();
	if (c->role == MLR_FIELD) {
		ui_head("Check-ins go by");
		ui_card();
		ui_row(S_WAY, 0, &(row_t){ .icon = c->way == ML_FM ? IC_TERMINAL : c->way == ML_DMR ? IC_MESSAGE : IC_ANTENNA, .label = way_text(), .flags = R_NEXT });
		if (c->way == ML_FM) {
			dm_mhz_text(b, sizeof(b), c->hz);
			ui_row(S_HZ, 0, &(row_t){ .icon = IC_RADIO, .label = "Mail channel", .value = b, .flags = R_NEXT });
			ui_row(S_THROUGH, 0, &(row_t){ .icon = IC_ROUTE, .label = "Relay", .value = c->through == MLT_OFF ? "Off" : c->through == MLT_AUTO ? "If it has to" : "Always", .flags = R_NEXT });
			if (c->through)
				ui_row(S_RELAY, 0, &(row_t){ .icon = IC_STATIONS, .label = "The relay is", .value = c->relay[0] ? c->relay : "Not set", .flags = (uint16_t)(R_NEXT | (c->relay[0] ? 0 : R_WARN)) });
		} else if (c->way == ML_DMR) {
			ui_row(S_PEER, 0, &(row_t){ .icon = IC_WORLD, .label = "Its radio", .sub = "DMR data's other station", .flags = R_NEXT });
		}
		ui_card_end();
		ui_note(c->way == ML_FM ? "As packets on the mail channel: put the radio on it before a check-in. The home station has to be set the same." :
			c->way == ML_DMR ? "Put both radios on the same DMR simplex channel in an amateur band, with no privacy key. The home station has to be set to DMR data too. A little quicker than packets." :
					   "Put both radios on the link's channel. The home station has to be set to the 70 cm link too. Each frame is acknowledged, and it takes nearly twice as long as packets.");
	} else {
		ui_head("Where it listens");
		ui_card();
		dm_mhz_text(b, sizeof(b), c->hz);
		ui_row(S_HZ, 0, &(row_t){ .icon = IC_RADIO, .label = "Mail channel", .value = b, .flags = R_NEXT });
		ui_card_end();
		ui_note("The radio has to be on it, and stay there. All three stations use the same callsign, each with a number of its own.");
	}
	ui_head("Power");
	ui_card();
	ui_row(S_POWER, 0, &(row_t){ .icon = IC_BOLT, .label = "Goes at", .value = c->level < 0 ? "The radio's own" : level_text(c->level), .flags = R_NEXT });
	ui_card_end();
	if (p.note[0])
		snprintf(b, sizeof(b), "%s.", p.note);
	else if (c->level < 0 && p.own >= 0)
		snprintf(b, sizeof(b), "%s at the moment: %s.", level_text(p.own), c->role == MLR_FIELD && c->way == ML_DMR ? "that of the channel it is on" : "its Tools > APRS > Power");
	else if (c->level < 0)
		snprintf(b, sizeof(b), "%s.", c->role == MLR_FIELD && c->way == ML_DMR ? "That of the channel it is on" : "What its Tools > APRS > Power says");
	else
		snprintf(b, sizeof(b), "Put on the radio while mail has it, and its own put back after.");
	ui_note(b);
	ui_note("The lowest that gets a check-in through is the kindest to the battery, and to everyone else on the band.");
}

static void save_(const mail_cfg_t *c)
{
	const char *why = mail_cfg_set(c);
	if (why)
		ui_toast("%s", why);
	ui_dirty();
}
static int which;
static void call_done(const char *t, void *x)
{
	(void)x;
	ax25_addr_t a;
	mail_cfg_t c = *mail_cfg();
	char *p = which == S_HOME ? c.home : which == S_RELAY ? c.relay : c.field, b[16] = "";
	if (t[0] && !ax25_addr_parse(t, strlen(t), &a)) {
		ui_toast("That isn't a callsign");
		return;
	}
	if (t[0])
		ax25_addr_format(&a, false, b);
	snprintf(p, PK_CALL, "%.9s", b);
	save_(&c);
}
static void hz_done(const char *t, void *x)
{
	(void)x;
	mail_cfg_t c = *mail_cfg();
	const double v = atof(t);
	const uint32_t hz = v > 100 && v < 1000 ? (uint32_t)(v * 1e6 / 10 + 0.5) * 10u : 0;
	if ((hz < 144000000u || hz > 148000000u) && (hz < 430000000u || hz > 440000000u)) {
		ui_toast("The mail channel is a 2 m or a 70 cm frequency, like 144.650");
		return;
	}
	c.hz = hz;
	save_(&c);
}
static void pick_done(int i, void *x)
{
	(void)x;
	mail_cfg_t c = *mail_cfg();
	switch (which) {
	case S_ROLE:
		if (i == c.role)
			return;
		role_to(i);
		return;
	case S_SSID: *(c.role == MLR_RELAY ? &c.relay_ssid : &c.ssid) = (uint8_t)i; break;
	case S_WAY: c.way = (uint8_t)i; break;
	case S_THROUGH: c.through = (uint8_t)i; break;
	default: c.level = (int8_t)(i - 1); break;
	}
	save_(&c);
}
static void set_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	const mail_cfg_t *c = mail_cfg();
	which = id;
	switch (id) {
	case S_ROLE: {
		const mitem_t it[3] = { { IC_CLOSE, "Off", NULL, c->role == MLR_OFF ? MI_ON : 0 },
					{ IC_HANDHELD, "In the field", "It checks in with your home station", c->role == MLR_FIELD ? MI_ON : 0 },
					{ IC_ROUTE, "A relay", "It passes check-ins on", c->role == MLR_RELAY ? MI_ON : 0 } };
		ui_menu("This P4 is", NULL, it, 3, pick_done, NULL);
		break;
	}
	case S_HOME: ui_edit_text("Home station", "Its callsign and number, like ZL1ABC-10", c->home, 9, ED_CALL, "OK", call_done, NULL); break;
	case S_RELAY: ui_edit_text("The relay", "Its callsign and number, like ZL1ABC-2", c->relay, 9, ED_CALL, "OK", call_done, NULL); break;
	case S_FIELD: ui_edit_text("Field station", "Its callsign and number, like ZL1ABC-7", c->field, 9, ED_CALL, "OK", call_done, NULL); break;
	case S_HZ: {
		char b[16];
		snprintf(b, sizeof(b), "%lu.%03lu", (unsigned long)(c->hz / 1000000u), (unsigned long)(c->hz / 1000u % 1000u));
		ui_edit_text("The mail channel", "In MHz, like 144.650", b, 9, ED_PLAIN, "OK", hz_done, NULL);
		break;
	}
	case S_SSID: {
		static char name[16][24];
		mitem_t it[16];
		char me[PK_CALL];
		mail_me(me);
		const char *base = me[0] ? me : "ZL1ABC";
		for (int i = 0; i < 16; i++) {
			snprintf(name[i], sizeof(name[i]), i ? "%.*s-%d" : "%.*s", (int)strcspn(base, "-"), base, i);
			it[i] = (mitem_t){ IC_STATIONS, name[i], i == 7 ? "A field station, by custom" : i == 10 ? "A home station, by custom" : i == 2 ? "A relay, by custom" : NULL,
					   i == (c->role == MLR_RELAY ? c->relay_ssid : c->ssid) ? MI_ON : 0 };
		}
		ui_menu("This station, for mail", NULL, it, 16, pick_done, NULL);
		break;
	}
	case S_WAY: {
		const mitem_t it[3] = { { IC_TERMINAL, "FM packet", "On the mail channel", c->way == ML_FM ? MI_ON : 0 }, { IC_MESSAGE, "DMR data", "To your home station's radio", c->way == ML_DMR ? MI_ON : 0 },
					{ IC_ANTENNA, "70 cm link", "By callsign, on the link's channel", c->way == ML_70CM ? MI_ON : 0 } };
		ui_menu("Check-ins go by", "The home station has to be set the same.", it, 3, pick_done, NULL);
		break;
	}
	case S_THROUGH: {
		const mitem_t it[3] = { { IC_CLOSE, "Off", "Straight to the home station", c->through == MLT_OFF ? MI_ON : 0 },
					{ IC_REFRESH, "If it has to", "When home doesn't answer two calls", c->through == MLT_AUTO ? MI_ON : 0 },
					{ IC_ROUTE, "Always", "Every frame goes out twice", c->through == MLT_ALWAYS ? MI_ON : 0 } };
		ui_menu("Through a relay", "A third station of yours that hears both. Each end then has half the time on the air.", it, 3, pick_done, NULL);
		break;
	}
	case S_POWER: {
		mitem_t it[DM_LEVELS + 1];
		it[0] = (mitem_t){ IC_HANDHELD, "The radio's own setting", NULL, c->level < 0 ? MI_ON : 0 };
		for (int i = 0; i < DM_LEVELS; i++)
			it[i + 1] = (mitem_t){ IC_BOLT, level_text(i), NULL, c->level == i ? MI_ON : 0 };
		ui_menu("Mail goes at", NULL, it, DM_LEVELS + 1, pick_done, NULL);
		break;
	}
	case S_PEER: dm_data_open(DDW_DMR); break;
	default: break;
	}
}
static void set_tick(scr_t *s)
{
	(void)s;
	static uint32_t sec;
	if (hw_ms() / 1000u != sec) {
		sec = hw_ms() / 1000u;
		ui_dirty();
	}
}

// ---- From the rest of the app -------------------------------------------------------------------------------------------
void dm_mail_start(void) { mail_begin(); }
void dm_mail_poll(void) { mail_behind(); }
int dm_mail_new(void) { return mail_new(); }
void dm_mail_open(void)
{
	shown = SHOWN;
	if (ui_top() != &main_)
		ui_push(&main_);
}
void dm_mail_show(void) { dm_show(dm_mail_open); }
void dm_mail_row(int id)
{
	char b[24] = "";
	ml_state_t s;
	uint32_t utc;
	const int n = mail_new();
	mail_state(&s, &utc);
	if (n)
		snprintf(b, sizeof(b), "%d new", n);
	else
		snprintf(b, sizeof(b), "%s", going(&s) ? "Checking in" : mail_cfg()->role == MLR_FIELD ? "In the field" : mail_cfg()->role == MLR_RELAY ? "Relay" : "Off");
	ui_row(id, 0, &(row_t){ .icon = IC_MAIL, .label = "Mail", .value = b, .flags = (uint16_t)(R_NEXT | (n ? R_BADGE | R_STRONG : 0)) });
}
bool dm_mail_photo(char *sub, size_t n)
{
	const mail_draft_t *d = mail_draft();
	snprintf(sub, n, d->there ? "Into the one being written" : "Made small enough for it");
	return mail_cfg()->role == MLR_FIELD && !mail_draft_busy() && d->natt < MF_ATTS;
}
static void with_pic(void)
{
	dm_mail_open();
	if (ui_top() != &wr)
		ui_push(&wr);
	in_place_of = -1;
	if (mail_draft_room(-1) < 1000)
		ui_toast("There is no room left in this email for a photo");
	else
		size_ask();
}
void dm_mail_with(const photo_id_t *id)
{
	pic = *id;
	if (!mail_draft()->there)
		mail_draft_new("", "");
	dm_show(with_pic);
}

static scr_t main_ = { .title = "Mail", .draw = main_draw, .tap = main_tap, .tick = main_tick, .show = main_show, .act = { IC_SETTINGS }, .foot = main_foot };
static scr_t one = { .title = "", .draw = one_draw, .tap = one_tap, .tick = one_tick, .show = one_show, .close = one_close };
static scr_t wr = { .title = "Write", .draw = wr_draw, .tap = wr_tap, .tick = wr_tick, .show = one_show, .key = wr_key, .foot_h = FOOT, .foot = wr_foot };
static scr_t set = { .title = "Mail setup", .draw = set_draw, .tap = set_tap, .tick = set_tick, .show = one_show };
