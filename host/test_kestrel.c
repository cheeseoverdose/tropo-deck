// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The Kestrel DROP (main/kestrel_parse.c, main/kestrel.c): what it advertises and what its characteristics hold,
// the sentence a reading becomes, and the app's side with the weather module and the APRS beacon under it: a
// Kestrel found and taken, read, shown as the radio's own weather, and sent in the position beacon when wanted.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "kestrel.h"
#include "aprs/ax25.h"
#include "aprs/aprs_fmt.h"

extern uint32_t sim_ms;
extern bool sim_bt_ok;
extern int sim_bt_starts;
void sim_gps(const char *line);
void ui_dirty_from_task(void) {}

static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}

static void nmea(const char *body)
{
	char s[160];
	uint8_t cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (uint8_t)*p;
	snprintf(s, sizeof(s), "$%s*%02X\r\n", body, cs);
	sim_gps(s);
}
// A GPS fix at Hamilton, 40 m up
static void fix(int t)
{
	char b[120];
	snprintf(b, sizeof(b), "GNGGA,2130%02d.00,3747.2200,S,17516.7400,E,1,09,0.9,40.0,M,0.0,M,,", t % 60);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,2130%02d.00,A,3747.2200,S,17516.7400,E,0.0,0.0,201226,,,A", t % 60);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
}

// What the Kestrel advertises: flags, its name, its measurement service
static void advert(bl_adv_t *a, const char *name, bool service)
{
	uint8_t d[62];
	size_t n = 0, nl = strlen(name);
	d[n++] = 2; d[n++] = 0x01; d[n++] = 0x06;
	d[n++] = (uint8_t)(nl + 1); d[n++] = 0x09;
	memcpy(d + n, name, nl);
	n += nl;
	if (service) {
		bl_uuid_t k;
		bl_kestrel_uuid(-1, &k);
		d[n++] = 17; d[n++] = 0x07;
		memcpy(d + n, k.b, 16);
		n += 16;
	}
	memset(a, 0, sizeof(*a));
	bl_adv_parse(d, n, a);
}

// The newest frame this radio queued for the link, as APRS
static bool last_frame(aprs_parsed_t *p, ax25_frame_t *f)
{
	int best = -1;
	for (int i = 0; i < TL_MAX_OUT; i++)
		if (LINK.out[i].used && LINK.out[i].ptype == TL_PT_AX25 && (best < 0 || LINK.out[i].handle > LINK.out[best].handle))
			best = i;
	return best >= 0 && ax25_decode(LINK.out[best].data, LINK.out[best].len, f) && aprs_parse(&f->dst, f->info, f->info_len, p);
}

