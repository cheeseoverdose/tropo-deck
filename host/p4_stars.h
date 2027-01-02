// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Star fix (../main/p4/starscr.c) from its first page to the place on the map, with a made-up night over the simulator's P4 (p4_host.c) and somebody who
// turns it and lifts it when it asks for that. A part of p4_sim_main.c
#include "p4/starfix.h"
#include <dirent.h>
#include <sys/stat.h>
extern star_night_t sim_night;
extern double sim_night_ms, sim_night_sky, sim_night_blur;
extern bool sim_night_shakes, sim_night_under, sim_night_mirrored, sim_sky_deaf, sim_sky_hasty;
extern int sim_night_by, sim_sky_starts, sim_sky_looks, sim_sky_lines, sim_sky_gain;
void sim_night_new(void);
extern uint64_t sim_net_time;
extern bool sim_motion, sim_cam_there;
int star_asks(int *turn, int *lift, bool *stay, bool *flat);
bool star_going(void);

enum { SP_LEVEL = 1, SP_GO, SP_TRY, SP_CLOCK, SP_MAPS, SP_BEEPS, SP_FIX };	// its pages' numbers
enum { SF_MAP = 1, SF_MARK, SF_MORE, SF_PHOTO, SF_DROP };
enum { SR_STOP = 1, SR_ENOUGH, SR_SHUT };
#define NAV_STARS 16			// its row in Navigate

static struct { int laid, turned, lifted, again; bool wrong_book; } hand;	// what the hand has done; it does it wrongly once
static struct { int n, turn, lift; bool stay, due; } ask_;			// what it asked for last, and whether that is still to be done
static void hand_does(void)
{
	ask_.due = false;
	if (ask_.stay) {
		hand.again++;
		return;
	}
	run(900);			// (it takes a person a moment)
	sim_night_shakes = true;
	run(700);
	sim_night.round += ask_.turn + (rand() % 17) - 8;
	const double up = hand.wrong_book && ask_.lift ? 0.4 : 6;
	sim_night.lift[0] = ask_.lift == 1 ? up : 0;
	sim_night.lift[1] = ask_.lift == 2 ? up : 0;
	hand.turned += ask_.turn != 0;
	hand.lifted += ask_.lift != 0;
	run(500);
	sim_night_shakes = false;
}
static bool star_through(int ms, int stop_at)	// goes on until it is over, for so long at the most. stop_at: only until so many photos were asked for, the last not done yet
{
	hand = (typeof(hand)){ .wrong_book = hand.wrong_book };
	int turn = 0, lift = 0, x, y;
	bool stay = false, flat = false;
	if (ask_.due && star_asks(&turn, &lift, &stay, &flat) == ask_.n)
		hand_does();
	for (const uint32_t t0 = sim_ms; sim_ms - t0 < (uint32_t)ms;) {
		run(48);
		if (!star_going() || ui_find(SR_SHUT, -1, &x, &y))
			return true;
		const int n = star_asks(&turn, &lift, &stay, &flat);
		if (!n || n == ask_.n)
			continue;
		ask_ = (typeof(ask_)){ n, turn, lift, stay, true };
		hand.laid++;
		if (stop_at && hand.laid >= stop_at)
			return true;
		hand_does();
	}
	return false;
}

static int star_files(const char *end)		// how many there are in its folder
{
	char p[200];
	snprintf(p, sizeof(p), "%s/stars", hw_sd_root());
	DIR *d = opendir(p);
	int n = 0;
	for (struct dirent *e; d && (e = readdir(d));)
		n += strlen(e->d_name) > strlen(end) && !strcmp(e->d_name + strlen(e->d_name) - strlen(end), end);
	if (d)
		closedir(d);
	return n;
}
static double star_out(void)			// how far the newest fix is from where the P4 is, km. Below 0: it has none
{
	char p[300], best[80] = "", line[4096];
	snprintf(p, sizeof(p), "%s/stars", hw_sd_root());
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d));)
		if (strlen(e->d_name) > 20 && !strcmp(e->d_name + strlen(e->d_name) - 4, ".txt") && strcmp(e->d_name, best) > 0)
			snprintf(best, sizeof(best), "%.79s", e->d_name);
	if (d)
		closedir(d);
	snprintf(p, sizeof(p), "%s/stars/%s", hw_sd_root(), best);
	FILE *f = fopen(p, "r");
	const char *la = f && fgets(line, sizeof(line), f) ? strstr(line, "\"lat\":") : NULL, *lo = la ? strstr(line, "\"lon\":") : NULL;
	if (f)
		fclose(f);
	return la && lo ? star_km(atof(la + 6), atof(lo + 6), sim_night.lat, sim_night.lon) : -1;
}
static void star_sky_at(double lat, double lon)	// a night there, from now on, by the internet's clock
{
	sim_night_new();
	sim_night = (star_night_t){ .lat = lat, .lon = lon, .round = 70, .slope = { 0.6, -0.4 }, .off = { 0.013, -0.008, 0.005 }, .gain = { 0.009, -0.006, 0.004, 0.004 }, .f = 1330, .k1 = -0.03, .seen = 5.4 };
	uint64_t ms = 0;
	uint32_t at = 0;
	CHECK(net_clock(&ms, &at));
	sim_night_ms = (double)ms - at;
}

