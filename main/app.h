// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// The shared state and the services behind the screens. Lock with app_lock() around anything another task changes.
#ifndef APP_H
#define APP_H

#include <stdint.h>
#include <stdbool.h>
#include "hw.h"
#include "sky.h"
#include "tl_link.h"
#include "navigate/navigate.h"
#include "weather/weather.h"
#include "wspr.h"

#if KD_RELAY
#define APP_NAME "Tropo Relay"	// the T3-S3's (relay/)
#elif KD_TBEAM1W
#define APP_NAME "Tropo Beam"	// the T-Beams' builds
#else
#define APP_NAME "Tropo Deck"
#endif
#define APP_VERSION "0.1"

// The owner's rule for every Tropo radio: nothing is on the air longer than this, whatever it is. One file's bursts
// add up to it at most (companion.h), a WSPR transmission is inside it, and the radio task ends any transmission
// that reaches it (radio.c)
#define APP_AIR_MAX_MS 150000u
#define APP_AIR_MAX_TEXT "2 min 30 s"

// ---- Settings (saved in NVS) ----------------------------------------------------------------------------------------
enum { BAND_433, BAND_868, BAND_915 };
typedef struct {
	uint16_t version;
	char call[8];			// the base callsign, typed by the user on the radio ("" until then)
	uint8_t ssid;			// 0..15
	uint32_t freq_hz;		// the channel the T-Deck and the DM-32UVs share
	int8_t power_dbm;		// -9 .. 22
	uint8_t calling;		// one of calling_levels: TL_L_SHARED, TL_L_LORA7, or a weak-signal one
	uint8_t top;			// the fastest level to use
	uint8_t band;			// which T-Deck: BAND_433, or one with the radio for 868 and 915 MHz (app_deck)
	int16_t trim_cppm;		// frequency correction, 0.01 ppm (positive: the radio runs high, so tune lower)
	bool radio_on;
	uint8_t beacon_min;		// position beacon every N minutes, 0 off
	char beacon_text[36];
	uint8_t brightness;		// 1..16
	uint8_t kb_light;		// 0..255
	bool night;
	uint8_t aprs_wx;		// weather from APRS stations: 0 off, 1 all, 2 own callsign
	bool beep_msg;			// a tone for each new message
} settings_t;
extern settings_t S;
void settings_load(void);
void settings_save(void);
void app_mycall(char out[TL_CALL_LEN]);	// "ZL1ABC-7", or "" when not set
bool app_bench(void);			// an 868/915 MHz T-Deck tried on 70 cm: at next to no power only
uint8_t app_wx_mode(void);		// S.aprs_wx as weather_set_sources takes it
void app_navigate_init(void);		// where you've been, waypoints and courses, and where the stations heard have been
void app_where(nav_view_t *v);		// navigate_view, and on a relay, which has no GPS, where it was said to stand
void app_wx_sources(void);		// the weather module's sources: the Kestrel DROP when it is on, APRS as set
bool app_send_wx(void);			// the instrument's weather goes in this radio's position beacons (kestrel.h)

// ---- The band -----------------------------------------------------------------------------------------------------
// 864 to 928 MHz, or 70 cm. A T-Beam's firmware is for the one radio that is on its board; the T-Deck's is for either kind of T-Deck,
// and goes by what somebody said that it is, as nothing on the board tells
#if KD_TBEAM1W
#define BAND_900 (KD_SUPREME || KD_RELAY)
#else
#define BAND_900 (S.band != BAND_433 && S.freq_hz >= 600000000u)
#endif
// A DM-32UV is a 2 m and 70 cm radio: only a radio in 70 cm shares a channel with one
#define BAND_HAS_DM32 (!BAND_900)
// WSPR's frequency is one of the 70 cm band's (wspr.h). HAS_WSPR: this firmware has it at all
#define BAND_HAS_WSPR (!BAND_900)
#define HAS_WSPR (!KD_SUPREME && !KD_RELAY)
// Its USB socket answers a tablet or a computer (cable.h)
#define HAS_CABLE (KD_SUPREME || KD_RELAY || !KD_TBEAM1W)

