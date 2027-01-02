// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A T-Beam Supreme (cable-sim) or a T-Display P4 (cable-sim-p4: its screens run too, with nobody looking) for a tablet's or a
// Pi's own programs to plug into: the firmware's cable, link, APRS, navigation and settings (the same files the radio runs) on
// this computer, with a serial port of the system's for the USB cable, a fake GPS on a walk, and a network port for the air, so
// that two or more of them talk (radio_air.c).
//
//   cable-sim --port /tmp/tbeam1 --air 47001 --to 47002 --call ZL0TST-7 [--speed 10] [--loss 0.1] [--dir D] [--chip N]
//             [--nofix] [--freq HZ] [--calling LEVEL] [--slowest]
//
// --speed: its clock, and with it the air, runs this many times as fast. It prints a line for each thing worth knowing.
// The P4's port has a speed, as the USB serial chip on it does: while the program on the other end has set another one than the
// radio's, what goes either way comes out as rubbish. --slowest: its chip does no more than it starts with, whatever is agreed.
// And its log comes out there as text until somebody speaks to it
#define _GNU_SOURCE
#include "app.h"
#include "cable.h"
#include "cw.h"
#include "radio_air.h"
#if KD_TDP4
#include "voice.h"
#include "kestrel.h"
#include "wspr_svc.h"
#include "p4/p4app.h"
#else
#include "tb_settings.h"
#endif
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

extern uint32_t sim_ms;
extern const char *sim_sd;
extern uint64_t sim_chip;
extern int sim_gone;
#if KD_TDP4
#define BOARD_SETTINGS_LOAD p4_load
static bool sim_spare;			// (its charger can't be told)
void dm32_task_start(void) {}		// (nothing is on its other socket)
#else
#define BOARD_SETTINGS_LOAD tb_settings_load
extern bool sim_spare;
const char *board_build(void) { return "sim"; }
uint32_t board_baud(void) { return 0; }
#endif
void sim_gps(const char *line);
bool tnb_glue_init(void);

static int pty = -1, keep = -1;
static bool stop, slowest;
static void on_stop(int s) { (void)s; stop = true; }

// Both ends of a port that has a speed are at the same one
static uint32_t ours;			// what this one's is at (what cable_baud says, once the answer that changed it has gone); 0: it has none
static bool same_speed(void)
{
	struct termios t;
	if (!ours || tcgetattr(keep, &t))
		return true;
	return cfgetospeed(&t) == (ours == 921600u ? B921600 : B115200) && (ours == CABLE_BAUD || !slowest);
}

static void to_host(const uint8_t *p, size_t n)
{
	static uint8_t bad[2048];
	if (!same_speed()) {
		n = n < sizeof(bad) ? n : sizeof(bad);
		for (size_t i = 0; i < n; i++)
			bad[i] = (uint8_t)rand();
		p = bad;
	}
	while (n) {
		ssize_t k = write(pty, p, n);
		if (k < 0 && errno == EAGAIN) {
			usleep(200);
			continue;
		}
		if (k <= 0)
			return;
		p += k;
		n -= (size_t)k;
	}
}

static uint64_t us_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

#include "sky_sim.h"
static void nmea(const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[160];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

int main(int argc, char **argv)
{
	const char *port = "/tmp/tbeam", *call = "", *dir = "/tmp/tbeam-files";
	int air = 0, to[8], nto = 0;
	double speed = 1;
	bool gps = true;
	uint32_t hz = 0;
	int calling = -1;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--port")) port = v, i++;
		else if (!strcmp(a, "--air")) air = atoi(v), i++;
		else if (!strcmp(a, "--to") && nto < 8) to[nto++] = atoi(v), i++;
		else if (!strcmp(a, "--call")) call = v, i++;
		else if (!strcmp(a, "--speed")) speed = atof(v), i++;
		else if (!strcmp(a, "--loss")) air_loss = atof(v), i++;
		else if (!strcmp(a, "--dir")) dir = v, i++;
		else if (!strcmp(a, "--chip")) sim_chip = strtoull(v, NULL, 0), i++;
		else if (!strcmp(a, "--freq")) hz = (uint32_t)strtoul(v, NULL, 0), i++;
		else if (!strcmp(a, "--calling")) calling = atoi(v), i++;
		else if (!strcmp(a, "--nofix")) gps = false;
		else if (!strcmp(a, "--slowest")) slowest = true;
		else {
			fprintf(stderr, "cable-sim: %s?\n", a);
			return 2;
		}
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	srand((unsigned)sim_chip ^ (unsigned)air);
	mkdir(dir, 0755);
	sim_sd = dir;
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty)) {
		perror("pty");
		return 1;
	}
	const char *slave = ptsname(pty);
	keep = open(slave, O_RDWR | O_NOCTTY);	// held open here, so the port stays when the program closes it
	struct termios t;
	tcgetattr(keep, &t);
	cfmakeraw(&t);
	cfsetspeed(&t, B115200);
	tcsetattr(keep, TCSANOW, &t);
	unlink(port);
	if (symlink(slave, port)) {
		perror(port);
		return 1;
	}
	settings_load();
	BOARD_SETTINGS_LOAD();
	char c[8] = "";
	if (sscanf(call, "%7[A-Za-z0-9]", c) == 1) {
		snprintf(S.call, sizeof(S.call), "%s", c);
		S.ssid = strchr(call, '-') ? (uint8_t)atoi(strchr(call, '-') + 1) : 0;
	}
	if (hz)
		S.freq_hz = hz;
	if (calling >= 0)
		S.calling = (uint8_t)calling;
	tnb_glue_init();
	app_navigate_init();
	weather_init();
	app_wx_sources();
	gps_start();
	aprs_start();
	cw_start();
	radio_start();
	radio_reconfigure();
