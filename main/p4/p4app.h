// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the T-Display P4's screens share: its own settings, and the ways from one screen to another
#ifndef P4APP_H
#define P4APP_H

#include "../app.h"
#include "../dm32.h"
#include "photo.h"
#include "ui.h"

// ---- This board's own settings (saved under their own key, apart from settings_t) ----------------------------------
enum { KEYER_STRAIGHT, KEYER_IAMBIC_A, KEYER_IAMBIC_B, KEYER_N };
// What is drawn over the map; MAPS_SEA: the map is the sea floor, not the topo map or the photos; and MAPS_DEEP: it is the sea
// floor in 3D (deep.h), which only the GPS and maps app has
enum { MAPS_STATIONS = 1, MAPS_WAYPOINTS = 2, MAPS_TRACK = 4, MAPS_NO_PHOTOS = 8, MAPS_SEA = 16, MAPS_DEEP = 32 };
enum { SAVER_LOW, SAVER_ALWAYS, SAVER_NEVER, SAVER_N };		// when the battery saver is at work: below 20%, ..
enum { TURNS_HELD, TURNS_UP, TURNS_SIDE, TURNS_N };	// how the screens are drawn: as the radio is held, always upright, always sideways
enum { TABLET_NONE, TABLET_KEEP, TABLET_DONT };		// none has been on the USB cable yet; what comes while it is away is kept for it, or isn't
typedef struct {
	uint16_t version;
	uint16_t sleep_s;		// the screen sleeps this long after the last touch; 0 never
	uint8_t ext_antenna;		// the radio is on the MMCX1 socket, not the antenna inside
	uint8_t buzz;			// the motor runs for a message
	uint8_t keyer, swap;		// CW: KEYER_*, and dot and dash the other way round
	uint8_t tone_vol;		// CW's tone in the speaker, 0 off .. 10
	uint8_t map_show;		// MAPS_*
	uint16_t tone_hz;
	int16_t turn;			// the compass turned by this many degrees (0, 90, 180, 270)
	int16_t off[3];			// what the board itself adds to the magnetic field, 0.1 microtesla
	uint8_t calibrated;
	int32_t lat, lon;		// where the map was last on you, for the next start
	// ... and since version 2:
	uint8_t saver;			// SAVER_*
	uint8_t gps_stays;		// the GPS runs on when the screen goes off, whether anything needs it or not
	uint16_t bat_mah;		// how much the battery holds; 0: what LilyGO's does
	// ... and since version 3:
	uint8_t turns;			// TURNS_*
	uint8_t side;			// D_LEFT or D_RIGHT, the way it was last held sideways; 0: not yet
	uint8_t kb_light;		// LilyGO's keyboard: how bright its light is, 1 (off) to 11; 0: it hasn't been set
	uint8_t kb_side;		// ... and D_LEFT or D_RIGHT, the way the P4 lies on it, once that has been felt; 0: not yet
	// ... and since version 4:
	uint8_t tablet;			// TABLET_*
	uint8_t dm32_always;		// the DM-32UV's app is there without its cable too
	uint8_t spare[2];
} p4_cfg_t;
extern p4_cfg_t P4;
void p4_load(void);
void p4_save(void);
void p4_poll(void);			// from the main loop: what each screen that closed has to turn off, new messages, the clock

int kb_light_set(void);			// how bright LilyGO's keyboard is to be: 0 off .. 10
// What the choices of a setting are: the i-th one's name, and in v its number. NULL: there are no more
const char *p4_sleep_option(int i, int *v);
const char *p4_turns_option(int i, int *v);
const char *p4_saver_option(int i, int *v);

// For another task: fn is run on the screens' task, which the settings and all that is drawn belong to, between two of its passes;
// this waits until it has been. Never with the app's lock held
void p4_on_ui(void (*fn)(void *arg), void *arg);

// ---- Power (battery.c) --------------------------------------------------------------------------------------------
void power_poll(void);			// what isn't wanted is turned off, and what is is turned on again
bool power_feels(void);			// it has to be known whether the radio is moved (MOTION_FEEL)
bool saver_on(void);			// the battery saver is at work: half the light, a screen that is off sooner
int p4_sleep_s(void);			// how long the screen stays on as things are, seconds; 0 for ever
uint8_t p4_backlight_level(void);	// how bright it is, likewise
void p4_sleep_menu(void);		// a sheet to set it (settings.c)

// The antenna switch as it is set now, and changing it: to the socket only after a yes, since sending into a socket
// with nothing on it can kill the transmitter
void p4_antenna(void);
void p4_antenna_ask(void);

// ---- The screens --------------------------------------------------------------------------------------------------
extern scr_t scr_home, scr_map, scr_nav, scr_msgs, scr_stas;	// the tabs' (Tropo complete's)
extern scr_t scr_radio_home, scr_gps_home;			// the homes of the 433 radio's app and of GPS and maps'