int main(void)
{
	int32_t v;
	char s[160];
	bl_uuid_t u;
	bl_adv_t a;
	kes_dev_t d;
	kes_status_t st;
	kes_found_t fl[KES_FOUND];
	kesc_wants_t w;
	bl_kestrel_t k, got;
	uint32_t ms;
	weather_t wx;

	// ---- What it sends ------------------------------------------------------------------------------------------
	bl_kestrel_uuid(-1, &u);
	bl_uuid_text(&u, s, sizeof(s));
	check(strcmp(s, "12630000-cc25-497d-9854-9b6c02c77054") == 0, "its measurement service");
	bl_kestrel_uuid(KD_TEMP, &u);
	bl_uuid_text(&u, s, sizeof(s));
	check(strcmp(s, "12630001-cc25-497d-9854-9b6c02c77054") == 0, "... and the temperature's characteristic in it");
	uint8_t t[] = { 0x07, 0xFE, 0x05 }, neg[] = { 0x07, 0xA7, 0xFE }, none[] = { 0x00, 0x12, 0x34 };
	uint8_t da[] = { 0x07, 0x18, 0xFC, 0xFF }, p[] = { 0x07, 0x94, 0x26 };
	check(bl_kestrel_value(t, 3, KD_TEMP, &v) && v == 1534, "a temperature: 15.34 C");
	check(bl_kestrel_value(neg, 3, KD_TEMP, &v) && v == -345, "one below zero: -3.45 C");
	check(!bl_kestrel_value(none, 3, KD_TEMP, &v) && !bl_kestrel_value(t, 2, KD_TEMP, &v), "no reading, or one cut short");
	check(bl_kestrel_value(da, 4, KD_DA, &v) && v == -1000 && bl_kestrel_value(p, 3, KD_PRESS, &v) && v == 9876,
	      "a density altitude of -100.0 m, a pressure of 987.6 hPa");
	memset(&k, 0, sizeof(k));
	k.have[KD_TEMP] = k.have[KD_RH] = k.have[KD_DEW] = k.have[KD_PRESS] = true;
	k.v[KD_TEMP] = 1534;
	k.v[KD_RH] = 6240;
	k.v[KD_DEW] = 821;
	k.v[KD_PRESS] = 9876;
	bl_kestrel_mda(&k, s, sizeof(s));
	check(strcmp(s, "$WIMDA,29.164,I,0.9876,B,15.34,C,,C,62.40,,8.21,C,,T,,M,,N,,M*1A\r\n") == 0, "a reading as the weather sentence");
	advert(&a, "D3 - 241", true);
	check(strcmp(a.name, "D3 - 241") == 0 && a.nsvc == 1 && bl_is_kestrel(&a), "its advert: the name and the service say Kestrel");
	advert(&a, "D3 - 241", false);
	check(bl_is_kestrel(&a), "the name alone says so too");
	advert(&a, "Headphones", false);
	check(!bl_is_kestrel(&a), "something else isn't one");

	// ---- The app's side -----------------------------------------------------------------------------------------
	settings_load();
	S.radio_on = true;
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	S.beacon_text[0] = 0;
	radio_start();
	aprs_start();
	navigate_init(hw_ms());
	weather_init();
	kestrel_init();
	kestrel_dev(&d);
	kestrel_status(&st);
	check(kestrel_available() && !d.on && !d.known && st.state == KS_OFF && strcmp(st.text, "Off") == 0, "as it comes: off");
	check(sim_bt_starts == 0, "Bluetooth isn't started while the Kestrel is off");
	check(!kestrel_reading(&got, &ms) && !weather_local(&wx, hw_ms()), "no reading, no weather of the radio's own");
	kestrel_set_on(true);
	check(sim_bt_starts == 1 && kestrel_available(), "turning the Kestrel on starts it");
	kestrel_set_on(false);
	kestrel_set_on(true);
	kestrel_find(true);
	kestrel_find(false);
	check(sim_bt_starts == 1, "and it is started once only");
	kestrel_status(&st);
	kesc_wants(&w);
	check(st.state == KS_NONE && strstr(st.text, "Looking for a Kestrel") && w.dev.on && !w.dev.known && !w.forget,
	      "turned on with none chosen: looking for one");
	const uint8_t phones[6] = { 1, 2, 3, 4, 5, 6 }, kes1[6] = { 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6 }, kes2[6] = { 9, 8, 7, 6, 5, 4 };
	advert(&a, "Headphones", false);
	kesc_heard(phones, 0, -40, &a);
	kestrel_dev(&d);
	check(!d.known && kestrel_found(fl, KES_FOUND) == 1 && !fl[0].kestrel, "something else heard: listed, not taken");
	advert(&a, "D3 - 241", true);
	kesc_heard(kes1, 1, -71, &a);
	kestrel_dev(&d);
	kesc_wants(&w);
	check(d.known && memcmp(d.addr, kes1, 6) == 0 && d.addr_type == 1 && strcmp(d.name, "D3 - 241") == 0 && w.dev.known,
	      "the first Kestrel heard is taken, by its address and name");
	check(kestrel_found(fl, KES_FOUND) == 2 && fl[0].kestrel && fl[0].rssi == -71 && strcmp(fl[1].name, "Headphones") == 0,
	      "the Find list: Kestrels first");
	kesc_state(KS_READY, "Reading it every 15 s");
	kesc_reading(&k);
	kestrel_status(&st);
	check(st.state == KS_READY && st.ms != 0 && kestrel_reading(&got, &ms) && got.v[KD_TEMP] == 1534 && ms == st.ms,
	      "the stack's words and its reading are kept");
	check(weather_local(&wx, hw_ms()) && wx.temp_c10 == 153 && wx.rh10 == 624 && wx.press_hpa10 == 9876,
	      "the reading is the radio's own weather: 15.3 C, 62.4 %, 987.6 hPa");

	// in the position beacon, when that is wanted
	fix(10);
	sim_ms += 1000;
	fix(11);
	aprs_parsed_t ap;
	ax25_frame_t fr;
	aprs_wx_report_t rep;
	aprs_beacon_now();
	check(last_frame(&ap, &fr) && ap.has_pos && !aprs_parse_weather(&ap, &rep), "a beacon without the weather, as before");
	kestrel_set_send_wx(true);
	sim_ms += 1000;
	aprs_beacon_now();
	bool has = last_frame(&ap, &fr) && aprs_parse_weather(&ap, &rep);
	check(has && rep.temp_c10 == 153 && rep.rh10 == 620, "wanted: the beacon carries 15.3 C and 62 %");
	// 987.6 hPa at 40 m is about 992.4 at sea level
	check(has && rep.baro_hpa10 > 9900 && rep.baro_hpa10 < 9950, "... and the pressure reduced to sea level by the GPS's height");
	if (has)
		printf("  the beacon's comment: \"%.*s\"\n", (int)ap.text_len, ap.text);
	sim_ms += WEATHER_STALE_MS + 1000;
	fix(12);
	aprs_beacon_now();
	check(last_frame(&ap, &fr) && !aprs_parse_weather(&ap, &rep) && !weather_local(&wx, hw_ms()),
	      "a reading ten minutes old is no longer sent, nor shown as the radio's own");
	kesc_reading(&k);
	check(weather_local(&wx, hw_ms()), "a new one counts again");

	// another Kestrel taken from the list; forgetting; off
	kestrel_find(true);
	kesc_wants(&w);
	check(w.find, "Find asks the stack to look for everything");
	advert(&a, "D3 - 241", true);
	kesc_heard(kes1, 1, -72, &a);
	advert(&a, "D3 - 777", true);
	kesc_heard(kes2, 1, -60, &a);
	check(kestrel_found(fl, KES_FOUND) == 2 && memcmp(fl[0].addr, kes2, 6) == 0 && memcmp(fl[1].addr, kes1, 6) == 0,
	      "a nearer Kestrel heads the list (the headphones, not heard for ten minutes, have left it)");
	kestrel_take(&fl[0]);
	kestrel_dev(&d);
	kesc_wants(&w);
	check(memcmp(d.addr, kes2, 6) == 0 && strcmp(d.name, "D3 - 777") == 0 && w.forget, "taken: the one before is let go");
	kesc_wants(&w);
	check(!w.forget, "... once");
	kestrel_find(false);
	sim_ms += 31000;
	check(kestrel_found(fl, KES_FOUND) == 0, "what hasn't been heard for half a minute leaves the list");
	kestrel_forget();
	kestrel_dev(&d);
	kesc_wants(&w);
	kestrel_status(&st);
	check(!d.known && d.on && w.forget && st.state == KS_NONE, "forgotten: looking for any Kestrel again");
	kesc_reading(&k);
	kestrel_set_on(false);
	kestrel_status(&st);
	check(st.state == KS_OFF && !weather_local(&wx, hw_ms()), "off: its reading is no longer the radio's weather");

	// kept across a restart; no Bluetooth
	kestrel_set_on(true);
	advert(&a, "D3 - 241", true);
	kesc_heard(kes1, 1, -70, &a);
	kestrel_init();
	kestrel_dev(&d);
	check(d.on && d.known && memcmp(d.addr, kes1, 6) == 0 && kestrel_send_wx(), "the Kestrel and its settings are kept");
	check(sim_bt_starts == 2, "a radio switched on with the Kestrel on starts Bluetooth itself");
	sim_bt_ok = false;
	kestrel_init();
	kestrel_status(&st);
	check(!kestrel_available() && strcmp(st.text, "Bluetooth didn't start") == 0, "Bluetooth that didn't start is said");
	kestrel_set_on(false);
	kestrel_init();
	kestrel_status(&st);
	check(sim_bt_starts == 3 && kestrel_available() && strcmp(st.text, "Off") == 0, "off, it isn't tried at all");
	kestrel_find(true);
	kestrel_status(&st);
	check(sim_bt_starts == 4 && !kestrel_available(), "a search for one tries it, and says when it didn't start");
	kestrel_find(false);
	kestrel_set_on(true);
	// the Find list never outgrows its room
	sim_bt_ok = true;
	kestrel_init();
	for (int i = 0; i < 40; i++) {
		uint8_t ad[6] = { (uint8_t)i, 1, 1, 1, 1, 1 };
		advert(&a, "Thing", false);
		sim_ms += 10;
		kesc_heard(ad, 0, (int8_t)(-90 + i), &a);
	}
	check(kestrel_found(fl, KES_FOUND) == KES_FOUND && fl[0].rssi == -51, "forty devices about: the newest sixteen, strongest first");

	printf("kestrel: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
