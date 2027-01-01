// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The radio's hardware on a computer (the T-Deck's, or the T-Beam's with KD_TBEAM1W=1, or the T-Beam Supreme's with
// KD_SUPREME=1 as well, or the relay's with KD_RELAY=1): a frame in RAM, keys from a script, a fake GPS, settings in RAM
#include "hw.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#if KD_TBEAM1W
static uint8_t ofb[OLED_W * OLED_H];
static bool oled_on = true;
uint8_t *hw_oled_fb(void) { return ofb; }
void hw_oled_flush(void) {}
void hw_oled_on(bool on) { oled_on = on; }
bool hw_oled_is_on(void) { return oled_on; }
void hw_oled_contrast(uint8_t level) { (void)level; }
void hw_oled_flip(bool flip) { (void)flip; }
int sim_pa_c10 = 312;
bool hw_fan_on(void) { return false; }
bool sim_led;
void hw_led(bool on) { sim_led = on; }
void hw_rf_mode(int mode) { (void)mode; }
#if KD_RELAY
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }
int sim_bat_mv = 3910;		// 0: none in it
int hw_battery_mv(void) { return sim_bat_mv; }
int hw_battery_pct(void) { return sim_bat_mv ? 67 : -1; }
uint64_t sim_chip = 0xA1B2C3D4E5F6ull;
uint64_t hw_chip_id(void) { return sim_chip; }
#elif KD_SUPREME
int hw_battery_pct(void) { return 67; }
int hw_pa_temp_c10(void) { return INT16_MIN; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }
int hw_battery_mv(void) { return 3910; }
bool sim_spare;		// what the tablet's end of the cable asked for
bool hw_usb_power(void) { return true; }
bool hw_charging(void) { return !sim_spare; }
void hw_spare_usb(bool on) { sim_spare = on; }
bool hw_gps_southpan(void) { return true; }
bool sim_sure;			// it says how sure it is
hw_gps_sure_t sim_sure_of;
bool hw_gps_sure(hw_gps_sure_t *s) { *s = sim_sure_of; return sim_sure; }
bool hw_motion_there(void) { return true; }
uint64_t sim_chip = 0xA1B2C3D4E5F6ull;
uint64_t hw_chip_id(void) { return sim_chip; }
#else
int hw_battery_pct(void) { return 67; }
int hw_pa_temp_c10(void) { return sim_pa_c10; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return (int8_t)(out_dbm - 10); }
int8_t hw_rf_min_dbm(void) { return 1; }
int8_t hw_rf_max_dbm(void) { return 32; }
bool hw_rf_tx_ok(void) { return sim_pa_c10 < 700; }
int hw_battery_mv(void) { return 7820; }
#endif
#else
static uint16_t fb[LCD_W * LCD_H];
uint16_t *hw_fb(void) { return fb; }
void hw_flush(void) {}
uint8_t sim_light, sim_kb_light;
bool sim_screen_off;
void hw_backlight(uint8_t l) { sim_light = l; }
void hw_kb_light(uint8_t l) { sim_kb_light = l; }
void hw_screen_on(bool on) { sim_screen_off = !on; }
uint64_t sim_chip = 0xA1B2C3D4E5F6ull;
uint64_t hw_chip_id(void) { return sim_chip; }
void hw_rf_mode(int mode) { (void)mode; }
int8_t hw_rf_drive_dbm(int8_t out_dbm) { return out_dbm; }
int8_t hw_rf_min_dbm(void) { return -9; }
int8_t hw_rf_max_dbm(void) { return 22; }
bool hw_rf_tx_ok(void) { return true; }
int hw_battery_mv(void) { return 3910; }
int hw_battery_pct(void) { return 67; }
#endif
static int keys[256], kh, kt;
uint32_t sim_ms = 1000;
const char *sim_sd = "/tmp/sdtest", *sim_flash = "/tmp";	// where its card is, and its own flash
bool sim_sd_out;		// there is no card
int sim_beeps;
static char gpsbuf[4096];
static int gpslen;

