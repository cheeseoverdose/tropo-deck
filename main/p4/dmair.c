// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: pictures and voice (../dm32_tv.c, ../dm32_say.c). Slow scan TV both ways while Tools > SSTV is open on
// the radio: what it hears is read in color, shown as it comes and kept with the photos, whatever app is up; and a photo
// is sent on the FM channel the radio is on. Voice is what is said while a button is held: the radio sends it when that is
// let go of, with its callsign in Morse after it
#include "dmapp.h"
#include "tvrx.h"
#include "tvcard.h"
#include "dmtrk.h"
#include "navigate/nav_nz.h"
#include "../voice.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static dm_tv_t T;
static struct { uint16_t version; uint8_t mode; } cfg;	// the mode a picture was last sent in
static uint8_t *live;			// the picture that is coming, while its page is up
#define LIVE_BYTES (320 * 256 * 3)
static int looked;			// so many of the heard ones have been seen

static void cfg_load(void)
{
	static bool done;
	if (!done && !(hw_kv_get("dmtv", &cfg, sizeof(cfg)) && cfg.version == 1 && cfg.mode < TV_MODES)) {
		cfg.version = 1;
		cfg.mode = TV_M1;	// what most programs send and hear
	}
	done = true;
}

static void often(scr_t *s)
{
	(void)s;
	static uint32_t t;
	if (hw_ms() - t > (T.coming || dmx_going(T.tx) ? 500u : 1000u)) {
		t = hw_ms();
		ui_dirty();
	}
}

// Whose picture or voice it is: the radio's own callsign, or the P4's
static void whose(char call[TL_CALL_LEN])
{
	const dm_view_t *v = dm_now();
	if (v->aprs.call[0])
		snprintf(call, TL_CALL_LEN, "%.9s", v->aprs.call);
	else if (v->pkt.call[0])
		snprintf(call, TL_CALL_LEN, "%.9s", v->pkt.call);
	else
		app_mycall(call);
}

static void channel_text(char *b, size_t n)	// "Hamilton 690, 146.300 MHz": where what it sends goes
{
	const dm_radio_t *r = &dm_now()->radio;
	char f[24];
	dm_mhz_text(f, sizeof(f), r->tx_hz ? r->tx_hz : r->rx_hz);
	if (!r->known)
		b[0] = 0;
	else
		snprintf(b, n, "%s%s%s", r->channel, r->channel[0] ? ", " : "", f);
}

// ---- Pictures -----------------------------------------------------------------------------------------------------
enum { P_SEND = 1, P_ALL, P_LAST, P_GOING, P_CARD };
#define FRAME_H (TV_SHOW_H + 32)
#define FRAME (th_night ? th.card : RGB(14, 18, 20))	// what a picture is on
#define FRAME_INK (th_night ? th.dim : RGB(150, 160, 156))

typedef struct { int x, y; } at_t;
static void put_thumb(void *ctx, const uint16_t *px, int w, int h)
{
	const at_t *a = ctx;
	d_image(a->x + (TV_SHOW_W - w) / 2, a->y + (TV_SHOW_H - h) / 2, w, h, px, w);
	if (th_night)
		d_redden(a->x + (TV_SHOW_W - w) / 2, a->y + (TV_SHOW_H - h) / 2, w, h, RED_PHOTO);
}

static void bar(int pct, uint16_t c)
{
	ui_bar(UI_SIDE + 20, ui_y(), UI_W - 40, 16, pct, c);
	ui_space(16 + 14);
}