#if KD_TDP4
	wspr_start();
	kestrel_init();
	photo_start(NULL);
	voice_start();
	scr_t *const tabs[TAB_N] = { &scr_home, &scr_map, &scr_nav, &scr_msgs, &scr_stas };
	ui_start(tabs);
	apps_start();
#endif
	cable_init(to_host);
	int air_fd = air_open(air, to, nto);
	if (air_fd < 0) {
		perror("air");
		return 1;
	}
	printf("ready %s %s\n", port, slave);
	uint64_t t0 = us_now();
	uint32_t last_gps = 0, last_aprs = 0, step = 0;
	ours = cable_baud();
	bool spare = false, there = false;
	time_t began = time(NULL);
	while (!stop) {
		struct pollfd p[2] = { { .fd = pty, .events = POLLIN }, { .fd = air_fd, .events = POLLIN } };
		poll(p, 2, 2);
		sim_ms = 1000u + (uint32_t)((double)(us_now() - t0) / 1000.0 * speed);
		uint8_t b[4096];
		ssize_t n;
		while ((n = read(pty, b, sizeof(b))) > 0) {
			if (!same_speed()) {
				for (ssize_t i = 0; i < n; i++)
					b[i] = (uint8_t)rand();
				cable_garbled();
			}
			cable_feed(b, (size_t)n);
			if (cable_baud() != ours)
				break;
		}
		if (cable_baud() != ours)
			printf("the port is at %lu\n", (unsigned long)(ours = cable_baud()));
#if KD_TDP4
		static uint32_t told;
		if (cable_spoke() && cable_quiet_ms() > 60000u)	// (as hw_p4_cable.c has it)
			cable_unplugged();
		if (!cable_spoke() && sim_ms - told > 1000u) {
			char l[80];
			told = sim_ms;
			snprintf(l, sizeof(l), "I (%lu) sim: nobody has spoken yet\r\n", (unsigned long)sim_ms);
			to_host((const uint8_t *)l, strlen(l));
		}
		ui_loop();
		p4_poll();
#endif
		if (gps && sim_ms - last_gps >= 1000u) {	// a walk round a circle of 300 m near Hakarimata, at the computer's time
			last_gps = sim_ms;
			double w = step++ * 0.005, lat = 37.6620 + 0.0027 * sin(w), lon = 175.1300 + 0.0034 * cos(w);
			time_t now = began + sim_ms / 1000u;
			struct tm g;
			gmtime_r(&now, &g);
			char s[128];
			snprintf(s, sizeof(s), "GNGGA,%02d%02d%02d.00,%02d%07.4f,S,%03d%07.4f,E,2,14,0.7,212.0,M,0.0,M,,", g.tm_hour, g.tm_min,
				 g.tm_sec, (int)lat, (lat - (int)lat) * 60, (int)lon, (lon - (int)lon) * 60);
			nmea(s);
			snprintf(s, sizeof(s), "GNRMC,%02d%02d%02d.00,A,%02d%07.4f,S,%03d%07.4f,E,2.9,%.1f,%02d%02d%02d,,,D", g.tm_hour, g.tm_min,
				 g.tm_sec, (int)lat, (lat - (int)lat) * 60, (int)lon, (lon - (int)lon) * 60, fmod(180.0 + w * 57.3, 360.0),
				 g.tm_mday, g.tm_mon + 1, g.tm_year % 100);
			nmea(s);
			sim_sky(nmea, 0);		// (and the satellites that it has that from)
		}
		gps_poll();
		navigate_poll(hw_ms());
		air_step();
		if (sim_ms - last_aprs >= 500u) {
			last_aprs = sim_ms;
			aprs_poll();
		}
		app_off_poll();
		if (sim_gone) {			// switched off by what is on its cable
			printf("switched off\n");
			break;
		}
		if (sim_spare != spare)
			printf("%s\n", (spare = sim_spare) ? "the battery isn't charged from the cable" : "the battery is charged from the cable");
		if (cable_there() != there)
			printf("%s\n", (there = cable_there()) ? "a computer is there" : "nobody is there");
	}
	unlink(port);
	return 0;
}