static void test_stars(void)
{
	char p[200];
	int x, y;
	// (all of it is as it was afterwards)
	const float was[3] = { sim_heading, sim_pitch, sim_roll };
	const uint64_t net_time = sim_net_time;
	const int nnets = sim_nnets;
	wifi_net_t nets[8];
	net_view_t nv;
	memcpy(nets, sim_nets, sizeof(nets));
	net_view(&nv);
	home();
	(void)!system("rm -rf /tmp/stars");
	snprintf(p, sizeof(p), "rm -rf '%s/stars' '%s/maps'", hw_sd_root(), hw_sd_root());
	(void)!system(p);
	sim_net_time = 1798626600000ull;	// 30 December 2026, 23:30 in New Zealand
	sim_nets[0] = (wifi_net_t){ "Hut", -66, WA_OPEN };
	sim_nnets = 1;
	net_mode(NET_WIFI);
	net_join("Hut", "");
	for (int i = 0; i < 300 && !net_up(); i++)
		run(100);
	CHECK(net_up());
	ui_tab(TAB_NAV);
	run(60);
	reach(NAV_STARS, -1);
	run(400);
	CHECK(!strcmp(ui_top()->title, "Star fix"));
	press(SP_LEVEL, 0);
	shot("s0_stars");
	ui_scroll_to(560);
	run(60);
	shot("s1_stars_checks");
	reach(SP_CLOCK, -1);			// (the internet's clock is asked, though the GPS has the time)
	run(400);
	uint64_t ms;
	uint32_t at;
	CHECK(net_clock(&ms, &at) && ms == sim_net_time);
	ui_scroll_to(100000);
	run(60);
	shot("s2_stars_how");
	run(2700);				// (what was said over the buttons' place is gone)
	// a practice, by day: the same as at night, but for the sky
	ui_scroll_to(0);
	run(60);
	const int looks = sim_sky_starts;
	reach(SP_TRY, -1);
	run(1500);
	CHECK(th_night && sim_light <= 4 && sim_sky_starts == looks + 1);
	sim_pitch = sim_roll = 0;
	{
		// (with no night over it the sensor feels what the compass's tests have it feel: it lies flat)
		static int last;
		for (int i = 0; i < 4000 && star_going(); i++) {
			int turn, lift;
			bool stay, flat;
			run(48);
			const int n = star_asks(&turn, &lift, &stay, &flat);
			if (!n || n == last || stay)
				continue;
			last = n;
			shot(i < 40 ? "s3_practice_lay" : lift ? "s3_practice_lift" : "s3_practice_turn");
			for (int k = 0; k < 12; k++) {
				sim_pitch = k & 1 ? 2 : -1;
				run(60);
			}
			sim_heading += (float)turn;
			sim_roll = lift == 2 ? 6 : 0.2f * (float)(n & 1);
			sim_pitch = lift == 1 ? 6 : 0.3f;
		}
		sim_pitch = sim_roll = 0;
	}
	CHECK(!star_going() && !strcmp(ui_top()->title, "Star fix") && !th_night);
	CHECK(sim_light == p4_backlight_level());
	run(200);
	shot("s4_practice_done");
	CHECK(!star_files(".txt"));
	CHECK(ui_top() != &scr_nav && ui_depth() == 3);
	ui_pop();
	run(300);
	CHECK(!sim_cam_on());

	// the first night of all, at Whitianga: how long the lens is, which way round the camera sits and how true the tilt sensor is aren't known, so even a
	// low one has two photos with the book
	star_sky_at(-36.8333, 175.7);
	ui_scroll_to(0);
	run(60);
	reach(SP_GO, -1);
	CHECK(star_through(60000, 1));
	shot("s5_fix_lay");
	for (int i = 0; i < 400 && !star_dark(); i++)
		run(24);
	CHECK(star_dark() && sim_light == 0);
	run(2000);
	CHECK(sim_sky_lines > 60000 && sim_sky_gain == 8 && sim_sky_looks == 4);
	CHECK(star_through(60000, 1) && ask_.turn == 180 && !ask_.lift);
	run(600);
	shot("s5_fix_turn");
	CHECK(star_through(60000, 1) && ask_.turn == 90 && ask_.lift == 1);
	run(600);
	shot("s5_fix_lift");
	hand.wrong_book = true;			// it is hardly lifted at first
	CHECK(!star_through(12000, 0) && star_going() && hand.lifted == 1);
	shot("s5_fix_not_lifted");
	hand.wrong_book = false;
	sim_night_shakes = true;
	run(500);
	sim_night.lift[0] = 6;
	run(300);
	sim_night_shakes = false;
	CHECK(star_through(200000, 0) && !star_going() && hand.lifted == 1 && sim_night.lift[1] == 6);
	run(300);
	CHECK(star_files(".txt") == 1 && star_files(".jpg") == 4);
	printf("stars: a low fix on the first night is %.2f km out\n", star_out());
	CHECK(star_out() >= 0 && star_out() < 6);
	shot("s6_fix_low");
	ui_scroll_to(100000);
	run(100);
	shot("s6_fix_low_foot");
	reach(SF_PHOTO, 0);
	run(300);
	shot("s7_photo");
	ui_pop();
	run(100);
	ui_pop();
	run(400);

	// a high one, now that it knows itself; the table is leant on once
	reach(SP_LEVEL, 2);
	reach(SP_GO, -1);
	CHECK(star_through(200000, 3) && ask_.turn == 90);
	hand_does();
	for (int i = 0; i < 600 && !star_dark(); i++)
		run(24);
	run(3000);
	sim_night_shakes = true;
	run(900);
	sim_night_shakes = false;
	CHECK(star_through(60000, 1) && ask_.stay);
	run(200);
	shot("s8_fix_again");
	CHECK(star_through(400000, 0) && !star_going());
	run(300);
	printf("stars: a high one is %.2f km out\n", star_out());
	CHECK(star_files(".txt") == 2 && star_out() >= 0 && star_out() < 1.6);
	shot("s9_fix_high");
	// on the map, with a ring round it; and marked
	const int marks = wpt_n();
	reach(SF_MARK, -1);
	run(100);
	CHECK(wpt_n() == marks + 1);
	reach(SF_MAP, -1);
	run(1500);
	CHECK(ui_top() == &scr_map);
	shot("s9_fix_map");
	ui_tab(TAB_NAV);
	run(60);
	reach(NAV_STARS, -1);
	run(600);
	ui_scroll_to(1500);
	run(100);
	shot("sa_stars_list");
	// that one again, from its file, and a second reading at the same spot
	reach(SP_FIX, 0);
	run(300);
	reach(SF_MORE, -1);
	CHECK(star_through(500000, 0) && !star_going());
	run(300);
	printf("stars: with a second reading it is %.2f km out\n", star_out());
	CHECK(star_files(".txt") == 3 && star_out() >= 0 && star_out() < 1.2);
	shot("sb_fix_two");
	reach(SF_DROP, -1);
	run(200);
	shot("sb_fix_drop");
	press(10004, -1);			// (Delete)
	run(400);
	CHECK(star_files(".txt") == 2);

	// cloud: nothing to see. It tries again, longer, and gives up with a reason
	sim_night.seen = -3;
	reach(SP_GO, -1);
	CHECK(star_through(200000, 0) && hand.again == 2);
	run(100);
	shot("sc_fix_cloud");
	CHECK(sim_sky_looks == 10 && sim_sky_gain == 16);
	press(SR_SHUT, -1);
	run(500);
	shot("sc_fix_cloud_kept");
	CHECK(star_files(".txt") == 3);
	ui_pop();
	run(300);
	// dusk: too bright, so it looks shorter
	sim_night.seen = 5.4;
	sim_night_sky = 30000;
	reach(SP_GO, -1);
	CHECK(star_through(200000, 0));
	run(100);
	CHECK(sim_sky_lines < 3000 && sim_sky_looks == 60);
	shot("sc_fix_dusk");
	press(SR_SHUT, -1);
	run(500);
	ui_pop();
	run(300);
	sim_night_sky = 6;
	// the camera isn't there; it stops half way; the page is left in the middle
	sim_cam_there = false;
	reach(SP_GO, -1);
	CHECK(star_through(20000, 0) && ui_find(SR_SHUT, -1, &x, &y));
	shot("sd_fix_no_camera");
	press(SR_SHUT, -1);
	run(300);
	sim_cam_there = true;
	sim_sky_deaf = true;
	reach(SP_GO, -1);
	CHECK(star_through(90000, 0) && ui_find(SR_SHUT, -1, &x, &y) && !star_dark() && sim_light > 0);
	press(SR_SHUT, -1);
	run(300);
	sim_sky_deaf = false;
	sim_sky_hasty = true;
	reach(SP_GO, -1);
	CHECK(star_through(60000, 0) && ui_find(SR_SHUT, -1, &x, &y) && !star_dark());
	shot("sd_fix_hasty");
	press(SR_SHUT, -1);
	run(300);
	sim_sky_hasty = false;
	reach(SP_GO, -1);
	CHECK(star_through(60000, 2));
	press(SR_STOP, -1);
	run(400);
	CHECK(!star_going() && !sim_cam_on() && !th_night && sim_light == p4_backlight_level());
	reach(SP_GO, -1);			// ... and in the dark
	for (int i = 0; i < 900 && !star_dark(); i++)
		star_through(60, 0);
	CHECK(star_dark());
	tap(270, 700);
	CHECK(!star_dark() && sim_light > 0);
	press(SR_STOP, -1);
	run(400);
	CHECK(!star_going() && sim_light == p4_backlight_level());
	// with those there are: after three of a medium one
	reach(SP_LEVEL, 1);
	reach(SP_GO, -1);
	CHECK(star_through(200000, 4));
	run(300);
	shot("se_fix_enough");
	press(SR_ENOUGH, -1);
	CHECK(star_through(30000, 0) && !star_going());
	run(200);
	CHECK(star_out() >= 0 && star_out() < 6);
	ui_pop();
	run(300);

	// the maps of how gravity leans, from the internet onto the card: the first of them breaks off once
	static uint8_t map[32 + 2 * 3 * 4];
	static const int32_t head[6] = { 3, 4, -90 * 3600, -180 * 3600, 120 * 3600, 1000 };
	memcpy(map, "LEANMAP1", 8);
	memcpy(map + 8, head, 24);
	sim_web_put("https://raw.githubusercontent.com/cheeseoverdose/tropo-tab/main/app/src/main/assets/world.lean", map, sizeof(map));
	sim_web_put("https://raw.githubusercontent.com/cheeseoverdose/tropo-tab/main/app/src/main/assets/new-zealand.lean", map, sizeof(map));
	reach(SP_MAPS, -1);
	run(60);
	shot("sf_maps_coming");
	for (int i = 0; i < 100; i++)
		run(100);
	ui_scroll_to(560);
	run(1200);
	shot("sf_maps_there");
	snprintf(p, sizeof(p), "%s/maps/world.lean", hw_sd_root());
	CHECK(!access(p, F_OK));
	snprintf(p, sizeof(p), "%s/maps/new-zealand.lean", hw_sd_root());
	CHECK(!access(p, F_OK));
	// abroad, where only the world's map says how it leans
	star_sky_at(27.71, 85.32);
	ui_scroll_to(0);
	run(100);
	reach(SP_LEVEL, 2);
	reach(SP_GO, -1);
	CHECK(star_through(400000, 0) && !star_going());
	run(300);
	printf("stars: under the Himalaya it is %.2f km out\n", star_out());
	CHECK(star_out() >= 0 && star_out() < 4);
	shot("sg_fix_abroad");
	ui_pop();
	run(300);

	// a P4 with no tilt sensor
	sim_motion = false;
	ui_scroll_to(560);
	run(100);
	shot("sh_no_tilt");
	ui_scroll_to(0);
	run(100);
	reach(SP_GO, -1);
	run(200);
	CHECK(!star_going() && ui_sheet_up());
	ui_sheet_close();
	sim_motion = true;
	sim_night = (star_night_t){ 0 };
	sim_heading = was[0];
	sim_pitch = was[1];
	sim_roll = was[2];
	net_forget("Hut");
	net_mode(NET_OFF);
	run(2500);
	memcpy(sim_nets, nets, sizeof(nets));
	sim_nnets = nnets;
	sim_net_time = net_time;
	net_mode(nv.mode);
	run(4000);
	home();
}