static void pics_draw(scr_t *s)
{
	(void)s;
	char b[96], c[64];
	if (!dm_trouble(false)) {
		ui_note("With a DM-32UV on the cable, slow scan TV pictures it hears come here in color, and it sends your photos.");
	} else if (T.state == DMT_NONE) {
		dm_notice(IC_WARN, "This radio's firmware has no SSTV", "Update Tropo on the DM-32UV.", true);
	} else if (T.state == DMT_CLOSED) {
		dm_notice(IC_TV, "Open Tools > SSTV on the DM-32", "While that screen is open on it, the radio hears pictures and can "
			  "send yours.", false);
	}
	if (dmx_going(T.tx)) {			// (its own page has more of it)
		snprintf(b, sizeof(b), "%s", tv_modes[T.tx_mode].name);
		ui_card();
		ui_row(P_GOING, 0, &(row_t){ .icon = IC_SEND, .label = "Sending a picture", .value = b, .flags = R_NEXT });
		ui_card_end();
	}
	// what is coming, or what came last
	const int x = UI_MID - TV_SHOW_W / 2, y = ui_y();
	photo_id_t last;
	const bool heard = photo_heards(&last) && photo_find(&last) >= 0;	// (and it hasn't been deleted since)
	if (T.coming || heard) {
		d_round(UI_SIDE, y, UI_W, FRAME_H, 20, FRAME);
		if (T.coming) {
			int w = 0, h = 0;
			if (live && dm32_tv_live(live, &w, &h))
				tv_show(x, y + 16 + (TV_SHOW_H - h * TV_SHOW_W / w) / 2, live, w, h, NULL);
			else
				d_icon(IC_TV, 64, UI_MID - 32, y + FRAME_H / 2 - 32, FRAME_INK);
		} else {
			at_t a = { x, y + 16 };
			if (photo_thumb(&last, TV_SHOW_W, TV_SHOW_H, false, put_thumb, &a) != PIC_HERE)
				d_icon(IC_PHOTO, 64, UI_MID - 32, y + FRAME_H / 2 - 32, FRAME_INK);
			ui_zone(P_LAST, 0, UI_SIDE, y, UI_W, FRAME_H, 0);
		}
		ui_space(FRAME_H + 12);
	}
	if (T.coming) {
		const tv_mode_t *m = &tv_modes[T.rx_mode];
		snprintf(b, sizeof(b), "%s%s: line %u of %u", T.rx_sent ? "The radio sends " : "", m->name, T.rx_line, T.rx_lines);
		ui_text(&f28, UI_SIDE + 4, ui_y(), UI_W - 8, b, th.fg);
		ui_space(f28.line + 8);
		ui_keep();
		bar(T.rx_lines ? T.rx_line * 100 / T.rx_lines : 0, th.acc);
	} else if (dm_now()->state == DM_READY && T.state == DMT_OPEN && !dmx_going(T.tx)) {
		channel_text(c, sizeof(c));
		snprintf(b, sizeof(b), "%s", T.no_room ? "There isn't the memory to read pictures now" : T.rx == 1 ? "The radio isn't on an FM channel" :
			 T.rx == 0 ? "This radio can't hear pictures" : "Listening for pictures");
		ui_text(&f28, UI_SIDE + 4, ui_y(), UI_W - 8, b, T.no_room || T.rx < 2 ? th.warn : th.fg);
		ui_space(f28.line + 2);
		if (c[0]) {
			ui_keep();
			ui_text(&f24, UI_SIDE + 4, ui_y(), UI_W - 8, c, th.dim);
			ui_space(f24.line);
		}
		ui_space(12);
	}
	static const char *const what[2] = { "Send a photo", "All photos" };
	static const uint8_t ic[2] = { IC_SEND, IC_PHOTO };
	ui_buttons(P_SEND, what, ic, 2, 0);
	ui_card();
	ui_row(P_CARD, 0, &(row_t){ .icon = IC_TV, .label = "Send a test picture", .sub = "To see how one comes out", .flags = R_NEXT });
	ui_card_end();
	ui_note("Pictures heard are kept with your photos, on the card if there is one. They come in while you are in another app "
		"too, if the USB port is left on.");
}

static void card_send(int i, void *c);
static void pics_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	photo_id_t last;
	switch (id) {
	case P_SEND: scr_photos_pick("Which photo?", scr_dmtv_send); break;
	case P_ALL: scr_photos_open(NULL); break;
	case P_LAST:
		if (photo_heards(&last))
			scr_photo_open(&last);
		break;
	case P_GOING: scr_dmtv_send(NULL); break;
	case P_CARD: {
		mitem_t it[TC_ALL - 1];
		for (int i = 1; i < TC_ALL; i++)
			it[i - 1] = (mitem_t){ IC_TV, tv_card_name[i], NULL, 0 };
		ui_menu("Which test picture?", NULL, it, TC_ALL - 1, card_send, NULL);
		break;
	}
	default: break;
	}
}