void hw_init(void) {}
uint32_t sim_ms_step;	// a test's slow computer: every look at the clock finds it this much later
uint32_t hw_ms(void) { sim_ms += sim_ms_step; return sim_ms; }
uint32_t hw_rand(void) { return (uint32_t)rand(); }
void hw_delay_ms(uint32_t ms) { sim_ms += ms; }
void sim_key(int k) { keys[kh++ & 255] = k; }
int hw_key(void) { return kt == kh ? K_NONE : keys[kt++ & 255]; }
#if !KD_TBEAM1W
bool sim_touch_there;	// its touch screen, and what a finger does on it
static hw_touch_t touches[32];
static int ntouch, touch_next;
void sim_finger(bool on, int x, int y)
{
	if (ntouch < 32)
		touches[ntouch++] = (hw_touch_t){ .ms = sim_ms, .x = (int16_t)x, .y = (int16_t)y, .on = on };
}
static hw_roll_t rolls[64];		// the ball, step by step
static int nrolls, rolls_got;
static bool rolls_on;
void sim_roll(int dx, int dy)
{
	if (rolls_on && nrolls < 64)
		rolls[nrolls++] = (hw_roll_t){ .ms = sim_ms, .dx = (int8_t)dx, .dy = (int8_t)dy };
	else			// two steps are a key where they aren't asked for
		for (int i = 0; i < (abs(dx) + abs(dy)) / 2; i++)
			sim_key(dx > 0 ? K_RIGHT : dx < 0 ? K_LEFT : dy > 0 ? K_DOWN : K_UP);
}
void hw_roll_on(bool on)
{
	if (on != rolls_on)
		nrolls = rolls_got = 0;
	rolls_on = on;
}
bool hw_roll(hw_roll_t *r)
{
	if (rolls_got == nrolls) {
		nrolls = rolls_got = 0;
		return false;
	}
	*r = rolls[rolls_got++];
	return true;
}

bool hw_touch_there(void) { return sim_touch_there; }
bool hw_touch(hw_touch_t *t)
{
	if (touch_next >= ntouch) {
		touch_next = ntouch = 0;
		return false;
	}
	*t = touches[touch_next++];
	return sim_touch_there;
}
#endif
int sim_gone;			// so many times it was switched off
void hw_power_off(void) { sim_gone++; }
// The flash's room for a second program (main/renew.h): as flash is, emptied in whole sectors, and written once
uint32_t sim_room = 0x17E000, sim_layout = 0xC0FFEE01;
uint8_t *sim_prog;
bool sim_prog_fails, sim_prog_whole = true, sim_trial;
int sim_erases, sim_restarts;
#define ROOM ((sim_room + 4095u) & ~4095u)
uint32_t hw_prog_room(void) { return sim_room; }
bool hw_prog_erase(uint32_t at, uint32_t n)
{
	if (!sim_prog && (sim_prog = malloc(0x200000)))
		memset(sim_prog, 0, 0x200000);
	if (at % 4096 || n % 4096 || !n || at + n > ROOM || sim_prog_fails)
		return false;
	memset(sim_prog + at, 0xFF, n);
	sim_erases++;
	return true;
}
bool hw_prog_write(uint32_t at, const void *p, uint32_t n)
{
	if (!sim_prog || at + n > sim_room || sim_prog_fails)
		return false;
	for (uint32_t i = 0; i < n; i++)
		sim_prog[at + i] &= ((const uint8_t *)p)[i];
	return true;
}
bool hw_prog_next(void) { return sim_prog_whole; }
bool hw_prog_trial(void) { return sim_trial; }
void hw_prog_good(void) { sim_trial = false; }
uint32_t hw_prog_layout(void) { const char *l = getenv("SIM_LAYOUT"); return l ? (uint32_t)strtoul(l, NULL, 16) : sim_layout; }	// (a real image's, for a tablet that sends one)
void hw_restart(void) { sim_restarts++; }
bool hw_sd_ok(void) { return !sim_sd_out; }
#if !KD_TBEAM1W
const char *sim_sd_why = "none in it";
bool hw_sd_there(void) { return !sim_sd_out; }
const char *hw_sd_why(void) { return sim_sd_out ? sim_sd_why : ""; }
#endif
const char *hw_sd_root(void) { return sim_sd; }
const char *hw_flash_root(void) { return sim_flash; }
uint64_t hw_sd_free(void) { return 28000000000ull; }
bool sim_no_gps;		// there is none in it
bool hw_gps_present(void) { return !KD_RELAY && !sim_no_gps; }
const char *hw_gps_name(void) { return hw_gps_present() ? "u-blox M10 SPG 5.10" : ""; }
void sim_gps(const char *line)
{
	int n = (int)strlen(line);
	if (gpslen + n < (int)sizeof(gpsbuf)) {
		memcpy(gpsbuf + gpslen, line, (size_t)n);
		gpslen += n;
	}
}
int hw_gps_read(char *buf, int max)
{
	int n = gpslen < max ? gpslen : max;
	memcpy(buf, gpsbuf, (size_t)n);
	memmove(gpsbuf, gpsbuf + n, (size_t)(gpslen - n));
	gpslen -= n;
	return n;
}
char sim_gps_told[100];		// what was last said to it
void hw_gps_write(const char *s) { snprintf(sim_gps_told, sizeof(sim_gps_told), "%s", s); }
void hw_beep(int hz, int ms) { (void)hz; (void)ms; sim_beeps++; }
bool sim_cw_key;
#if KD_TBEAM1W
bool hw_cw_key(void) { return sim_cw_key; }
#else
bool hw_cw_key(void) { return sim_cw_key && !sim_screen_off; }	// (and, on the T-Deck, not before it has been let go: hw_tdeck.c)
#endif
void app_lock(void) {}
void app_unlock(void) {}