// ---- A clock on the socket ---------------------------------------------------------------------------------------------
// A DS3231 (../main/p4/ds3231.h; p4_host.c has a made-up one, and test_ds3231.c the real one's wires): the internet's clock sets it, it is compared with that a
// day later, and a fix goes by it when it is the closest clock there is
extern bool sim_fine, sim_fine_kept;
extern double sim_fine_ppm;
extern int sim_fine_sets, sim_net_times;
extern uint64_t sim_net_zero;
extern uint32_t sim_net_took, sim_fine_slow;
void sim_fine_put(double unix_ms);
int star_clock(double *now, double *within);
enum { SC_NOBODY, SC_CHIP, SC_ITSELF, SC_FINE, SC_NET };	// starscr.c's own names for them

static double clock_true(void) { return (double)sim_net_zero + sim_ms; }
static void clock_wifi(void)
{
	net_mode(NET_WIFI);
	net_join("Hut", "");
	for (int i = 0; i < 300 && !net_up(); i++)
		run(100);
	CHECK(net_up());
}
static bool clock_in_file(const char *what)	// the newest fix's file says so
{
	char p[300], best[80] = "", line[4096];
	snprintf(p, sizeof(p), "%s/stars", hw_sd_root());
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d));)
		if (strlen(e->d_name) > 20 && !strcmp(e->d_name + strlen(e->d_name) - 4, ".txt") && strcmp(e->d_name, best) > 0)
			snprintf(best, sizeof(best), "%.79s", e->d_name);
	if (d)
		closedir(d);
	snprintf(p, sizeof(p), "%s/stars/%s", hw_sd_root(), best);
	FILE *f = fopen(p, "r");
	const bool is = f && fgets(line, sizeof(line), f) && strstr(line, what);
	if (f)
		fclose(f);
	return is;
}