static void pics_show(scr_t *s)
{
	(void)s;
	dm32_watch(DMW_TV);
	if (!live)
		live = malloc(LIVE_BYTES);
}
static void pics_tick(scr_t *s)
{
	looked = photo_heards(NULL);
	static uint32_t seen;
	if (photo_serial() != seen) {
		seen = photo_serial();
		ui_dirty();
	}
	often(s);
}

int dm_pics_new(void) { return photo_heards(NULL) - looked; }
scr_t dm_pics = { .title = "Pictures", .draw = pics_draw, .tap = pics_tap, .tick = pics_tick, .show = pics_show };

// ---- One is sent --------------------------------------------------------------------------------------------------
static scr_t tx;
static photo_id_t pic;
static char line[64], call[TL_CALL_LEN];
static uint8_t card;			// a test picture instead (tvcard.h),
static struct { uint8_t *rgb; int w, h; } made;	// ... as it was last drawn
static const uint8_t *shown(int w, int h)	// what goes out. NULL: it isn't there yet
{
	if (!card)
		return photo_tv(&pic, w, h, line);
	if (!made.rgb || made.w != w || made.h != h) {
		free(made.rgb);
		made.rgb = malloc((size_t)w * (size_t)h * 3);
		made.w = w;
		made.h = h;
		if (made.rgb)
			tv_card(made.rgb, w, h, card, call, line);
	}
	return made.rgb;
}
static void unmade(void)
{
	free(made.rgb);
	made.rgb = NULL;
}
enum { X_MODE = 1, X_GO, X_STOP, X_WHERE };

static void tx_draw(scr_t *s)
{
	(void)s;
	const bool going = dmx_going(T.tx);
	const tv_mode_t *m = &tv_modes[going ? T.tx_mode : cfg.mode];
	char b[96], c[64];
	const int y = ui_y(), h = m->h * TV_SHOW_W / m->w, top = y + 16 + (TV_SHOW_H - h) / 2;
	d_round(UI_SIDE, y, UI_W, FRAME_H, 20, FRAME);
	const uint8_t *rgb = shown(m->w, m->h);
	if (rgb)
		tv_show(UI_MID - TV_SHOW_W / 2, top, rgb, m->w, m->h, rgb);
	else
		d_icon(IC_TV, 64, UI_MID - 32, y + TV_SHOW_H / 2 - 16, FRAME_INK);
	if (going && rgb && T.tx_lines)
		d_fill(UI_MID - TV_SHOW_W / 2 - 8, top + T.tx_line * h / T.tx_lines, TV_SHOW_W + 16, 4, RGB(255, 80, 60));
	ui_space(FRAME_H + 14);
	if (!dm_trouble(false))
		return;
	if (T.state == DMT_CLOSED)
		dm_notice(IC_TV, "Open Tools > SSTV on the DM-32", "It only sends a picture with that screen open.", true);
	else if (T.state == DMT_NONE)
		dm_notice(IC_WARN, "This radio's firmware has no SSTV", "Update Tropo on the DM-32UV.", true);
	ui_card();
	snprintf(b, sizeof(b), "%u x %u, %u min %02u s on the air", m->w, m->h, (unsigned)(m->ms / 60000u), (unsigned)(m->ms / 1000u % 60u));
	ui_row(X_MODE, 0, &(row_t){ .icon = IC_TV, .label = "Mode", .value = m->name, .sub = b,
				    .flags = (uint16_t)(R_NEXT | (going ? R_OFF : 0)) });
	const dm_radio_t *r = &dm_now()->radio;
	dm_mhz_text(c, sizeof(c), r->tx_hz ? r->tx_hz : r->rx_hz);
	ui_row(X_WHERE, 0, &(row_t){ .icon = IC_HANDHELD, .label = r->channel[0] ? r->channel : "On its channel", .value = r->known ? c : "",
				     .sub = r->power[0] ? r->power : NULL, .flags = R_STILL });
	ui_card_end();
	ui_note("The DM-32UV sends it on the FM channel it is on, once that is clear, with its own checks and power. PTT on the radio "
		"stops it. Any SSTV program beside an FM receiver draws it, and so does another Tropo radio.");
}