#if !KD_TBEAM1W
// The T-Deck's microphone and speaker. The microphone hears what a test gives it (pairs of samples at 16 kHz) and
// silence after that, at the pace of the clock; the speaker is a ring that empties at 16 kHz and keeps what it was
// sent for the test to look at
const int16_t *sim_mic;
int sim_mic_pairs;
bool sim_mic_fitted = true, sim_mic_fails;
uint8_t sim_mic_gain;
int sim_mic_starts;	// how many times it was turned on
int sim_mic_dead;	// this many turnings-on from now, its converter sends one value over and over (-1: always)
static int mic_at;
static bool mic_on, mic_dead;
bool sim_mic_on(void) { return mic_on; }
bool hw_mic_present(void) { return sim_mic_fitted; }
bool hw_mic_start(uint8_t gain)
{
	if (!sim_mic_fitted || sim_mic_fails || mic_on)
		return false;
	mic_on = true;
	mic_dead = sim_mic_dead != 0;
	if (sim_mic_dead > 0)
		sim_mic_dead--;
	else
		mic_at = 0;	// what a test gives it to hear is heard by the converter that works
	sim_mic_gain = gain;
	sim_mic_starts++;
	return true;
}
int hw_mic_read(int16_t *pairs, int max, uint32_t timeout_ms)
{
	(void)timeout_ms;
	if (!mic_on)
		return 0;
	sim_ms += (uint32_t)max / 16u;
	if (mic_dead) {
		for (int i = 0; i < 2 * max; i++)
			pairs[i] = -5;
		return max;
	}
	int n = sim_mic_pairs - mic_at < max ? sim_mic_pairs - mic_at : max;
	if (n < 0)
		n = 0;
	if (n)
		memcpy(pairs, sim_mic + 2 * mic_at, sizeof(int16_t) * 2 * (size_t)n);
	// past what the test gave it, a room with nothing in it: a converter that works still isn't silent to the last bit
	for (int i = n; i < max; i++) {
		pairs[2 * i] = (int16_t)((mic_at + i) % 3 - 1);
		pairs[2 * i + 1] = (int16_t)((mic_at + i) % 5 == 0);
	}
	mic_at += n;
	return max;
}
void hw_mic_stop(void) { mic_on = false; }