#if !KD_TBEAM1W
// Which T-Deck it is: LilyGO sells it with a radio for 433 MHz or with one for 868 and 915 MHz. It is asked at the first start (scr_deck_ask).
// DECK_BENCH: one of the second kind on 70 cm all the same, to be tried beside a DM-32UV: at -9 dBm, as its filters aren't for that band
enum { DECK_433, DECK_900, DECK_BENCH, DECK_N };
extern const char *const deck_names[DECK_N];
int app_deck(void);
void app_set_deck(int which);		// on to that band's own channel and calling level, unless it is that already
// What is the T-Deck's own to keep, apart from the settings that every board has
enum { TABLET_NONE, TABLET_KEEP, TABLET_DONT };
typedef struct {
	uint8_t version;
	bool asked;			// somebody has said which T-Deck it is
	uint8_t tablet;			// TABLET_NONE: no tablet or Pi has been on its cable yet. TABLET_KEEP: what comes is kept for it while it is away
} deck_t;
extern deck_t D;
void deck_save(void);
#endif

// ---- The link's channel and calling level, as the radio screens offer them ----------------------------------------
// The channel: any frequency the board works on, with New Zealand's band plan's own (NZART's 2 m / 70 cm band plan)
// offered first. Every radio on the link has to be on the same one
//
// With the 868/915 MHz radio its channels are in the two bands New Zealand has there: 864 to 868 MHz, which anybody may
// use without a licence (RSM's general licence for short range devices: up to 1 W radiated, and 4 W for digital modes),
// and 915 to 928 MHz, the amateurs' 33 cm band (shared with short range devices at 1 W). What comes with a T-Beam Supreme
// is an 868 aerial, so that is where it starts. Each end is 250 kHz inside the band: the widest level is 450 kHz.
// 868 to 870 MHz is left out: 2 mW is all that is allowed there
//
// A relay stays where nobody needs a licence: in an amateur band a repeater has to have one of its own (RSM's general licence for radio
// amateurs leaves repeaters out)
#define FREQ_900_HZ 865000000u
#define FREQ_70CM_HZ 432650000u
#define FREQ_DEFAULT_HZ (BAND_900 ? FREQ_900_HZ : FREQ_70CM_HZ)
#define FREQ_MIN (BAND_900 ? 864250000u : 430000000u)
#define FREQ_MAX (KD_RELAY ? 867750000u : BAND_900 ? 927750000u : 440000000u)
#define FREQ_GAP_FROM (BAND_900 ? 867750000u : FREQ_MAX)	// nothing between these two
#define FREQ_GAP_TO (BAND_900 && !KD_RELAY ? 915250000u : FREQ_MAX)
#define FREQ_RANGE_TEXT (KD_RELAY ? "864.25 to 867.75 MHz" : BAND_900 ? "864.25 to 867.75 or 915.25 to 927.75 MHz" : "430 to 440 MHz")
#define FREQ_RANGE_TAG (KD_RELAY ? "864.25-867.75" : BAND_900 ? "864.25-867.75, 915.25-927.75" : "430 to 440 MHz")
static inline bool freq_ok(uint32_t hz)
{
	return hz >= FREQ_MIN && hz <= FREQ_MAX && (hz <= FREQ_GAP_FROM || hz >= FREQ_GAP_TO);
}
typedef struct {
	uint32_t hz;
	const char *what;		// what the band plan keeps it for: 23 characters at most (a T-Deck row holds it)
	const char *tag;		// ... in a word or two, for a small screen
} freq_spot_t;
#define FREQ_SPOTS 5
extern const freq_spot_t freq_plan[2][FREQ_SPOTS];	// 70 cm's, and the other's
#define freq_spots (freq_plan[BAND_900 ? 1 : 0])	// the default first
const freq_spot_t *freq_spot(uint32_t hz);	// the band plan's entry for hz, or NULL
void fmt_freq_mhz(char *b, int n, uint32_t hz);	// "432.650", "432.5625"
// The calling levels (tl_calling_ok), slowest last. Only the first, the shared one, is heard by a DM-32UV: where none can be, it
// isn't offered, as LoRa SF7 is as fast and gets through 13 dB further down
#define CALLING_MAX 6
#define CALLING_N (BAND_HAS_DM32 ? 6 : 5)
extern const uint8_t calling_all[CALLING_MAX];
#define calling_levels (calling_all + (BAND_HAS_DM32 ? 0 : 1))
int calling_index(uint8_t level);		// its place in calling_levels (0 for one that isn't there)
const char *calling_name(uint8_t level);	// "Weak signal: LoRa SF11 (no DM-32UV)", or without the last where none can be
const char *calling_short(uint8_t level);	// "LoRa 11 (weak)"
#define CALLING_NO_DM32 "DM-32UVs can't hear this level"
const char *top_note(uint8_t level);		// a reminder for a wide level chosen as the fastest, or NULL
#define CALLING_DEFAULT (calling_levels[0])	// the one a radio starts on