static void tx_foot(scr_t *s, int y)
{
	(void)s;
	char b[64];
	if (dmx_going(T.tx)) {
		const uint32_t ms = tv_modes[T.tx_mode].ms, left = T.tx_lines ? ms - (uint32_t)((uint64_t)ms * T.tx_line / T.tx_lines) : ms;
		snprintf(b, sizeof(b), "%s", T.tx == DMX_STARTING || T.tx == DMX_LOADING ? "On its way to the radio" : "Waiting for a clear channel");
		if (T.tx == DMX_SENDING)
			snprintf(b, sizeof(b), "Sending: %u s to go", (unsigned)(left / 1000u));
		ui_text(&f28, UI_SIDE, y + 16, UI_W - 170, b, th.fg);
		ui_bar(UI_SIDE, y + 68, UI_W - 170, 18, T.tx_lines ? T.tx_line * 100 / T.tx_lines : 0, th.acc);
		ui_button(X_STOP, 0, UI_SIDE + UI_W - 150, y + 14, 150, 84, IC_NONE, "Stop", B_WARN, false);
		return;
	}
	const bool said = T.tx != DMX_NONE;
	const int w = said ? 190 : UI_W;
	if (said)
		d_wrap(&f24, UI_SIDE, y + 14, UI_W - w - 14, T.tx == DMX_SENT && !T.tx_why[0] ? "Sent" : T.tx_why, T.tx == DMX_SENT ? th.fg : th.warn,
		       3, false, true);
	const tv_mode_t *m = &tv_modes[cfg.mode];
	ui_button(X_GO, 0, UI_SIDE + UI_W - w, y + 14, w, 84, IC_SEND, said ? "Again" : "Send it", B_MAIN,
		  !shown(m->w, m->h) || T.state != DMT_OPEN);
}

static void go(void)
{
	const tv_mode_t *m = &tv_modes[cfg.mode];
	const uint8_t *rgb = shown(m->w, m->h);
	const size_t n = (size_t)m->w * m->h * 3;
	uint8_t *own = rgb ? malloc(n) : NULL;
	if (!rgb)
		return;
	if (!own) {
		ui_toast("There isn't the memory for it now");
		return;
	}
	memcpy(own, rgb, n);
	if (!dm32_tv_send(own, cfg.mode, call))
		ui_toast("The radio can't take one now");
	dm32_tv(&T);
}

static void mode_done(int i, void *c)
{
	(void)c;
	cfg.mode = (uint8_t)i;
	hw_kv_set("dmtv", &cfg, sizeof(cfg));
	dm32_tv_seen();
}

static void tx_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == X_MODE) {
		static char sub[TV_MODES][40];
		static const char *const says[TV_MODES] = { ": quick, and rough", "", ": used everywhere", "", ": used everywhere", "",
							    ": for a weak signal", "", "", ": twice as sharp", ": the sharpest" };
		mitem_t it[TV_MODES];
		for (int i = 0; i < TV_MODES; i++) {
			snprintf(sub[i], sizeof(sub[i]), "%u min %02u s%s", (unsigned)(tv_modes[i].ms / 60000u),
				 (unsigned)(tv_modes[i].ms / 1000u % 60u), says[i]);
			it[i] = (mitem_t){ IC_TV, tv_modes[i].name, sub[i], i == cfg.mode ? MI_ON : 0 };
		}
		ui_menu("Mode", "The receiver finds out by itself which it is.", it, TV_MODES, mode_done, NULL);
	} else if (id == X_GO) {
		go();
	} else if (id == X_STOP) {
		dm32_tv_cancel();
	}
}

static void tx_tick(scr_t *s)
{
	static uint32_t seen;
	if (photo_serial() != seen) {
		seen = photo_serial();
		ui_dirty();
	}
	often(s);
}

