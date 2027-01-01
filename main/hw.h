// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
//
// The hardware as the rest of the firmware sees it. hw_tdeck.c is the LilyGO T-Deck and T-Deck Plus,
// tbeam/hw_tbeam1w.c the LilyGO T-Beam 1W (built with KD_TBEAM1W=1), tbeam/hw_supreme.c the LilyGO T-Beam Supreme
// (built with KD_SUPREME=1 as well: the 1W's small screen, two buttons and screens on another board and band),
// relay/hw_t3s3.c the LilyGO T3-S3 as a relay (built with KD_RELAY=1 as well: as small a screen, one button, no GPS);
// host/hw_host.c stands in for any of them so the screens can be drawn and tested on a computer.
#ifndef HW_H
#define HW_H

#include <stdint.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define EXT_BSS EXT_RAM_BSS_ATTR	// a big buffer only tasks use: in PSRAM, internal RAM kept for DMA and stacks
#else
#define EXT_BSS
#endif
#include <stdbool.h>
#include <stddef.h>

#ifndef KD_TBEAM1W
#define KD_TBEAM1W 0			// the board: main/CMakeLists.txt sets it from main/Kconfig.projbuild
#endif

#ifndef KD_SUPREME
#define KD_SUPREME 0			// ... the T-Beam Supreme, which sets KD_TBEAM1W too: a T-Beam's screens
#endif

#ifndef KD_RELAY
#define KD_RELAY 0			// ... the T3-S3 as a relay, which sets KD_TBEAM1W too: a screen as small
#endif

#ifndef CONFIG_KD_EMULATOR
#define CONFIG_KD_EMULATOR 0		// built for Espressif's emulator (host/emulator.py), which has the chip and hardly anything around it
#endif

// A T-Beam's two buttons, as they are marked on the board: the first is next and, held, OK; the other back
#if KD_SUPREME
#define BTN_A "BOOT"
#define BTN_B "PWR"
#else
#define BTN_A "IO17"
#define BTN_B "BOOT"
#endif

#if KD_TBEAM1W
#define OLED_W 128
#define OLED_H 64
#else
#define LCD_W 320
#define LCD_H 240
#endif

// Keys: printable characters as themselves, the rest from 0x100
enum {
	K_NONE = 0,
	K_ENTER = 0x0D,			// keyboard Enter (also OK)
	K_BKSP = 0x08,			// keyboard Backspace (also Back)
	K_UP = 0x100, K_DOWN, K_LEFT, K_RIGHT,
	K_OK,				// trackball press; a T-Beam's first button held (BTN_A)
	K_MENU,				// trackball held, or the $ key
	K_BACK,				// Backspace outside a text field; a T-Beam's other button held (BTN_B)
	K_NEXT,				// a T-Beam's first button pressed: next, down, more
	K_PREV,				// a T-Beam's other button pressed: previous, up, less
};

void hw_init(void);
uint32_t hw_ms(void);
// A moment that was set for later (hw_ms() and so much) is still to come. The clock turns over after 49.7 days: one that was never
// set, or that was weeks ago, isn't to come, as half of the clock's turn would have it
static inline bool ms_ahead(uint32_t now, uint32_t at) { return at - now - 1u < 86400000u; }
uint32_t hw_rand(void);
void hw_delay_ms(uint32_t ms);

#if KD_TBEAM1W
// Display: the 128 x 64 SH1106 OLED, a byte a pixel (0 dark, 1 lit), pushed whole
uint8_t *hw_oled_fb(void);
void hw_oled_flush(void);
void hw_oled_on(bool on);		// off: the panel sleeps (its contents kept)
bool hw_oled_is_on(void);
void hw_oled_contrast(uint8_t level);	// 0 .. 255
void hw_oled_flip(bool flip);		// turned 180 degrees
#else
// Display: a 320 x 240 RGB565 frame (native byte order) pushed whole
uint16_t *hw_fb(void);
void hw_flush(void);
void hw_backlight(uint8_t level);	// 0 off .. 16 brightest
void hw_kb_light(uint8_t level);	// keyboard backlight, 0 off .. 255
// Off: both lights out and the panel asleep. On again: with the next hw_flush, so that what comes up is a new picture, and with the
// lights as they were set last, meanwhile too
void hw_screen_on(bool on);
#endif

// Input: the next key, or K_NONE
int hw_key(void);
#if !KD_TBEAM1W
// The touch screen, which not every T-Deck has: whether there is one, and the next thing a finger did on it (false: nothing
// more). They wait their turn, so a quick tap while the screen is being drawn isn't lost
typedef struct {
	uint32_t ms;			// when (hw_ms)
	int16_t x, y;
	bool on;			// it is there, at x, y; or it has gone
} hw_touch_t;
bool hw_touch_there(void);
bool hw_touch(hw_touch_t *t);
// The ball as it is rolled, for a screen that moves with it: how many steps of it one way and the other (right and down are more), and
// when. A key (K_UP ...) is two of them. While they are asked for this way (hw_roll_on) it gives no such keys
typedef struct {
	uint32_t ms;
	int8_t dx, dy;
} hw_roll_t;
void hw_roll_on(bool on);
bool hw_roll(hw_roll_t *r);
#endif