// ---- Time ---------------------------------------------------------------------------------------------------------
uint32_t app_time(void);		// seconds since 2000-01-01 UTC, 0 until the GPS has given it
void app_off_soon(void);			// switched off a second from now, from any task: what a tablet asked it by is answered first
void app_off_poll(void);			// from the main loop
void app_off(void);				// ... and at once, from there: what isn't in flash yet goes there first. It doesn't come back from this
void app_restart(void);				// the same, but that it starts again
void app_set_time(uint32_t t);
bool app_time_ms(uint32_t *t, uint32_t *ms);	// ... and the milliseconds into that second; false until it is known
// The time from a phone's clock (milliseconds of Unix time), for a radio whose GPS has no fix. True: taken
bool app_time_from_phone(uint64_t unix_ms);
void app_local(uint32_t t, int *h, int *m);	// New Zealand time (summer time by itself)
void app_fmt_time(uint32_t t, char *buf, int n);	// "14:05"
void app_fmt_ago(uint32_t t, char *buf, int n);	// "5 min ago"

// ---- GPS ----------------------------------------------------------------------------------------------------------
typedef struct {
	bool present;			// a GPS is fitted
	bool fix;
	uint8_t sats;
	uint16_t hdop10;
	uint32_t last_ms;		// the last sentence
	bool still;			// the radio sits still (still.h): it gives one place, and no speed
	uint32_t began_ms;		// since when it has been listened to
	uint32_t first_ms;		// how long the first fix took from there, 0: there has been none yet
	uint32_t held_ms;		// since when it has had the one that it has
} gps_state_t;
extern gps_state_t G;
void gps_start(void);
void gps_poll(void);			// reads what came in (its own task on the T-Deck)
// For the GPS page: the satellites that it hears now, and how it stands in words
void gps_sky(sky_t *out);
typedef struct {
	const char *word;		// "3D fix", "Looking", "Not heard"
	const char *why;		// while there is no fix: what it takes, in a sentence or two; "" with one
	uint16_t off_dm;		// how far off the place may be, 0: it can't be told
	bool off_own;			// ... the GPS says so itself; else it is worked out from how the satellites stand
	int heard, used;		// satellites
	const char *good;		// how good the dilution is: "good", "fair", "poor"; "" unknown
} gps_words_t;
void gps_words(const sky_t *k, gps_words_t *w);
char *gps_json(void);			// all of that for a tablet's page (docs/cable.md, BOARD): the caller frees it

