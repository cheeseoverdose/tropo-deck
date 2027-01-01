// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Saving power on the T-Display P4, as far as it goes into the chip (p4.h; what is saved when is in battery.c). Each way
// has a net under it, since it can't be known beforehand that it works on every board: the first few times it is written
// down in flash that it is being tried, and after that in a memory that a crash leaves alone. A radio that starts up and
// finds that it stopped in the middle of one doesn't do that one again, until it is allowed to on the Battery page.
#include "hw_p4_priv.h"
#include "../app.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include <string.h>

static const char *TAG = "power";
#define KEEP_MAGIC	0x54503453u
#define SURE		4		// after so many times that went well it isn't written down any more
#define CRASHES		2		// once can be anything else

static RTC_NOINIT_ATTR struct { uint32_t magic, in; } keep;	// what was going on when it crashed
static struct {
	uint8_t good[SAVE_N], crashes[SAVE_N];
	uint8_t going, bad;		// a bit for each
} st;
static bool ready;

static void save(void) { hw_kv_set("save", &st, sizeof(st)); }

void p4_power_init(void)
{
	if (!hw_kv_get("save", &st, sizeof(st)))
		memset(&st, 0, sizeof(st));
	esp_reset_reason_t r = esp_reset_reason();
	bool crash = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT ||
		r == ESP_RST_CPU_LOCKUP;
	// (told to start again: by a tablet or a computer that has just written it, or opens the cable, or by itself)
	const bool told = r == ESP_RST_USB || r == ESP_RST_JTAG || r == ESP_RST_SW;
	bool said = st.going != 0;
	uint32_t in = crash && keep.magic == KEEP_MAGIC ? keep.in : 0;
	if (!told)
		st.bad |= st.going;		// one of its first times, and it never came back from it
	st.going = 0;
	for (int i = 0; i < SAVE_N; i++)
		if (in >> i & 1) {
			said = true;
			if (++st.crashes[i] >= CRASHES)
				st.bad |= (uint8_t)(1u << i);
		}
	if (said)
		save();
	if (crash || st.bad)
		ESP_LOGW(TAG, "started by %d, in the middle of %lx; not used: %x", r, (unsigned long)in, st.bad);
	keep.magic = KEEP_MAGIC;
	keep.in = 0;
	ready = true;
}

bool hw_save_ok(int what) { return ready && !(st.bad >> what & 1); }

void hw_save_again(int what)
{
	st.bad &= (uint8_t)~(1u << what);
	st.crashes[what] = 0;
	st.good[what] = 0;
	save();
}

void hw_save_try(int what, int how)
{
	uint8_t bit = (uint8_t)(1u << what);
	if (how == TRY_ON) {
		keep.in |= bit;
		if (st.good[what] < SURE) {
			st.going |= bit;
			save();
		}
		return;
	}
	if (st.going & bit) {
		st.going &= (uint8_t)~bit;
		st.good[what]++;
		save();
	}
	if (how == TRY_OFF)
		keep.in &= ~(uint32_t)bit;
}

// ---- The processor's speed -----------------------------------------------------------------------------------------
// With the screen on its electronics keep the processor at 360 MHz. With it off, ESP-IDF may let it fall to a quarter of
// that whenever there is nothing to do: any task that runs has all of it again. Its other clocks stay as they are at 90
// MHz, so the buses don't notice
#define FULL_MHZ	CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#define REST_MHZ	90
static esp_pm_lock_handle_t burst;

void hw_slow(bool on)
{
	static bool is, fine;
	static uint32_t since;
	if (on && is && !fine && hw_ms() - since > 5000u) {	// it has gone on like that for a while: it works
		fine = true;
		hw_save_try(SAVE_SLOW, TRY_FINE);
	}
	if (on == is || (on && !hw_save_ok(SAVE_SLOW)))
		return;
	if (on)
		hw_save_try(SAVE_SLOW, TRY_ON);
	const esp_pm_config_t c = { .max_freq_mhz = FULL_MHZ, .min_freq_mhz = on ? REST_MHZ : FULL_MHZ,
				    .light_sleep_enable = false };
	esp_err_t e = esp_pm_configure(&c);
	if (e != ESP_OK)
		ESP_LOGW(TAG, "%s: %s", on ? "slower" : "full speed", esp_err_to_name(e));
	is = on;
	fine = false;
	since = hw_ms();
	if (!on)
		hw_save_try(SAVE_SLOW, TRY_OFF);
}

void hw_busy(bool on)
{
	static bool is;
	if (!burst && esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "burst", &burst) != ESP_OK)
		burst = NULL;
	if (!burst || on == is)
		return;
	is = on;
	if (on)
		esp_pm_lock_acquire(burst);
	else
		esp_pm_lock_release(burst);
}

// ---- Switched off --------------------------------------------------------------------------------------------------
// Nothing but the switch at its battery cuts the chip's own supply, so off is the chip's deepest sleep with nothing that
// wakes it, and all else on the board as quiet as it goes: as LilyGO's own example for this board does it. The supply of
// all those parts (XL_POWER_N) has to stay on here, so each of them sleeps, or is held in its reset. Its Reset button
// starts it again, and so does what puts a new program on it by the cable. From the screens' loop (app_off)
void hw_power_off(void)
{
	radio_sleep();			// (on its own task; asked for a second ago already, see board_off)
	hw_cam(false);
	hw_motion_on(MOTION_OFF);	// (the input task sees to it)
	hw_screen_on(false);
	p4_audio_stop();
	p4_sd_stop();
	for (int i = 0; i < 30 && !radio_asleep(); i++)
		hw_delay_ms(100);
	static const struct { uint8_t pin; bool high; } quiet[] = {
		{ XL_TOUCH_RST_N, false }, { XL_LCD_RST_N, false }, { XL_GPS_WAKE, false }, { XL_RADIO_RST_N, false },
		{ XL_ETH_RST_N, false }, { XL_AUDIO, false }, { XL_SD_N, true }, { XL_C6_EN, false },
	};
	for (unsigned i = 0; i < sizeof(quiet) / sizeof(quiet[0]); i++)
		xl_set(quiet[i].pin, quiet[i].high);
	ESP_LOGI(TAG, "switched off%s", radio_asleep() ? "" : ", its radio in reset");
	esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
	esp_deep_sleep_start();
}
