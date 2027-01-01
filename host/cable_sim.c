// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// A T-Beam Supreme (cable-sim), a T-Deck (cable-sim-tdeck) or the relay on a T3-S3 (cable-sim-relay: those two's screens run too, with nobody
// looking) for a tablet's or a Pi's own programs to plug into: the firmware's cable, link, APRS, navigation and settings (the same files the
// radio runs) on this computer, with a serial port of the system's for the USB cable, a fake GPS on a walk, and a network port for the air, so
// that two or more of them talk (radio_air.c).
//
//   cable-sim --port /tmp/tbeam1 --air 47001 --to 47002 --call ZL0TST-7 [--speed 10] [--loss 0.1] [--dir D] [--chip N]
//             [--nofix] [--freq HZ] [--calling LEVEL] [--hci PORT] [--deck 0|1|2] [--keys] [--trace]
//
// --deck: which T-Deck it is (app.h), as if it had been said on it; without, nobody has said yet. --keys: keys at random on it, all the time
// --hci: its Bluetooth, by the radio's own code (cable-ble-sim, cable-ble-sim-tdeck: ble/build.sh), with a chip that answers at a TCP port.
// It takes a word a line then: open, close, on, off, forget, view; and a T-Deck, which reads a Kestrel over the same stack: kes-on, kes-off,
// kes-forget, kes.
// --speed: its clock, and with it the air, runs this many times as fast. It prints a line for each thing worth knowing, and with --trace for
// each burst that it sends
#define _GNU_SOURCE
#include "app.h"
#include "renew.h"
#include "cable.h"
#include "cw.h"
#include "radio_air.h"
#if KD_RELAY
#include "net.h"
#include "relay.h"
#endif
#if KD_TBEAM1W
#include "tb_settings.h"
#else
#include "chatting.h"
#include "deck.h"
#include "kestrel.h"
#include "net.h"
#include "voice.h"
#include "wspr_svc.h"
#include "ui/ui.h"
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
extern int sim_gone, sim_restarts;
extern uint8_t *sim_prog;
void sim_gps(const char *line);
bool tnb_glue_init(void);
#if KD_RELAY
static bool sim_spare;
const char *board_build(void) { return "sim"; }
#elif KD_TBEAM1W
extern bool sim_spare;
const char *board_build(void) { const char *b = getenv("SIM_BUILD"); return b ? b : "sim"; }
#else
static bool sim_spare;		// (nothing stops its charger)
void sim_key(int k);
static void screens(bool keys)	// what the main loop does beside the services
{
	static const int k[] = { K_UP, K_DOWN, K_DOWN, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_OK, K_BKSP, K_BKSP, K_MENU, ' ', 'a', '4', '.' };
	if (keys && rand() % 8 == 0)
		sim_key(k[(unsigned)rand() % (sizeof(k) / sizeof(k[0]))]);
	ui_run_once();
	scr_extra_poll();
	scr_chat_poll();
	tablet_poll();
	(void)voice_step();
}
#endif

#if SIM_BLE
#include "cable_ble.h"
#include <pthread.h>
extern int hci_port;
extern const char *sim_kv;
static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;		// (what the app's lock and cable_usb.c's turns are on the radio)
bool cable_turns(void) { return true; }
#if !KD_TBEAM1W
#include <zlib.h>
int uncompress(Bytef *to, uLongf *n, const Bytef *from, uLong len) { return Z_DATA_ERROR; }	// (it has no map, and needs no 32-bit zlib for one)
#endif
void cable_in(int way, const uint8_t *p, size_t n)
{
	pthread_mutex_lock(&one);
	cable_feed(way, p, n);
	pthread_mutex_unlock(&one);
}
void cable_gone(int way)
{
	pthread_mutex_lock(&one);
	cable_unplugged(way);
	pthread_mutex_unlock(&one);
}
static void word(const char *w)
{
	ble_view_t v;
#if !KD_TBEAM1W
	if (!strncmp(w, "kes", 3)) {
		kes_dev_t d;
		kes_status_t s;
		bl_kestrel_t k;
		uint32_t ms = 0;
		if (!strcmp(w, "kes-on") || !strcmp(w, "kes-off"))
			kestrel_set_on(!w[6]);
		else if (!strcmp(w, "kes-forget"))
			kestrel_forget();
		kestrel_dev(&d);
		kestrel_status(&s);
		(void)kestrel_reading(&k, &ms);
		printf("kes on=%d known=%d state=%d ms=%u temp=%d rh=%d press=%d da=%d name=%s text=%s\n", d.on, d.known, s.state, (unsigned)ms, (int)k.v[KD_TEMP], (int)k.v[KD_RH],
		       (int)k.v[KD_PRESS], (int)k.v[KD_DA], d.name, s.text);
		return;
	}
#endif
	if (!strcmp(w, "open") || !strcmp(w, "close"))
		cable_ble_open(w[0] == 'o');
	else if (!strcmp(w, "on") || !strcmp(w, "off"))
		cable_ble_set(!w[2]);
	else if (!strcmp(w, "forget"))
		cable_ble_forget();
	cable_ble_view(&v);
	printf("view on=%d up=%d crashed=%d there=%d open=%d paired=%d name=%s addr=%s code=%s\n", v.on, v.up, v.crashed, v.there, v.open, v.paired, v.name, v.addr, v.code);
}
static void words(void)
{
	static char l[64];
	static size_t n;
	char c;
	while (read(0, &c, 1) == 1) {
		if (c != '\n' && n < sizeof(l) - 1) {
			l[n++] = c;
			continue;
		}
		l[n] = 0;
		n = 0;
		word(l);
	}
}
#endif