// ---- Radio --------------------------------------------------------------------------------------------------------
enum { RADIO_OFF, RADIO_IDLE, RADIO_RX, RADIO_TX };
typedef struct {
	bool present;			// the SX1262 answered
	uint8_t state;			// RADIO_*
	int16_t last_rssi, noise;
	uint8_t last_level;
	uint32_t tx_count, rx_count, bad_count;
	uint32_t keyed_ms;		// this transmission so far
	uint32_t air_ms;		// everything sent since start-up
	uint32_t last_rx_ms;		// when a header was last heard on the link (0: never)
	uint8_t wspr_sym;		// a WSPR transmission going: the symbol being sent, 1..162 (0: none)
	uint32_t wspr_count;		// WSPR transmissions sent whole since start-up
	char err[32];
#if KD_RELAY
	uint32_t beat;			// its task runs: this goes on
	uint32_t again;			// so often the chip had to be set up once more
#endif
} radio_state_t;
extern radio_state_t R;
extern tl_link_t LINK;			// lock before use
void radio_start(void);			// its own task
void radio_reconfigure(void);		// after a settings change
// Queues a message on the link (locks inside); returns its handle or -1
int radio_send(const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable);
// A WSPR transmission for the radio task to send (wspr_svc.c builds it): a bare carrier stepped through the tones.
// The link hears nothing while it goes (110.6 s)
typedef struct {
	uint8_t sym[WSPR_SYMBOLS];
	uint32_t start_ms;		// hw_ms() when the first symbol starts
	uint32_t hz;			// the middle of the four tones
	int8_t power_dbm;		// output power
	int16_t drift_hz;		// the carrier is moved by this much, evenly, from the first symbol to the last
} wspr_job_t;
bool radio_wspr(const wspr_job_t *job);	// false: one is waiting or going
void radio_wspr_cancel(void);		// the one waiting isn't sent; the one going stops at its next symbol

// ---- APRS over the link: messages, stations, positions, weather ------------------------------------------------
#define MSG_TEXT 67
enum { MSG_IN = 1, MSG_ACKED = 2, MSG_FAILED = 4, MSG_READ = 8, MSG_SENT = 16, MSG_REJ = 32,
       MSG_NOTE = 64,		// not an APRS message: a line about a text or a file that came over the link
       MSG_ALL = 128 };		// to everyone, not to one station
// Who a message to everyone is to, on the air and in the list. Such a one has no number and nobody answers it: it is sent three
// times, and whoever has it already passes the others over. QST and CQ are read as the same, and so are APRS's bulletins (BLN1)
#define MSG_EVERYONE "ALL"
typedef struct {
	uint32_t time;			// app_time(), or 0
	uint32_t ms;			// hw_ms() when stored
	char peer[TL_CALL_LEN];		// who it's from (in) or to (out); to everyone: MSG_EVERYONE (out), and still who it's from (in)
	char text[MSG_TEXT + 1];
	char msgno[6];
	uint8_t flags;
	uint8_t tries;
	uint32_t next_ms;		// out, waiting for an ack: when to send it again
} msg_t;

#define MSG_MAX 200
int msg_count(void);
const msg_t *msg_at(int i);		// 0 the newest
int msg_unread(void);
bool msg_to_all(const char *to);	// ALL, QST or CQ: everyone
bool msg_in_thread(const msg_t *m, const char *peer);	// it is one of those with that station; peer MSG_EVERYONE: of those to everyone
void msg_mark_read(const char *peer);
bool msg_send(const char *to, const char *text);
void msg_delete_all(void);
void msg_mark_one(int i);		// read; and gone (lock around these and the look that found i)
void msg_delete_one(int i);

#define STA_MAX 32
typedef struct {
	char call[TL_CALL_LEN];
	uint32_t ms, time;
	bool pos;
	int32_t lat, lon;
	uint16_t course, speed_kmh;
	char sym[3];
	char comment[44];
	int16_t rssi;
	uint8_t top;			// its top level: TL_L_SHARED for a DM-32UV
	bool wx;
	int16_t temp_c10;
	uint16_t rh10, baro_hpa10;
} station_t;
int sta_count(void);
const station_t *sta_at(int i);		// most recently heard first