static void tx_close(scr_t *s)
{
	(void)s;
	(void)photo_tv(NULL, 0, 0, "");
	tv_show_done();
	unmade();
	dm32_tv_seen();
}
static void tx_show(scr_t *s) { (void)s; dm32_watch(DMW_TV); }

void scr_dmtv_send(const photo_id_t *id)	// NULL: back to the one that is going
{
	cfg_load();
	if (id) {
		card = TC_NONE;
		pic = *id;
		whose(call);
		tv_text(line, sizeof(line), id, call, 308);
	}
	dm32_tv(&T);
	tx = (scr_t){ .title = "Slow scan TV by DM-32", .draw = tx_draw, .tap = tx_tap, .tick = tx_tick, .show = tx_show, .close = tx_close,
		      .foot_h = 112, .foot = tx_foot };
	ui_push(&tx);
}

static void card_send(int i, void *c)
{
	(void)c;
	const uint32_t t = app_time();
	int y, m, d;
	whose(call);
	line[0] = 0;
	if (t) {
		const uint32_t here = t + (uint32_t)(nav_nz_utc_q(t) * 900);
		trk_ymd(here / 86400u, &y, &m, &d);
		snprintf(line, sizeof(line), "%d-%02d-%02d %02u:%02u", y, m, d, (unsigned)(here / 3600u % 24u), (unsigned)(here / 60u % 60u));
	}
	card = (uint8_t)(i + 1);
	unmade();
	scr_dmtv_send(NULL);
}

// ---- Voice --------------------------------------------------------------------------------------------------------
static scr_t say;
static bool down, rec;
enum { Y_TALK = 1, Y_STOP };

static void spoken(const int16_t *pcm, uint32_t n)	// (on the voice task) what was said: to the radio with it
{
	dm_say_t y;
	uint32_t bytes = 0;
	dm32_say(&y);
	uint8_t *d = dm32_say_pack(pcm, n, y.narrow, &bytes);
	if (d)
		dm32_say_send(d, bytes);
	ui_dirty_from_task();
}

static int say_most(const dm_say_t *y)		// seconds: the channel's time-out can be shorter than a recording may be
{
	return y->known && y->longest_s < VOICE_MAX_S ? y->longest_s : (int)VOICE_MAX_S;
}