static void test_star_clock(void)
{
	double now, in;
	const uint64_t net_time = sim_net_time;
	const int nnets = sim_nnets;
	wifi_net_t nets[8];
	net_view_t nv;
	memcpy(nets, sim_nets, sizeof(nets));
	net_view(&nv);
	home();
	sim_net_zero = 1798700000000ull - sim_ms;	// the internet's clock goes on with the P4's own from here: 31 December 2026
	sim_nets[0] = (wifi_net_t){ "Hut", -66, WA_OPEN };
	sim_nnets = 1;
	clock_wifi();
	run(3000);
	// none is plugged in: nothing goes by one
	CHECK(star_clock(&now, &in) != SC_FINE && !sim_fine_sets);
	// a new one, which gains a quarter of a second a day. On Wi-Fi the internet's clock is asked by itself, and sets it
	int asks = sim_net_times;
	sim_fine = true;
	sim_fine_kept = false;
	sim_fine_ppm = 3;
	run(4500);
	CHECK(sim_net_times == asks + 1 && sim_fine_sets == 1 && sim_fine_kept);
	// ... whose own answer is as close, for now
	CHECK(star_clock(&now, &in) == SC_NET && fabs(now - clock_true()) < 30);
	ui_tab(TAB_NAV);
	run(60);
	reach(NAV_STARS, -1);
	run(400);
	ui_scroll_to(560);
	run(60);
	shot("si_clock_new");
	// half an hour on, the P4's own count of milliseconds may have drifted further than the socket's clock: that is gone by
	sim_ms += 1800000;
	run(1500);
	CHECK(star_clock(&now, &in) == SC_FINE && in > 30 && in < 100 && fabs(now - clock_true()) < in);
	shot("si_clock_socket");
	// a day after it was set, still on Wi-Fi: it is compared with the internet's clock, which shows how fast it runs, and set again. That
	// takes twenty seconds this time, as when Morse is being keyed on the keyboard: it is none the worse for it
	sim_fine_slow = 20000;
	sim_ms += 86400000 - 1800000;
	run(1000);
	if (!net_up())
		clock_wifi();
	for (int i = 0; i < 300 && sim_fine_sets < 2; i++)
		run(100);
	CHECK(sim_fine_sets == 2);
	sim_fine_slow = 1500;
	run(500);
	shot("si_clock_known");
	// ... so away from Wi-Fi for a day, and switched off for it, it is right to a few hundredths of a second, where it would have been a
	// quarter of one out. Just on again it is only known to be there, until one of its seconds has begun: what is known of it is kept
	net_mode(NET_OFF);
	sim_fine = false;
	run(200);
	sim_ms += 86400000;
	sim_fine = true;
	run(300);
	CHECK(star_clock(&now, &in) != SC_FINE);
	shot("si_clock_read");
	run(2200);
	CHECK(star_clock(&now, &in) == SC_FINE && in > 150 && in < 300 && fabs(now - clock_true()) < 40);
	// a fix goes by it, says so in its file, and on its page
	star_sky_at(-37.7870, 175.2793);
	ui_scroll_to(0);
	run(60);
	reach(SP_LEVEL, 0);
	reach(SP_GO, -1);
	CHECK(star_through(300000, 0) && !star_going());
	run(300);
	printf("stars: by the clock on the socket a low fix is %.2f km out\n", star_out());
	CHECK(star_out() >= 0 && star_out() < 6 && clock_in_file("\"clock\":\"socket clock\""));
	ui_scroll_to(100000);
	run(100);
	shot("si_fix_socket");
	ui_pop();
	run(300);
	// four days after it was set, what the GPS or a phone has set is as close as it may be: half a second
	sim_ms += 3 * 86400000u;
	run(2500);
	CHECK(star_clock(&now, &in) == SC_ITSELF);
	// its battery goes flat with the P4 off: it hasn't the time any more, and nothing goes by it
	sim_fine_kept = false;
	run(200);
	CHECK(star_clock(&now, &in) != SC_FINE);
	ui_scroll_to(560);
	run(60);
	shot("si_clock_lost");
	// back on Wi-Fi, over a phone with hardly any coverage: an answer that takes a second doesn't set it. The next one does
	sim_net_took = 900;
	clock_wifi();
	run(3000);
	CHECK(sim_fine_sets == 2 && !sim_fine_kept);
	sim_net_took = 40;
	reach(SP_CLOCK, -1);
	run(4500);
	CHECK(sim_fine_sets == 3 && sim_fine_kept);
	sim_ms += 1800000;
	run(1500);
	CHECK(star_clock(&now, &in) == SC_FINE && fabs(now - clock_true()) < in);
	// somebody else sets it, five seconds out: at the next look it isn't the clock that the P4 set, and is set again
	// (held up for half an hour, that: meanwhile nothing goes by what it says)
	sim_fine_put(clock_true() + 5000);
	sim_fine_slow = 3600000;
	if (!net_up())
		clock_wifi();
	reach(SP_CLOCK, -1);
	run(4500);
	sim_ms += 1800000;
	run(1500);
	CHECK(sim_fine_sets == 3 && star_clock(&now, &in) != SC_FINE && fabs(now - clock_true()) < 100);
	sim_fine_slow = 1500;
	run(500);
	CHECK(sim_fine_sets == 4);
	sim_ms += 1800000;
	run(1500);
	CHECK(star_clock(&now, &in) == SC_FINE && fabs(now - clock_true()) < in);
	// unplugged
	sim_fine = false;
	run(200);
	CHECK(star_clock(&now, &in) != SC_FINE);
	sim_net_zero = 0;
	sim_night = (star_night_t){ 0 };
	net_forget("Hut");
	net_mode(NET_OFF);
	run(2500);
	memcpy(sim_nets, nets, sizeof(nets));
	sim_nnets = nnets;
	sim_net_time = net_time;
	net_mode(nv.mode);
	run(4000);
	home();
}

