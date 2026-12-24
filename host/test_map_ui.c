// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's map (main/scr_map.c) with the keys that work it, over a card with the three packs of a made-up coast
// (p4_pack.h). With the sea floor picked it lies in a bare map: at every zoom, over the depths, beside them and well
// away from them, no pixel of the topo map's contour lines or bush, nor of the photos, is on the screen; and in its
// other colors nothing pale either.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "tiles.h"
#include "p4_pack.h"
#include "ui/ui.h"

extern uint32_t sim_ms;
extern const char *sim_sd;
void sim_key(int k);
void sim_gps(const char *line);
bool tnb_glue_init(void);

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
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	char line[128];
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}

static void fix(double lat, double lon)
{
	static int t;
	char b[120], la[16], lo[16];
	double a = fabs(lat);
	t++;
	snprintf(la, sizeof(la), "%02d%07.4f", (int)a, (a - (int)a) * 60);
	snprintf(lo, sizeof(lo), "%03d%07.4f", (int)lon, (lon - (int)lon) * 60);
	snprintf(b, sizeof(b), "GNGGA,21%02d%02d.00,%s,S,%s,E,1,09,0.9,5.0,M,0.0,M,,", t / 60, t % 60, la, lo);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,21%02d%02d.00,A,%s,S,%s,E,0.0,0.0,231226,,,A", t / 60, t % 60, la, lo);
	nmea(b);
	gps_poll();
	navigate_poll(hw_ms());
}

static void key(int k)
{
	sim_key(k);
	ui_run_once();
	sim_ms += 5000;		// (any toast has gone)
	ui_dirty();
	ui_run_once();
}

static int zoom = 14;
static void zoom_to(int z)
{
	while (zoom < z)
		key('i'), zoom++;
	while (zoom > z)
		key('o'), zoom--;
}

static int count(uint16_t c)	// the map's pixels of this color, under the line at its top
{
	int n = 0;
	for (int i = LCD_W * (UI_BAR + 14); i < LCD_W * LCD_H; i++)
		n += hw_fb()[i] == c;
	return n;
}

static int depths(void)
{
	int n = 0;
	for (int z = 10; z <= 17; z++)
		n += count(PK_SEA(z));
	return n;
}

static int dark_depths(void)
{
	int n = 0;
	for (int z = 10; z <= 17; z++)
		n += count(PK_DARK(z));
	return n;
}

int main(void)
{
	static const struct { const char *name; double lat, lon; bool depths; } at[] = {
		{ "in the middle of it", -38.850, 175.900, true }, { "at its edge", -38.850, 175.945, false },
		{ "3 km off it", -38.850, 175.985, false }, { "40 km off it", -39.200, 175.900, false },
	};
	char root[] = "/tmp/tropo-mapui-XXXXXX", cmd[80], what[120];
	(void)pack_make;
	check(mkdtemp(root) != NULL, "a folder for the card");
	pack_coast(root, -38.85, 175.9, -38.85, 175.9, 1 | 2 | 4 | 8);
	sim_sd = root;
	settings_load();
	gfx_theme(false);
	tnb_glue_init();
	navigate_init(hw_ms());
	check(tiles_open(hw_sd_root()) && tiles_has(TILES_BARE), "the card's packs open");
	gps_start();
	ui_init();
	screens_start();
	fix(at[0].lat, at[0].lon);
	scr_map_open(false);
	key('c');

	// A goes round the three, and each is itself
	check(!strcmp(map_layer_name(), "Topo") && count(PK_LINES) > 5000 && count(PK_WATER) > 5000 && !depths(),
	      "the topo map");
	key('a');
	check(!strcmp(map_layer_name(), "Aerial photos") && count(PK_PHOTO_LAND) > 5000 && !depths(), "A: the photos");
	key('a');
	check(!strcmp(map_layer_name(), "Sea floor") && count(PK_SEA(14)) > 5000, "A again: the sea floor");
	for (unsigned p = 0; p < sizeof(at) / sizeof(at[0]); p++) {
		fix(at[p].lat, at[p].lon);
		key('c');
		for (int z = 5; z <= 18; z++) {
			zoom_to(z);
			snprintf(what, sizeof(what), "zoom %d, %s: contour lines %d, bush %d, photos %d", z, at[p].name, count(PK_LINES),
				 count(PK_BUSH), count(PK_PHOTO_LAND) + count(PK_PHOTO_SEA));
			check(!count(PK_LINES) && !count(PK_BUSH) && !count(PK_PHOTO_LAND) && !count(PK_PHOTO_SEA), what);
			snprintf(what, sizeof(what), "zoom %d, %s: a map (bare land %d, water %d, depths %d)", z, at[p].name, count(PK_BARE),
				 count(PK_WATER), depths());
			check(count(PK_BARE) + count(PK_WATER) + depths() > 40000, what);
			if (at[p].depths && z >= 10 && z <= 15)
				check(count(PK_SEA(z)) > 1000, "... with the depths of that zoom");
		}
	}
	key('a');
	check(!strcmp(map_layer_name(), "Sea floor, dark"), "A again: the sea floor's dark colors");
	for (unsigned p = 0; p < sizeof(at) / sizeof(at[0]); p++) {
		fix(at[p].lat, at[p].lon);
		key('c');
		for (int z = 5; z <= 18; z++) {
			zoom_to(z);
			int topo = count(pk_dim(PK_LINES)) + count(pk_dim(PK_BUSH)) + count(PK_PHOTO_LAND) + count(PK_PHOTO_SEA);
			int pale = count(PK_LINES) + count(PK_BUSH) + count(PK_BARE) + count(PK_WATER) + depths();
			int map = count(PK_DARK_LAND) + count(PK_DARK_WATER) + dark_depths();
			snprintf(what, sizeof(what), "zoom %d, %s, dark: topo %d, pale %d, a map %d", z, at[p].name, topo, pale, map);
			check(!topo && !pale && map > 40000, what);
			if (at[p].depths && z >= 10 && z <= 15)
				check(count(PK_DARK(z)) > 1000, "... with the depths of that zoom");
		}
	}
	key('a');
	fix(at[0].lat, at[0].lon);
	key('c');
	zoom_to(14);
	check(!strcmp(map_layer_name(), "Topo") && count(PK_LINES) > 5000 && !depths(),
	      "A once more: the topo map, contour lines and all");
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	check(system(cmd) == 0, "(tidied up)");
	printf("the T-Deck's map: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