void aprs_start(void);
void aprs_poll(void);			// retries and beacons; called from the UI loop
void aprs_beacon_now(void);
const char *aprs_waits(void);		// NULL: what is sent goes out. Else what it waits for, or a position by hand can't go for
typedef struct {			// this radio's own position beacons
	uint32_t ms;			// hw_ms() when the last one was handed to the link (0: none yet)
	int handle;			// ... the link's number for it
	bool timer;			// ... by itself, not asked for
	uint32_t sent, failed;		// since the start
	char info[120];			// what it said
} beacon_state_t;
extern beacon_state_t BCN;
// From the radio task: a message off the link (copied)
void aprs_on_deliver(const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		     uint8_t level, int rssi);
void aprs_on_status(int handle, int state, uint32_t done, uint32_t total, uint8_t level);

// ---- Maps ---------------------------------------------------------------------------------------------------------
bool map_ready(void);			// a tile pack is on the card (topo, aerial, the world)
const char *map_missing(void);		// ... and with none: what is missing, for the map
const char *map_info(void);		// the topo pack's info line
const char *map_aerial_info(void);	// the aerial pack's
const char *map_world_info(void);	// and the world's
bool map_toggle_layer(void);		// topo <-> aerial photos (a toast says which, or what's missing)
const char *map_layer_name(void);

void ui_dirty_from_task(void);

// ---- Screens ------------------------------------------------------------------------------------------------------
void screens_start(void);		// the Home screen
bool map_card(const char *root);		// a card has come: its maps, and the names over them. False: no maps on it
int map_names(void);			// the names over the map: 1 shown, 0 hidden, -1 none on the card
void map_names_toggle(void);
void map_night_toggle(void);	// the night colors (S.night), everywhere, or the day's again
void scr_map_open(bool heard);		// heard: the APRS map, with the stations heard on it
void scr_map_show_station(const char *call);	// the APRS map on a station heard, picked
void scr_nav_menu(void);
void scr_messages_open(void);
void scr_compose(const char *to);
void scr_stations_open(void);
void scr_settings_open(void);
void scr_radio_open(void);
void scr_pointer_open(void);
void scr_waypoints_open(void);
void scr_weather_open(void);
void scr_about_open(void);
void scr_controls_open(void);		// how the controls work (the T-Deck)
void scr_messages_poll(void);		// from the main loop: a new message puts the screen on, and says who it is from
void scr_controls_first(void);		// ... before anything else, the first time
void scr_station_open(const char *call);	// what can be done with a station heard
void scr_deck_ask(void);		// which T-Deck this is (app_deck): once, at the first start
void scr_phone_open(void);		// the phone app: the radio's own Wi-Fi (the T-Deck; the T-Beam has its Wi-Fi screen)
void scr_wspr_open(void);		// the WSPR beacon
void scr_cw_open(void);			// CW: on while its screen is open
void scr_kestrel_open(void);		// the Kestrel DROP over Bluetooth (the T-Deck)
void scr_voice_open(void);		// voice memos (the T-Deck: it has the microphone and the speaker)
void scr_voice_to(const char *call);	// ... for a station
void scr_extra_poll(void);		// from the main loop
void scr_chat_open(void);		// Tropo Chat: the board for every Tropo device on the same Wi-Fi (the T-Deck: scr_chat.c)
void scr_wifi_open(void);		// ... and that Wi-Fi (net.h)
void scr_chat_poll(void);		// from the main loop

// Formatting
void fmt_dist(char *b, int n, uint32_t m);	// "850 m", "12.4 km"
uint32_t app_way(int32_t lat0, int32_t lon0, int32_t lat, int32_t lon, uint16_t *deg);	// how far it is in meters, and which way one sets off: anywhere
void fmt_bearing(char *b, int n, uint16_t deg);	// "291°" or "291°M"
void fmt_latlon(char *b, int n, int32_t lat, int32_t lon);

#endif