#define SIM_SPK_RING 2880	// 180 ms, as the T-Deck's
int16_t sim_spk[16000 * 70];
int sim_spk_n, sim_spk_dry, sim_spk_begins;
bool sim_spk_busy;
static bool spk_on;
static int spk_fill;
static uint32_t spk_t;
bool sim_spk_on(void) { return spk_on; }
static void spk_run(void)
{
	int gone = (int)(sim_ms - spk_t) * 16;
	spk_t = sim_ms;
	if (gone > spk_fill && spk_fill > 0)
		sim_spk_dry++;	// it ran dry: a gap in what is heard
	spk_fill = gone > spk_fill ? 0 : spk_fill - gone;
}
bool hw_spk_begin(void)
{
	if (sim_spk_busy || spk_on)
		return false;
	spk_on = true;
	spk_fill = 0;
	spk_t = sim_ms;
	sim_spk_begins++;
	return true;
}
int hw_spk_write(const int16_t *pcm, int n, uint32_t timeout_ms)
{
	if (!spk_on)
		return 0;
	spk_run();
	int room = SIM_SPK_RING - spk_fill;
	if (room < n && timeout_ms) {	// waits for room, as long as it may
		uint32_t need = (uint32_t)(n - room + 15) / 16u;
		sim_ms += need < timeout_ms ? need : timeout_ms;
		spk_fill -= (int)(sim_ms - spk_t) * 16;	// it is full, so none of this is a gap
		spk_t = sim_ms;
		room = SIM_SPK_RING - spk_fill;
	}
	// It plays whatever it is given; what a test can look at afterwards is the first 70 s since it emptied sim_spk_n
	int take = n < room ? n : room, keep = (int)(sizeof(sim_spk) / sizeof(sim_spk[0])) - sim_spk_n;
	if (keep > take)
		keep = take;
	memcpy(sim_spk + sim_spk_n, pcm, sizeof(int16_t) * (size_t)keep);
	sim_spk_n += keep;
	spk_fill += take;
	return take;
}
void hw_spk_end(void)
{
	sim_ms += (uint32_t)spk_fill / 16u + 1u;	// what is in it plays out
	spk_fill = 0;
	spk_on = false;
}
#endif

#define KVS 20
static struct { char key[16]; uint8_t data[8192]; size_t len; } kv[KVS];
const char *sim_kv;		// a folder to keep them in, for a program that is to be switched off and on (cable_sim.c)
static FILE *kv_file(const char *key, const char *how)
{
	char p[300];
	snprintf(p, sizeof(p), "%s/kv-%s", sim_kv, key);
	return fopen(p, how);
}
bool hw_kv_get(const char *key, void *buf, size_t len)
{
	for (int i = 0; i < KVS; i++)
		if (kv[i].len == len && strcmp(kv[i].key, key) == 0) {
			memcpy(buf, kv[i].data, len);
			return true;
		}
	FILE *f = sim_kv ? kv_file(key, "rb") : NULL;
	if (f) {
		uint8_t b[sizeof(kv[0].data) + 1];
		const size_t n = fread(b, 1, sizeof(b), f);
		fclose(f);
		if (n == len)
			memcpy(buf, b, len);
		return n == len;
	}
	return false;
}
bool hw_kv_set(const char *key, const void *buf, size_t len)
{
	FILE *f = sim_kv ? kv_file(key, "wb") : NULL;
	if (f) {
		fwrite(buf, 1, len, f);
		fclose(f);
	}
	for (int i = 0; i < KVS; i++)
		if (kv[i].len == 0 || strcmp(kv[i].key, key) == 0) {
			if (len > sizeof(kv[i].data))
				return false;
			snprintf(kv[i].key, sizeof(kv[i].key), "%s", key);
			memcpy(kv[i].data, buf, len);
			kv[i].len = len;
			return true;
		}
	return false;
}