// ---- The apps (launch.c) ------------------------------------------------------------------------------------------
// Tropo complete, as it always was; and three that each do one of its jobs: the radio inside, the DM-32UV on the USB
// socket, and where you are. The start screen picks one; from any of them it is a touch, or a hold on the top bar, away
void apps_start(void);			// once the screens have started: the start screen, and the ways back to it
void apps_open(void);			// to the start screen
extern const ui_app_t app_radio, app_maps, app_dm32, app_tides, app_web, app_picker;
// The web browser's (webscr.c)
extern scr_t scr_web;
void web_poll(void);			// from the main loop
bool web_make_room(void);		// before much memory is asked for, by any task: what the browser has of it is given back, if it isn't up. Waits for that
void *web_or_give(size_t n);		// malloc, by any task, of much: what the browser has behind another app is given back for it
void web_line(char *b, size_t n, bool *hot);	// what the start screen says of it
// The DM-32UV's (dmscr.c)
bool dm32_app_up(void);			// its app is the one that is up
bool dm32_app_linked(void);		// the USB port and the link are on: its app is up, or they are left on
bool dm32_app_ready(void);		// ... and the radio answers on its cable
bool dm32_app_cable(void);		// ... and there is something in the port
bool dm32_shows(void);			// what the P4 has for it is there: something is in its socket, or was when that was last looked at; or always
void dm32_app_boot(void);		// once the screens have started: the port and the link, if they are left on
void dm32_app_line(char *b, size_t n, bool *hot);	// what the start screen says of it, "" with the port off
extern scr_t scr_tides, scr_tide_days, scr_tide_places;	// the tides' three tabs (tides.c)
void scr_tides_open(void);
void tides_line(char *b, size_t n, bool brief, char *where, size_t nw);	// what comes next, for a button: "High at 14:32, Whitianga"; brief: "High 14:32".
					// where isn't NULL: the place goes there, or nothing where there isn't one