static void say_draw(scr_t *s)
{
	(void)s;
	dm_say_t y;
	voice_status_t st;
	char b[96], c[64];
	dm32_say(&y);
	voice_status(&st);
	const dm_view_t *v = dm_now();
	const bool ready = v->state == DM_READY, packs = st.state == VS_PACK, going = dmx_going(y.tx) || packs, talking = st.state == VS_REC || down;
	ui_pane(0);
	int t = UI_BODY_Y + 14;
	const int x = UI_SIDE, bx = x + 22, bw = UI_W - 44;
	// where it goes, and whether it can
	d_round(x, t, UI_W, 116, 20, th.card);
	d_icon(IC_HANDHELD, 48, bx, t + 18, th_night ? th.fg : th.acc);
	d_text_fit(&f34b, bx + 66, t + 12, bw - 66, !ready ? "No DM-32 on the cable" : v->radio.channel[0] ? v->radio.channel : "The DM-32", th.fg);
	dm_mhz_text(c, sizeof(c), v->radio.tx_hz ? v->radio.tx_hz : v->radio.rx_hz);
	snprintf(b, sizeof(b), "%s", !ready ? "Plug it into the USB socket" : !y.known ? "Asking the radio" : !y.built ?
		 "Its firmware can't: update Tropo on it" : !y.can ? y.why : "");
	const bool bad = ready && y.known && !y.can;
	if (!b[0])
		snprintf(b, sizeof(b), "%s%s", c, y.busy ? ", somebody is on it" : "");
	d_wrap(&f24, bx + 66, t + 56, bw - 66, b, bad ? th.warn : th.dim, 2, false, true);
	t += 116 + 14;
	// what is going on
	d_round(x, t, UI_W, 170, 20, th.card);
	if (st.state == VS_REC) {
		d_disc((float)bx + 12, (float)t + 38, 12, th.warn);
		d_text(&f34b, bx + 40, t + 16, "Recording", th.fg);
		snprintf(b, sizeof(b), "%u s of %u", (unsigned)(st.rec_ms / 1000u), (unsigned)(st.max_ms / 1000u));
		d_text_r(&f28, bx + bw, t + 20, b, th.dim);
		const int l = st.level[0] > st.level[1] ? st.level[0] : st.level[1];
		ui_bar(bx, t + 78, bw, 26, l, st.clip || l > 90 ? th.warn : th.ok);
		d_text(&f24, bx, t + 120, st.clip ? "Too loud: hold it a little farther away" : "Let go to send it", st.clip ? th.warn : th.dim);
	} else if (going) {
		static const char *const at[] = { "", "To the radio", "To the radio", "Waiting for a clear channel", "On the air", "Its callsign in Morse" };
		d_text_fit(&f34b, bx, t + 16, bw - 140, packs ? "Getting it ready" : at[y.tx < 6 ? y.tx : 0], th.fg);
		snprintf(b, sizeof(b), "%u s of %u", y.said_s, y.total_s);
		if (!packs)
			d_text_r(&f28, bx + bw, t + 20, b, th.dim);
		ui_bar(bx, t + 78, bw, 26, y.total_s ? y.said_s * 100 / y.total_s : 0, th.acc);
		d_text(&f24, bx, t + 120, "PTT on the radio stops it too", th.dim);
	} else {
		const bool said = y.tx != DMX_NONE && y.tx_why[0] && strcmp(y.tx_why, "Stopped");	// (more than that it was)
		d_text_fit(&f34b, bx, t + 16, bw, y.tx == DMX_SENT ? "Sent" : y.tx == DMX_STOPPED ? "Stopped" : y.tx != DMX_NONE ? "It didn't go out" :
			   hw_mic_present() ? "Ready" : "No microphone found", y.tx == DMX_FAILED || !hw_mic_present() ? th.warn : th.fg);
		if (said)
			d_wrap(&f24, bx, t + 66, bw, y.tx_why, th.warn, 3, false, true);
		else if (st.note[0] && st.warn)
			d_wrap(&f24, bx, t + 66, bw, st.note, th.warn, 3, false, true);
		else {
			snprintf(b, sizeof(b), "Up to %d seconds. Once you let go, the radio sends it on FM, then its callsign in Morse.", say_most(&y));
			d_wrap(&f24, bx, t + 66, bw, b, th.dim, 3, false, true);
		}
	}
	t += 170;
	// the talk key: under that, or held sideways to the right of it all
	const int bot = ui_low() - 20;
	ui_pane(1);
	const float r = 146, cx = (float)UI_MID, cy = ui_wide() ? (float)(UI_BODY_Y + ui_low()) / 2 : (float)(t + bot) / 2;
	const bool off = !going && !talking && (!ready || !y.known || !y.can || !hw_mic_present());
	const uint16_t fc = off ? th.line : talking || going ? th.warn : th.acc;
	d_disc(cx, cy, r, fc);
	d_ring(cx, cy, r + 14, 5, d_mix(th.bg, fc, 13));
	d_icon(going ? IC_STOP : IC_MIC, 64, UI_MID - 32, (int)cy - 66, off ? th.dim : th.accfg);
	d_text_c(&f34b, UI_MID, (int)cy + 8, going ? "Stop" : talking ? "Talk" : "Hold to talk", off ? th.dim : th.accfg);
	ui_zone(going ? Y_STOP : Y_TALK, 0, (int)(cx - r), (int)(cy - r), (int)(2 * r), (int)(2 * r), going ? 0 : Z_RAW);
	ui_pane(-1);
}