// ---- Night after night -------------------------------------------------------------------------------------------------
// p4-sim --stars <where the chances start> <how many nights>: one P4, with a camera and a tilt sensor that this number has made, at places all over New
// Zealand. Its first fix is the first of all. Whoever turns it mostly does as it asks, but turns it the wrong way now and then, or not at all, leans on the
// table, takes too thin a book; and a cloud comes over. A line for each night, and how the fixes were in the end against what they said of themselves
static double chance(void) { return rand() / (RAND_MAX + 1.0); }
static double about(double much) { return much * sqrt(-2 * log(1 - chance())) * cos(6.283185307179586 * chance()); }
static bool night_goes_by(int ms, char *what, size_t max)	// false: it didn't come to an end
{
	static int last;
	int cloud = -1, x, y;
	const double seen = sim_night.seen;
	for (const uint32_t t0 = sim_ms; sim_ms - t0 < (uint32_t)ms;) {
		int turn = 0, lift = 0;
		bool stay = false, flat = false;
		run(48);
		if (!star_going() || ui_find(SR_SHUT, -1, &x, &y))
			return true;
		if (star_dark() && chance() < 0.002) {
			sim_night_shakes = true;	// (somebody leans on it)
			run(300);
			sim_night_shakes = false;
			snprintf(what + strlen(what), max - strlen(what), " leant");
		}
		const int n = star_asks(&turn, &lift, &stay, &flat);
		if (!n || n == last)
			continue;
		last = n;
		sim_night.seen = seen;
		if (cloud < 0 && chance() < 0.03) {
			cloud = n;
			sim_night.seen = -3;
			snprintf(what + strlen(what), max - strlen(what), " cloud");
		}
		if (stay)
			continue;
		const double how = chance();
		double up = 4 + 5 * chance();
		run(900);
		sim_night_shakes = true;
		run(700);
		if (turn && how < 0.03) {
			snprintf(what + strlen(what), max - strlen(what), " not turned");
		} else {
			sim_night.round += (turn && how < 0.06 ? -turn : turn) + about(5);
			if (turn && how < 0.06 && turn != 180)
				snprintf(what + strlen(what), max - strlen(what), " wrong way");
		}
		if (lift && how > 0.9) {
			up = 0.4;
			snprintf(what + strlen(what), max - strlen(what), " thin book");
		}
		sim_night.lift[0] = lift == 1 ? up : 0;
		sim_night.lift[1] = lift == 2 ? up : 0;
		run(500);
		sim_night_shakes = false;
		if (up < 1) {			// (then a thicker one)
			run(9000);
			sim_night_shakes = true;
			run(500);
			sim_night.lift[lift - 1] = 6;
			run(300);
			sim_night_shakes = false;
		}
	}
	return false;
}
static bool star_newest(char *line, size_t max)	// the first line of the file that was written last: its night may be before another's
{
	char p[300], best[300] = "";
	struct timespec t = { 0, 0 };
	snprintf(p, sizeof(p), "%s/stars", hw_sd_root());
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d));) {
		struct stat st;
		if (strlen(e->d_name) < 20 || strcmp(e->d_name + strlen(e->d_name) - 4, ".txt"))
			continue;
		snprintf(p, sizeof(p), "%s/stars/%.79s", hw_sd_root(), e->d_name);
		if (!stat(p, &st) && (st.st_mtim.tv_sec > t.tv_sec || (st.st_mtim.tv_sec == t.tv_sec && st.st_mtim.tv_nsec > t.tv_nsec))) {
			t = st.st_mtim;
			snprintf(best, sizeof(best), "%s", p);
		}
	}
	if (d)
		closedir(d);
	snprintf(p, sizeof(p), "%s", best);
	FILE *f = fopen(p, "r");
	const bool ok = f && fgets(line, (int)max, f);
	if (f)
		fclose(f);
	return ok;
}
static double star_says(const char *line, const char *name)
{
	char k[40];
	snprintf(k, sizeof(k), "\"%s\":", name);
	const char *at = strstr(line, k);
	return at ? atof(at + strlen(k)) : NAN;
}
static void stars_many(unsigned seed, int nights)
{
	char p[300], line[6000], what[200];
	int fixes = 0, wrong = 0, none = 0;
	srand(seed);
	home();
	snprintf(p, sizeof(p), "rm -rf '%s/stars' '%s/maps'", hw_sd_root(), hw_sd_root());
	(void)!system(p);
	sim_net_time = 1798626600000ull;
	sim_nets[0] = (wifi_net_t){ "Hut", -66, WA_OPEN };
	sim_nnets = 1;
	net_mode(NET_WIFI);
	net_join("Hut", "");
	for (int i = 0; i < 300 && !net_up(); i++)
		run(100);
	ui_tab(TAB_NAV);
	run(60);
	reach(NAV_STARS, -1);
	run(400);
	reach(SP_CLOCK, -1);
	run(400);
	star_night_t it = { .f = 900 + 800 * chance(), .k1 = -0.12 * chance() };
	for (int i = 0; i < 4; i++) {
		if (i < 3)
			it.off[i] = about(0.02);
		it.gain[i] = about(0.01);
	}
	sim_night_by = rand() % 4;
	sim_night_under = rand() % 2;
	sim_night_mirrored = rand() % 2;
	printf("P4 number %u: its lens is %.0f dots long and bends by %.3f, the camera sits %d quarter turns round%s, the tilt sensor lies face %s and is out by %.1f, %.1f and %.1f mg and %.1f, %.1f, %.1f and %.1f thousandths\n", seed, it.f, it.k1,
	       sim_night_by, sim_night_mirrored ? " and changes left and right" : "", sim_night_under ? "down" : "up", it.off[0] * 1e3, it.off[1] * 1e3, it.off[2] * 1e3, it.gain[0] * 1e3, it.gain[1] * 1e3, it.gain[2] * 1e3, it.gain[3] * 1e3);
	// where: anywhere on land, which is where the firmware's own maps are
	static double where[1000][2];
	star_lean_t maps[2];
	star_lean_use(maps, star_lean_home(maps));
	nights = nights > 1000 ? 1000 : nights;
	for (int i = 0; i < nights; i++) {
		double lean[2];
		do {
			where[i][0] = -47 + 12.6 * chance();
			where[i][1] = 167 + 11.6 * chance();
		} while (!star_lean_at(where[i][0], where[i][1], lean, NULL));
	}
	star_lean_use(NULL, 0);
	star_lean_home_done();
	for (int i = 0; i < nights; i++) {
		it.lat = where[i][0];
		it.lon = where[i][1];
		it.round = 360 * chance();
		it.slope[0] = about(0.7);
		it.slope[1] = about(0.7);
		it.seen = 3.8 + 1.8 * chance();
		sim_night_new();
		sim_night = it;
		sim_night_sky = 3 + 40 * chance() * chance();
		sim_night_blur = 0.7 + 0.8 * chance();
		sim_night_ms = 1798626600000.0 - sim_ms + floor(chance() * 365) * 864e5 + (chance() - 0.5) * 5 * 36e5;	// (any night of 2027, at any hour)
		sim_net_time = (uint64_t)(sim_night_ms + sim_ms);
		net_clock_ask();
		run(300);
		const int lv = rand() % 4, had = star_files(".txt");
		const uint32_t t0 = sim_ms;
		what[0] = 0;
		ui_scroll_to(0);
		run(60);
		reach(SP_LEVEL, lv);
		reach(SP_GO, -1);
		const bool ended = night_goes_by(1500000, what, sizeof(what));
		run(400);
		CHECK(ended);
		if (!ended) {
			press(SR_STOP, -1);
			run(400);
		}
		int x, y;
		if (ui_find(SR_SHUT, -1, &x, &y)) {
			run(3000);
			press(SR_SHUT, -1);
			run(600);
		}
		const bool more = star_files(".txt") > had && star_newest(line, sizeof(line));
		const double la = more ? star_says(line, "lat") : NAN, in = more ? star_says(line, "within") : NAN, out = isnan(la) ? NAN : star_km(la, star_says(line, "lon"), it.lat, it.lon);
		const char *said = more ? strstr(line, "\"said\":") : NULL;
		printf("%3d %-10s %.1f mag, sky %4.1f, %d photos, %3.0f s: ", i, lv == 0 ? "low" : lv == 1 ? "medium" : lv == 2 ? "high" : "super high", it.seen, sim_night_sky, more ? (int)star_says(line, "photos") : 0, (sim_ms - t0) / 1000.0);
		if (!isnan(out)) {
			fixes++;
			wrong += out > in;
			printf("%.2f km out, says %.2f%s", out, in, out > in ? " !!" : "");
		} else {
			none++;
			printf("no fix. %.150s", said ? said + 7 : "");
		}
		printf("%s%s\n", what[0] ? " |" : "", what);
		fflush(stdout);
		while (ui_top() != NULL && strcmp(ui_top()->title, "Star fix") && ui_depth() > 1) {
			ui_pop();
			run(300);
		}
		if (ui_depth() > 2) {
			ui_pop();
			run(300);
		}
	}
	printf("%d fixes, %d of them further out than they said; %d without one\n", fixes, wrong, none);
	CHECK(wrong <= 1 + fixes / 12 && none <= 1 + nights / 6);
}