void dm32_app_poll(void);		// from the main loop
// The radio is on: switched on in Settings, and not held off for a DM-32UV on its cable (dmscr.c). What to say if not
static inline bool p4_radio_on(void) { return S.radio_on && !radio_parked(); }
static inline const char *p4_radio_off(void) { return !R.present ? "The radio chip wasn't found" : radio_parked() ? "The radio is held off for the DM-32" : "The radio is off"; }
void p4_beacon(void);			// this place goes out on the radio inside, or why it doesn't is said (home.c)
void dm32_task_start(void);		// the cable's own task, which only calls dm32_step (p4_main.c; the tests step it)
void map_layers_menu(void);			// a sheet of the packs on the card, and of what is drawn over them
void scr_map_station(const char *call);		// the map on a station heard, picked
void scr_map_wpt(uint16_t number);		// ... on a waypoint
void scr_wpt_open(uint16_t number);		// a waypoint's page
void scr_thread_open(const char *peer);		// the messages with a station
void scr_station_open(const char *call);	// a station's page
void scr_trip_open(void);
void scr_gps_open(void);			// how the GPS does, and its satellites (gpsscr.c)
void gps_line(char *b, size_t n);		// ... in a line: "3D fix, 14 satellites"
void scr_courses_open(void);
void scr_compass_open(void);			// calibrating the compass
void scr_hardware_open(void);
void scr_battery_open(void);
void scr_camera_open(const char *to);		// to: a station the photo is for, or NULL
void scr_photos_open(const char *to);		// ... one of them is chosen for
void scr_photos_pick(const char *title, void (*cb)(const photo_id_t *id));	// ... or for something else: cb has it
void scr_photo_open(const photo_id_t *id);	// one photo
void scr_photo_for(const char *to);		// a sheet: take one, or choose one, for a station
void scr_photo_send(const photo_id_t *id, const char *to);
void scr_sstv_open(const photo_id_t *id);	// slow scan TV by the P4's own radio
void scr_dmtv_send(const photo_id_t *id);	// ... and by the DM-32UV on its cable (dmair.c)
#define DM_WAYS 2				// ... and as data through it (dmdata.c): over DMR, over the 70 cm link
const char *dm_data_way(int way, char *to, size_t n);	// what that is called, and to whom it goes; NULL: it isn't on
void scr_dmdata_send(int way, const photo_id_t *id);
bool dm_mail_photo(char *sub, size_t n);	// ... and in an email (dmmailscr.c): what is said of that. False: mail isn't set up, or can't have one now
void dm_mail_with(const photo_id_t *id);	// into the one that is being written
// Its picture on a page: rgb, w x h of it (w 320 or 640), 400 wide. key: another one is another picture, NULL: draw it anew
#define TV_SHOW_W 400
#define TV_SHOW_H 320
void tv_show(int x, int y, const uint8_t *rgb, int w, int h, const void *key);
void tv_show_done(void);
void tv_text(char *b, size_t n, const photo_id_t *id, const char *me, int room);	// the line along its top: whose, and when it was taken
void scr_map_photo(const photo_id_t *id);	// the map where it was taken, picked
// A day of a DM-32UV's track over whatever map is up, all of it on the screen, until it is taken off there. p: from malloc, the
// map's to free (NULL: it is taken off)
void scr_map_day(dm_pt_t *p, int n, const char *whose, const char *name);
const dm_pt_t *map_day(int *n);			// the one that is on it
// The stations a DM-32UV on the cable hears by packet, for the map (dmheard.c): with the P4's own on it
enum { DMH_DIRECT, DMH_DIGI, DMH_NET };	// heard with nothing in between, through a digipeater, from the internet by an iGate
#define DM_NO_COURSE 0xFFFF
typedef struct {
	char call[10];			// or an object's name
	uint8_t kind, icon, how;
	bool old;			// nothing from it for half an hour
	uint16_t course;		// it moves, that way; DM_NO_COURSE
	int32_t lat, lon;
} dm_mark_t;
#define DM_MARKS_MAX 120
int dm_heard_marks(dm_mark_t *m, int max);
uint32_t dm_heard_serial(void);		// moves when one of them is heard, moves or goes
int dm_heard_way(const char *call, int kind, int32_t (*at)[2], int max);	// where it has been
bool dm_heard_lines(const char *call, int kind, const nav_view_t *v, char *line, size_t n, char *more, size_t m);	// what the map says of it
void dm_heard_page(const char *call, int kind);
void dm_thread_open(const char *call);		// the messages with a station, by the DM-32UV
void scr_map_heard(const char *call, int kind);	// the map on one of them, picked; NULL: on all of them
void scr_map_spot(int32_t lat, int32_t lon, const char *name);	// the map on a place that isn't this radio's, named
void scr_map_within(int32_t lat, int32_t lon, float m, const char *name);	// ... with a ring round it, so many metres wide each way
// A sheet of the stations heard, and a callsign to type. now: the one it is now, or NULL. cb: the one chosen
void scr_choose_station(const char *title, const char *now, void (*cb)(const char *call));
bool cam_make_room(void);			// what has much memory gives it back for the camera. False: in a moment
void scr_star_open(void);			// where this is, by the stars (starscr.c)
void star_poll(void);
bool star_dark(void);			// its camera looks just now: nothing is to shine
void photos_poll(void);
void scr_tablet_open(void);			// a tablet with Tropo Tab on the USB cable, with this as its radio (tablet.c)
void tablet_line(char *b, size_t n);		// ... how that is, for a row that opens the page
void tablet_poll(void);
void card_poll(void);				// a card put in or taken out (settings.c)
void card_text(char *t, size_t n, bool brief);	// what is in the slot, in a line
void card_line(char *t, size_t n, const sd_info_t *i);	// ... by what is known of it already
void msgs_poll(void);
// Tropo Chat's board, for every Tropo device on the same Wi-Fi (chatscr.c, ../chat.h)
void scr_chat_open(void);
void chat_with(const photo_id_t *id);		// ... to put this photo on it
void chat_line(char *b, size_t n, int *unread);	// its row in Messages
void chat_boot(void);
void chat_poll(void);
void voice_poll(void);
void cw_poll(void);
void kestrel_poll(void);

// The way the radio is held, from its compass: degrees from true north. False: no compass, or not calibrated yet
bool p4_heading(float *deg);
void p4_heading_want(void);			// a screen that shows it says so each time it is drawn
void p4_still_want(void);			// ... and one that has to know which way is down, very closely: MOTION_STILL (p4.h)

// A few things several screens say the same way
bool here(nav_view_t *v);			// a copy of the navigation's state; true: it has a fix
void fmt_away(char *b, int n, const nav_view_t *v, int32_t lat, int32_t lon);	// "3.4 km 291°"; "" without a fix
// "NZTM 1821845 5657832", or latitude and longitude outside its country. bare: the two numbers alone
void fmt_grid(char *b, int n, int32_t lat, int32_t lon);
void fmt_when(char *b, int n, uint32_t when);	// "Today 17:45", "23 Dec 17:45": seconds since 2000 by the clock there
bool local_now(uint32_t *when);			// now, the same way. False: the time isn't known
// How a send stands, in a line (companion_progress). False: nothing is known of that one
bool fmt_send(char *b, size_t n, int job, const char *to, int *pct, bool *going, bool *bad);
bool fmt_grid_bare(char *b, int n, int32_t lat, int32_t lon);	// false: not on the grid

#endif