// Power
int hw_battery_mv(void);
int hw_battery_pct(void);		// -1 unknown
void hw_power_off(void);
// ---- Room in the flash for a second program beside the one that runs (hw_prog.c; renew.h) --------------------------------
uint32_t hw_prog_room(void);			// how large it may be. 0: the flash was laid out for one alone
bool hw_prog_erase(uint32_t at, uint32_t n);	// of that room: whole sectors of 4 KB
bool hw_prog_write(uint32_t at, const void *p, uint32_t n);
bool hw_prog_next(void);			// it is what starts next, on trial. False: it isn't whole, and nothing has changed
bool hw_prog_trial(void);			// the one that runs is on trial: after a crash the one before it starts again
void hw_prog_good(void);			// ... and isn't any more
uint32_t hw_prog_layout(void);			// the CRC-32 of the flash's table of its parts
void hw_restart(void);

// Storage: the microSD card mounted at hw_sd_root(), and a FAT partition in flash at hw_flash_root()
bool hw_sd_ok(void);
#if !KD_TBEAM1W
// A card that can be read is in it: one that was there at the start (hw_sd_ok: then everything is kept on it), or one that was put in
// since, which has the maps alone until the next start. And with none: why, in a few words
bool hw_sd_there(void);
const char *hw_sd_why(void);
#endif
const char *hw_sd_root(void);
const char *hw_flash_root(void);
uint64_t hw_sd_free(void);

// GPS (built into the T-Deck Plus and the T-Beam, or on the T-Deck's Grove port): bytes as they come
bool hw_gps_present(void);
int hw_gps_read(char *buf, int max);
void hw_gps_write(const char *s);
const char *hw_gps_name(void);		// which one it is: "u-blox M10 SPG 5.10", "L76K"; "" while it is being looked for, or there is none
// What it says of its fix beside its sentences, where it does (the Supreme's u-blox): how far off its place may be, decimeters;
// its speed north and east, and how far off that may be, cm/s. Of this second or the one before. False: it says none of it
typedef struct {
	uint16_t acc_dm;
	int16_t vn, ve;
	uint16_t v_acc;
} hw_gps_sure_t;
#if KD_SUPREME
bool hw_gps_sure(hw_gps_sure_t *s);
#else
static inline bool hw_gps_sure(hw_gps_sure_t *s) { (void)s; return false; }
#endif

// Speaker (the T-Beam has none: its LED blinks instead)
void hw_beep(int hz, int ms);
// The Morse key's contact, closed: the T-Beam's IO17 button or the T-Deck's trackball press, and so a key wired
// from that pin to ground (docs/cw.md). Read by the radio task every few milliseconds in CW mode, and by the
// T-Deck's Voice screen, where it is the talk key. (With the T-Deck's screen out a press is neither: it puts that on)
bool hw_cw_key(void);

#if !KD_TBEAM1W
// The T-Deck's microphone, and its speaker as a stream, for voice memos (voice.h, docs/voice.md). Both run at
// 16 kHz and have one user at a time, the voice task
bool hw_mic_present(void);		// the microphone's converter answered at start-up
// Turns the microphone on. gain: its amplifier's step, 0 (0 dB) to 14 (37.5 dB). False: none, or it didn't start
bool hw_mic_start(uint8_t gain);
// What it heard since the last call: up to max pairs of samples (the two inputs its converter sends, one after the
// other: the board has more than one microphone, and which two these are is the board's business), waiting
// timeout_ms at most. Returns the pairs
int hw_mic_read(int16_t *pairs, int max, uint32_t timeout_ms);
void hw_mic_stop(void);
// The speaker for speech: begin, write samples as it takes them (returns how many it took within timeout_ms), end
// (what was written plays out first). A beep that comes meanwhile isn't sounded. False: it is busy with a beep
bool hw_spk_begin(void);
int hw_spk_write(const int16_t *pcm, int n, uint32_t timeout_ms);
void hw_spk_end(void);
#endif

// The radio's front end, around what radio.c does with the SX1262. HW_RF_RX before it listens, HW_RF_TX before it
// keys, HW_RF_OFF when the radio is turned off: the T-Beam 1W switches its LNA (on only to receive) and runs its fan.
enum { HW_RF_OFF, HW_RF_RX, HW_RF_TX };
void hw_rf_mode(int mode);
// The SX1262's power setting for an output power the user chose (the T-Beam 1W's amplifier adds about 10 dB)
int8_t hw_rf_drive_dbm(int8_t out_dbm);
// The output powers the user may choose, dBm
int8_t hw_rf_min_dbm(void);
int8_t hw_rf_max_dbm(void);
// False while the transmitter is too hot to key (the T-Beam 1W's amplifier, by its temperature sensor)
bool hw_rf_tx_ok(void);

#if KD_TBEAM1W
int hw_pa_temp_c10(void);		// the amplifier's temperature, 0.1 degree C; INT16_MIN unknown (none on a Supreme)
bool hw_fan_on(void);
void hw_led(bool on);
#endif
#if KD_SUPREME
bool hw_usb_power(void);		// 5 V on the USB socket
bool hw_charging(void);			// ... and its 18650 taking charge
// The USB socket's other end is a tablet or a computer that runs on a battery of its own: the 18650 isn't charged from
// it, until the plug comes out or this is taken back
void hw_spare_usb(bool on);
bool hw_gps_southpan(void);		// it took the settings for SouthPAN's corrections
bool hw_motion_there(void);		// its motion sensor answers (what it says is still.h's still_body)
#endif
#if KD_SUPREME || KD_RELAY || !KD_TBEAM1W
uint64_t hw_chip_id(void);		// this ESP32's own number
#endif

// One lock for the shared state (navigation, weather, messages, settings) between the UI, GPS and radio tasks
void app_lock(void);
void app_unlock(void);

// Settings store (NVS on the radio, a file on the host): a blob by key
bool hw_kv_get(const char *key, void *buf, size_t len);
bool hw_kv_set(const char *key, const void *buf, size_t len);

#endif