static void say_press(scr_t *s, int id, int arg, bool on)
{
	(void)s;
	(void)arg;
	char why[56];
	dm_say_t y;
	if (id != Y_TALK)
		return;
	if (!on) {
		if (down && rec)
			voice_rec_stop();
		down = false;
		return;
	}
	dm32_say(&y);
	if (dm_now()->state != DM_READY) {
		ui_toast("There is no DM-32 on the cable");
	} else if (!y.can) {
		ui_toast("%s", y.known && y.why[0] ? y.why : "The radio hasn't said yet that it can");
	} else if (dmx_going(y.tx)) {
		ui_toast("The last one is still going");
	} else if (say_most(&y) < 3) {
		ui_toast("The channel's time-out is too short for it");
	} else if (!voice_rec_raw(spoken, say_most(&y), why, sizeof(why))) {
		ui_toast("%s", why);
	} else {
		dm32_say_seen();
		hw_buzz(25);
		rec = down = true;
	}
}
static void say_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	if (id == Y_STOP)
		dm32_say_cancel();
}
static bool say_key(scr_t *s, const hw_key_t *k)	// the key with the microphone, or the space bar, is the one to hold
{
	dm_say_t y;
	if (k->key != KB_REC && k->key != ' ')
		return false;
	dm32_say(&y);
	if (!k->again && k->down && dmx_going(y.tx))
		dm32_say_cancel();
	else if (!k->again)
		say_press(s, Y_TALK, 0, k->down);
	ui_dirty();
	return true;
}
static void say_tick(scr_t *s)
{
	(void)s;
	static uint32_t t;
	voice_status_t st;
	voice_status(&st);
	if (hw_ms() - t > (st.state == VS_REC ? 100u : 400u)) {
		t = hw_ms();
		ui_dirty();
	}
}
static void say_show(scr_t *s) { (void)s; dm32_watch(DMW_SAY); }
static void say_close(scr_t *s) { (void)s; dm32_say_seen(); }

void dm_say_open(void)
{
	say = (scr_t){ .title = "Voice on FM", .draw = say_draw, .tap = say_tap, .press = say_press, .tick = say_tick, .show = say_show,
		       .close = say_close, .key = say_key, .flags = SCR_PLAIN };
	ui_push(&say);
}

// ---- Behind every screen ------------------------------------------------------------------------------------------
static void has_come(uint8_t *rgb, int w, int h, int mode, bool sent, bool whole)	// (from the cable's task)
{
	(void)whole;
	if (sent)			// what the radio itself sends isn't something it heard
		free(rgb);
	else
		photo_heard(rgb, w, h, tv_modes[mode].name, app_time());
}

void dm_air_start(void) { dm32_tv_got(has_come); }

static void show_last(void)
{
	photo_id_t last;
	if (photo_heards(&last)) {
		looked = photo_heards(NULL);
		scr_photo_open(&last);
	}
}

void dm_air_poll(void)
{
	static uint32_t begun;
	static int heard, lost;
	static bool first = true;
	photo_id_t last;
	dm32_tv(&T);
	const int n = photo_heards(&last);
	if (first) {
		begun = T.begun;
		heard = n;
		first = false;
	}
	if (T.begun != begun) {
		begun = T.begun;
		if (T.coming && !T.rx_sent && !ui_shown(&dm_pics))
			ui_toast("The DM-32 hears a picture: %s", tv_modes[T.rx_mode].name);
	}
	if (n != heard) {
		heard = n;
		if (!ui_shown(&dm_pics)) {
			ui_banner(IC_TV, "A picture from the air", T.last_mode >= 0 ? tv_modes[T.last_mode].name : "", show_last);
			if (P4.buzz)
				hw_buzz(120);
		}
		ui_dirty();
	}
	if (photo_heard_lost() != lost) {
		lost = photo_heard_lost();
		ui_toast("A picture came in, and there is no room to keep it");
	}
	// its page was left with somebody talking: that isn't sent
	if (rec) {
		voice_status_t st;
		voice_status(&st);
		if (ui_top() != &say || ui_asleep()) {
			if (st.talking)
				voice_cancel();
			rec = down = false;
		} else if (!st.talking) {
			rec = false;
		}
	}
	if (live && ui_top() != &dm_pics) {
		free(live);
		live = NULL;
		if (ui_top() != &tx)
			tv_show_done();
	}
}