static int pty = -1;
static bool stop;
static void on_stop(int s) { (void)s; stop = true; }

static void to_host(const uint8_t *p, size_t n)
{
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
	int calling = -1, deck = -1;
	bool keys = false;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--port")) port = v, i++;
		else if (!strcmp(a, "--air")) air = atoi(v), i++;
		else if (!strcmp(a, "--to") && nto < 8) to[nto++] = atoi(v), i++;
		else if (!strcmp(a, "--call")) call = v, i++;
		else if (!strcmp(a, "--speed")) speed = atof(v), i++;
		else if (!strcmp(a, "--loss")) air_loss = atof(v), i++;
		else if (!strcmp(a, "--trace")) air_trace = true;
		else if (!strcmp(a, "--dir")) dir = v, i++;
		else if (!strcmp(a, "--chip")) sim_chip = strtoull(v, NULL, 0), i++;
		else if (!strcmp(a, "--freq")) hz = (uint32_t)strtoul(v, NULL, 0), i++;
		else if (!strcmp(a, "--calling")) calling = atoi(v), i++;
		else if (!strcmp(a, "--nofix")) gps = false;
		else if (!strcmp(a, "--deck")) deck = atoi(v), i++;
		else if (!strcmp(a, "--keys")) keys = true;
#if SIM_BLE
		else if (!strcmp(a, "--hci")) hci_port = atoi(v), i++;
#endif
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
#if SIM_BLE
	sim_kv = getenv("NVS_FILES");
#endif
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty)) {
		perror("pty");
		return 1;
	}
	const char *slave = ptsname(pty);
	int keep = open(slave, O_RDWR | O_NOCTTY);	// held open here, so the port stays when the program closes it
	struct termios t;
	tcgetattr(keep, &t);
	cfmakeraw(&t);
	tcsetattr(keep, TCSANOW, &t);
	unlink(port);
	if (symlink(slave, port)) {
		perror(port);
		return 1;
	}
	settings_load();
#if KD_RELAY
	relay_load();
	gps = false;			// (it has none)
#endif
#if KD_TBEAM1W
	tb_settings_load();
	(void)deck;
	(void)keys;
#else
	if (deck >= 0)
		app_set_deck(deck);
#endif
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
	navigate_init(hw_ms());
#if !KD_RELAY				// (its flash has room for one program)
	renew_init();
#endif
	weather_init();
	app_wx_sources();
	gps_start();
	aprs_start();
	cw_start();
	radio_start();
	radio_reconfigure();
#if !KD_TBEAM1W
	wspr_start();
	kestrel_init();
	voice_start();
	chatting_start();
	net_boot();
	ui_init();
	screens_start();
	if (!D.asked)
		scr_deck_ask();
#endif
	cable_init(CABLE_USB, to_host);
	int air_fd = air_open(air, to, nto);
	if (air_fd < 0) {
		perror("air");
		return 1;
	}
#if SIM_BLE
	fcntl(0, F_SETFL, O_NONBLOCK);
	if (hci_port)
		cable_ble_start();
	pthread_mutex_lock(&one);
#endif
	printf("ready %s %s\n", port, slave);
	uint64_t t0 = us_now();
	uint32_t last_gps = 0, last_aprs = 0, step = 0;
	bool spare = false, there = false;
	time_t began = time(NULL);
	while (!stop) {
		struct pollfd p[2] = { { .fd = pty, .events = POLLIN }, { .fd = air_fd, .events = POLLIN } };
#if SIM_BLE
		pthread_mutex_unlock(&one);
		poll(p, 2, 2);
		words();
		pthread_mutex_lock(&one);
#else
		poll(p, 2, 2);
#endif
		sim_ms = 1000u + (uint32_t)((double)(us_now() - t0) / 1000.0 * speed);
		uint8_t b[4096];
		ssize_t n;
		while ((n = read(pty, b, sizeof(b))) > 0)
			cable_feed(CABLE_USB, b, (size_t)n);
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
#if !KD_TBEAM1W
		screens(keys);
#elif KD_RELAY
		rl_screens_poll();
		net_poll();
#endif
		app_off_poll();
		if (sim_gone) {		// switched off by what is on its cable or its Bluetooth: its port goes, as a radio's does
			printf("switched off\n");
			break;
		}
		renew_poll();
		if (sim_restarts) {	// new firmware came by its cable or its Bluetooth: kept as program.bin in its folder. Whoever started this starts it again, called so
			char name[300];
			renew_t v;
			renew_view(&v);
			snprintf(name, sizeof(name), "%s/program.bin", dir);
			FILE *f = fopen(name, "wb");
			if (f) {
				fwrite(sim_prog, 1, v.size, f);
				fclose(f);
			}
			printf("restarting as %.31s, %u bytes\n", (const char *)sim_prog + 0x30, (unsigned)v.size);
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
