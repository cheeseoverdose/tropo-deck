// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Deck's controls, on every page it has: what the bar along the bottom says is what the keys do, all of it is on the screen,
// $ has a menu of all that can be done, nothing is only to be found by trying keys, and a press of the ball never does what it
// doesn't say. The map, the editors and Home, key by key; fingers on a touch screen; and all of it at random. The screens are
// the firmware's: ui.c and scr_map.c are put in here, to look at what they keep to themselves.
//
//   test_ui [folder for pictures]      test_ui --shake SEED STEPS
#include "../main/ui/ui.c"
#include "../main/scr_map.c"
#include "chat.h"
#include "chatting.h"
#include "cw.h"
#include "deck.h"
#include "kestrel.h"
#include "net.h"
#include "voice.h"
#include "wspr_svc.h"
#include "aprs/ax25.h"
#include "names_sim.h"

extern uint32_t sim_ms;
extern const char *sim_sd, *sim_flash;
extern bool sim_touch_there, sim_screen_off, sim_cw_key;
void sim_key(int k);
void sim_gps(const char *line);
void sim_finger(bool on, int x, int y);
void sim_roll(int dx, int dy);
bool tnb_glue_init(void);

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define SAY(x, ...) do { checks++; if (!(x)) { fails++; printf("FAILED %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char *pics;
static void shot(const char *name)
{
	if (!pics)
		return;
	char p[200];
	ui_dirty();
	ui_run_once();
	snprintf(p, sizeof(p), "%s/%s.ppm", pics, name);
	FILE *f = fopen(p, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
	for (int i = 0; i < LCD_W * LCD_H; i++) {
		const uint16_t c = hw_fb()[i];
		const unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2), (unsigned char)((c & 31) << 3) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static int fixes;			// 0: no GPS yet; else how many seconds of it there have been
static void fix(int t);
static void run(int ms)
{
	static uint32_t last;
	for (; ms > 0; ms -= 50) {
		sim_ms += 50;
		if (fixes && sim_ms - last >= 1000) {
			last = sim_ms;
			fix(fixes++);
		}
		navigate_poll(hw_ms());
		ui_run_once();
		scr_extra_poll();
		wspr_poll();
		voice_step();
	}
}
static void press(int k)
{
	sim_key(k);
	run(50);
}
static void type(const char *t)
{
	for (; *t; t++)
		press(*t);
}
static void tap(int x, int y)		// down and up between two looks at it: as quick as they come
{
	sim_finger(true, x, y);
	sim_finger(false, 0, 0);
	run(50);
}
static void hold(int x, int y)
{
	sim_finger(true, x, y);
	run(800);
	sim_finger(false, 0, 0);
	run(50);
}
static void drag(int x0, int y0, int x1, int y1)
{
	for (int i = 0; i <= 8; i++) {
		sim_finger(true, x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8);
		run(50);
	}
	sim_finger(false, 0, 0);
	run(50);
}
static bool on(const char *title) { return ui_top() && ui_top()->title && !strcmp(ui_top()->title, title); }
static row_t row_at(int i)
{
	list_t *l = (list_t *)ui_top();
	row_t r;
	memset(&r, 0, sizeof(r));
	if (i < l->count(l->ctx))
		l->row(l->ctx, i, &r);
	return r;
}
static bool open_row(const char *label)
{
	for (int i = 0; i < 60; i++) {
		if (!strcmp(row_at(ui_top()->sel).label, label)) {
			press(K_OK);
			return true;
		}
		press(on("Tropo Deck") ? K_RIGHT : K_DOWN);
	}
	printf("no row \"%s\" on %s\n", label, ui_top()->title);
	return false;
}

#include "sky_sim.h"
static void nmea(const char *body)
{
	unsigned cs = 0;
	char line[128];
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	snprintf(line, sizeof(line), "$%s*%02X\r\n", body, cs);
	sim_gps(line);
}
static void fix(int t)
{
	char b[120];
	snprintf(b, sizeof(b), "GNGGA,%02d%02d%02d.00,3911.0870,S,17534.8890,E,1,09,0.9,1340.0,M,0.0,M,,", 1 + t / 3600, t / 60 % 60, t % 60);
	nmea(b);
	snprintf(b, sizeof(b), "GNRMC,%02d%02d%02d.00,A,3911.0870,S,17534.8890,E,0.1,62.0,311226,,,A", 1 + t / 3600, t / 60 % 60, t % 60);
	nmea(b);
	gps_poll();
}
static void heard(const char *from, const char *info)
{
	tl_hdr_t h = { .kind = TL_K_UI, .level = TL_L_SHARED, .top = TL_L_FSK15K, .nblk = 1, .blen = 100, .burst = 3 };
	uint8_t hb[TL_HDR_LEN], buf[300];
	tl_rxplan_t plan;
	ax25_frame_t f;
	snprintf(h.src, sizeof(h.src), "%s", from);
	snprintf(h.dst, sizeof(h.dst), "%s", TL_CALL_ALL);
	tl_hdr_encode(&h, hb);
	tl_link_rx_header(&LINK, hb, NULL, -90, hw_ms(), &plan);
	memset(&f, 0, sizeof(f));
	ax25_addr_parse("APZTDK", 6, &f.dst);
	ax25_addr_parse(from, strlen(from), &f.src);
	f.control = 3;
	f.pid = 0xF0;
	f.info = (const uint8_t *)info;
	f.info_len = (uint16_t)strlen(info);
	const size_t n = ax25_encode(&f, buf, sizeof(buf));
	aprs_on_deliver(from, TL_CALL_ALL, TL_PT_AX25, buf, (uint32_t)n, TL_L_SHARED, -90);
	tl_link_rx_end(&LINK, hw_ms());
}

static void start(void)
{
	settings_load();
	snprintf(S.call, sizeof(S.call), "ZL0TST");
	gfx_theme(S.night);
	weather_init();
	app_wx_sources();
	aprs_start();
	tl_link_free(&LINK);
	radio_start();
	radio_reconfigure();
	wspr_start();
	cw_start();
	kestrel_init();
	voice_start();
	ui_init();
	screens_start();
	D.asked = true;
	scr_controls_first();
	run(100);
}

// What there is to see and to do: a fix, stations heard, messages, waypoints
static void furnish(void)
{
	fixes = 1;
	run(4000);
	heard("ZL1DMR-7", "=3911.40S/17535.70E[On the tops");
	heard("ZL2TDK-9", "=3912.90S/17533.10E[In the valley");
	heard("ZL2BBB-7", ">no position in this one");
	aprs_on_deliver("ZL2TDK-9", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"Kettle on?", 10, TL_L_FSK15K, -80);
	char name[NAV_NAME_LEN + 1] = "HUT";
	navigate_mark_at(-391870000, 1755905000, name);
	run(3000);
}

// ---- The world under the map (maps/world on the card) -----------------------------------------------------------------
#include "world_jpeg.h"
static void block(const char *dir, int z, int x0, int y0, int x1, int y1)	// those of a zoom, all the same picture, in one block of 64 x 64
{
	char p[200];
	snprintf(p, sizeof(p), "mkdir -p %s/maps/%s/%d", sim_sd, dir, z);
	(void)!system(p);
	static unsigned char head[32 + 4096 * 8];
	memset(head, 0, sizeof(head));
	memcpy(head, "TDPK\1\0", 6);
	head[6] = (unsigned char)z;
	head[7] = 1;
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) {
			const uint32_t v[2] = { sizeof(head), sizeof(world_jpeg) };
			memcpy(head + 32 + ((y & 63) * 64 + (x & 63)) * 8, v, 8);
		}
	snprintf(p, sizeof(p), "%s/maps/%s/%d/%d_%d.tdp", sim_sd, dir, z, x0 / 64, y0 / 64);
	FILE *f = fopen(p, "wb");
	fwrite(head, 1, sizeof(head), f);
	fwrite(world_jpeg, 1, sizeof(world_jpeg), f);
	fclose(f);
}
static void look_at(double lat, double lon, int z)
{
	press('c');
	center_on((int32_t)(lat * 1e7), (int32_t)(lon * 1e7));	// (how close in it goes can be another matter from place to place)
	while (zv > z)
		press('o');
	for (int was = -1; zv < z && zv != was;) {
		was = zv;
		press('i');
	}
	center_on((int32_t)(lat * 1e7), (int32_t)(lon * 1e7));
	ui_dirty();
	run(300);
}
static uint16_t dot(int x, int y) { return hw_fb()[y * LCD_W + x]; }
static int home_tiles(void) { return ((list_t *)ui_top())->count(NULL); }
static bool is_land(uint16_t c) { return abs((c >> 11 << 3) - 70) < 20 && abs((c >> 5 & 63) * 4 - 100) < 20 && abs((c & 31) * 8 - 50) < 24; }
// A real card, to be looked at: MAP_CARD is where it is, and MAP_AT what of it ("name,latitude,longitude,zoom[,aerial] ..."); MAP_NIGHT: by night
static int look_over(void)
{
	char at[2000], name[40], *save = NULL;
	double lat, lon;
	int z, photos;
	snprintf(at, sizeof(at), "%s", getenv("MAP_AT") ? getenv("MAP_AT") : "");
	map_card(getenv("MAP_CARD"));
	S.night = getenv("MAP_NIGHT") != NULL;
	gfx_theme(S.night);
	ui_home();
	press('m');
	for (char *s = strtok_r(at, " ", &save); s; s = strtok_r(NULL, " ", &save)) {
		if (sscanf(s, "%39[^,],%lf,%lf,%d,%d", name, &lat, &lon, &z, &photos) < 5)
			photos = 0;
		tiles_use(photos ? TILES_AERIAL : TILES_TOPO);
		look_at(lat, lon, z);
		run(3000);
		shot(name);
	}
	return 0;
}
static void test_world(void)
{
	const int my = MAP_Y + MAP_H / 2;
	ui_home();
	press('m');
	if (getenv("WORLD_CARD")) {		// a real one, to be looked at
		const struct { const char *name; double lat, lon; int z; } at[] = { { "w0", 0, 150, 0 }, { "w2", -20, 160, 2 }, { "w4", -35, 160, 4 }, { "w5", 47, 8, 5 }, { "w6", -41, 174, 6 },
			{ "w7", -41, 174, 7 }, { "w8", -43.5, 171, 8 }, { "w9", -45.5, 167.5, 9 }, { "w10", -41.2, 174, 10 }, { "w12", -41.2, 174, 12 }, { "fiji", -17, 179.9, 6 } };
		SAY(!tiles_open(getenv("WORLD_CARD")) && tiles_has(TILES_WORLD_PALE), "no maps/world on %s", getenv("WORLD_CARD"));
		for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]) && map_ready(); i++) {
			look_at(at[i].lat, at[i].lon, at[i].z);
			shot(at[i].name);
		}
		tiles_open(sim_sd);
	}
	// With nothing on the card the map goes out to where a card could have some; with the world on it all the way
	look_at(-39, 175, ZMIN);
	press('o');
	CHECK(zv == ZMIN && strstr(toast, "As far out"));
	for (int z = 0; z <= 7; z++)
		block("world", z, 0, z == 7 ? 64 : 0, z < 6 ? (1 << z) - 1 : 63, z < 6 ? (1 << z) - 1 : z == 7 ? 90 : 63);
	block("world", 7, 64, 64, 127, 90);
	block("world", 8, 245, 153, 255, 166);
	tiles_open(sim_sd);
	CHECK(map_ready() && !tiles_any() && world() == TILES_WORLD_PALE);
	look_at(0, 0, 0);
	press('o');
	CHECK(zv == 0 && strstr(toast, "As far out"));
	// each tile of it is sea to the left and land to the right: at zoom 0 that is either side of Greenwich, and on past 180 degrees
	CHECK(dot(LCD_W / 2 - 60, my) == SEA && is_land(dot(LCD_W / 2 + 60, my)) && is_land(dot(4, my)) && dot(LCD_W - 5, my) == SEA);
	look_at(0, 179.9, 3);
	CHECK(is_land(dot(LCD_W / 2 - 60, my)) && dot(LCD_W / 2 + 60, my) == SEA);
	// where a place is on it: as on the map of the world, and the nearer way round
	int x, y;
	to_screen(0, -1799000000, &x, &y);
	CHECK(abs(x - (LCD_W / 2 + (int)lround(0.2 / 360 * 2048))) <= 1 && y == my);
	look_at(-20, -170, 1);
	to_screen(-370000000, 1750000000, &x, &y);
	double ax, ay, bx, by;
	ll_to_world(-370000000, 1750000000, 1, &ax, &ay);
	ll_to_world(-200000000, -1700000000, 1, &bx, &by);
	CHECK(abs(x - (LCD_W / 2 + (int)lround(ax - bx - 512))) <= 1 && abs(y - (my + (int)lround(ay - by))) <= 1);
	look_at(-37, 175, 8);			// and close in that is still so
	to_screen(-371000000, 1751000000, &x, &y);
	const int fx = x, fy = y;
	look_at(-37, 175, 9);
	to_screen(-371000000, 1751000000, &x, &y);
	CHECK(abs(x - LCD_W / 2 - 2 * (fx - LCD_W / 2)) <= 2 && abs(y - my - 2 * (fy - my)) <= 2);
	// New Zealand has a zoom more here, elsewhere the last one is magnified, three times over and no more; and no further in than there is something
	look_at(-37, 175, 8);
	double wx, wy;
	ll_to_world(-370000000, 1750000000, 8, &wx, &wy);
	CHECK(fmod(wx, 256) < 124 ? dot(LCD_W / 2, my) == SEA : is_land(dot(LCD_W / 2, my)));
	look_at(-10, 0.5, 9);			// (just east of Greenwich: the left of a tile)
	CHECK(dot(LCD_W / 2 + 20, my) == SEA);
	look_at(-10, 2.2, 10);
	CHECK(is_land(dot(LCD_W / 2, my)));
	look_at(-10, 2.2, 11);
	CHECK(dot(LCD_W / 2, my) == SEA);
	look_at(-10, 2.2, ZMAX_WORLD);
	press('i');
	CHECK(zv == ZMAX_WORLD && strstr(toast, "As close"));
	look_at(-70, 20, 7);			// (the ice is there to zoom 6: a tile from there, magnified)
	ll_to_world(-700000000, 200000000, 6, &wx, &wy);
	CHECK(fmod(wx, 256) < 120 ? dot(LCD_W / 2, my) == SEA : is_land(dot(LCD_W / 2, my)));
	// How far it is to somewhere on the other side of it, and which way one sets off (London, Fiji's far side, Buenos Aires)
	uint16_t deg;
	CHECK(abs((int)(app_way(-390000000, 1750000000, 515000000, -1200000, &deg) / 1000) - 18574) < 20 && abs(deg - 346) <= 1);
	CHECK(abs((int)(app_way(-390000000, 1750000000, -170000000, -1780000000, &deg) / 1000) - 2539) < 3 && abs(deg - 17) <= 1);
	CHECK(abs((int)(app_way(-390000000, 1750000000, -346000000, -584000000, &deg) / 1000) - 10161) < 10 && abs(deg - 139) <= 1);
	CHECK(app_way(-390000000, 1750000000, -391000000, 1751000000, &deg) == nav_distance_m(-390000000, 1750000000, -391000000, 1751000000) && deg == nav_bearing(-390000000, 1750000000, -391000000, 1751000000));
	// Under the photos it has their sea; and where they have something they are on top
	block("aerial", 8, 252, 156, 252, 156);
	tiles_open(sim_sd);
	CHECK(tiles_use(TILES_AERIAL) && world() == TILES_WORLD_DEEP);
	look_at(-20, 160, 4);
	CHECK(dot(LCD_W / 2 - 40, my) == AERIAL_SEA || dot(LCD_W / 2 + 40, my) == AERIAL_SEA);
	look_at(-37, 175, 8);
	press('o');
	CHECK(zv == 7);
	shot("world_7");
	// The card as it was, for what comes after
	char p[200];
	snprintf(p, sizeof(p), "rm -rf %s/maps", sim_sd);
	(void)!system(p);
	tiles_open(sim_sd);
	tiles_use(TILES_TOPO);
	look_at(-39, 175, 14);
	press('c');
	ui_home();
}

// ---- Photos closer in than the rest of the pack, of some places only (the tablet's card has such) --------------------------
// Names off the card, over the photos and over the topo map where its own are too small; each beside the others, and a key to hide them
static bool put(const char *t)
{
	for (int i = 0; i < nm.nput; i++)
		if (nm.put[i].len == strlen(t) && !memcmp(nm.put[i].text, t, nm.put[i].len))
			return true;
	return false;
}
static bool apart_(void)		// no name on another, nor on what the map has of its own (a mark and its name are close)
{
	nav_view_t v;
	navigate_view(&v);
	const int first = 3 + ui_fingers() + v.fix;
	for (int i = first; i < nm.n; i++)
		for (int k = 0; k < i; k++) {
			const box_t *a = &nm.box[i], *b = &nm.box[k];
			if (a->x0 < b->x1 && a->x1 > b->x0 && a->y0 < b->y1 && a->y1 > b->y0 && (k < first || k < i - 1))
				return false;
		}
	return true;
}
static int inked(uint16_t c)
{
	int n = 0;
	for (int y = MAP_Y + 16; y < UI_END - 24; y++)
		for (int x = 0; x < LCD_W; x++)
			n += dot(x, y) == c;
	return n;
}
static const char *names_row(void)
{
	static char t[60];
	press(K_MENU);
	t[0] = 0;
	for (int i = 0; i < mn.n; i++)
		if (row_at(i).key == 'e')
			snprintf(t, sizeof(t), "%s", row_at(i).label);
	press(K_BKSP);
	return t;
}
static void test_names(void)
{
	static const sim_name_t is[] = {
		{ -37.000, 175.010, LB_TOWN, 9, "Town" }, { -37.0045, 174.988, LB_HUT, 11, "\x85rthur Hut" }, { -36.996, 174.99, LB_HILL, 12, "A Hill" },
		{ -37.003, 175.008, LB_WATER, 13, "A Stm" }, { -37.0031, 175.0081, LB_WATER, 13, "A Stm" }, { -37.000, 175.0101, LB_LAND, 13, "Under it" },
		{ -37.3, 175.5, LB_TOWN, 9, "Elsewhere" },
	};
	static uint8_t b[64 * 1024];
	char p[200];
	double wx, wy;
	for (int z = 11; z <= 14; z++) {
		ll_to_world(-370000000, 1750000000, z, &wx, &wy);
		const int tx = (int)wx / 256, ty = (int)wy / 256;
		block("topo", z, tx - 2, ty - 2, tx + 2, ty + 2);
		block("aerial", z, tx - 2, ty - 2, tx + 2, ty + 2);
	}
	snprintf(p, sizeof(p), "%s/maps/names.tnm", sim_sd);
	CHECK(map_card(sim_sd) && !labels_there());
	ui_home();
	press('m');
	look_at(-37, 175, 13);
	CHECK(!names_row()[0]);
	press('e');
	CHECK(names_on);
	ll_to_world(-370000000, 1750000000, 10, &wx, &wy);
	sim_names_to(p, b, sim_names(b, sizeof(b), is, 7, (unsigned)wx / 256 - 1, (unsigned)wy / 256 - 1, 3, 3));
	CHECK(map_card(sim_sd) && labels_there());
	for (int photos = 0; photos < 2; photos++) {
		tiles_use(photos ? TILES_AERIAL : TILES_TOPO);
		for (int z = 11; z <= 14; z++) {
			look_at(-37, 175, z);
			nm.nput = nm.n = 0;
			ui_dirty();
			run(300);
			const bool own = !photos && (z == 12 || z == 14);	// (the map's own can be read)
			SAY(put("Town") == !own && apart_(), "Names, %s at %d: %d", photos ? "photos" : "topo", z, nm.nput);
			SAY(put("\x85rthur Hut") == !own && put("A Hill") == (!own && z >= 12) && !put("Elsewhere"), "Names, %s at %d: %d", photos ? "photos" : "topo", z, nm.nput);
			int stm = 0;
			for (int i = 0; i < nm.nput; i++)
				stm += nm.put[i].len == 5 && !memcmp(nm.put[i].text, "A Stm", 5);
			SAY(stm == (!own && z >= 13), "Names, %s at %d: the stream %d times", photos ? "photos" : "topo", z, stm);
			if (z == 13)
				shot(photos ? "names-photos" : "names-topo");
		}
	}
	// away with them, and back; it is kept
	look_at(-37, 175, 13);
	const uint16_t hut = RGB(255, 200, 90);
	CHECK(!strcmp(names_row(), "Hide the place names") && inked(hut) > 60);
	press('E');
	run(300);
	CHECK(!inked(hut) && !strcmp(names_row(), "Show the place names") && strstr(toast, "No names"));
	names_on = true;
	layer_load();
	CHECK(!names_on);
	press('e');
	run(300);
	CHECK(inked(hut) > 60);
	ui_home();			// (and so in the settings)
	press('s');
	int row = -1;
	for (int i = 0; i < ((list_t *)ui_top())->count(NULL); i++)
		if (!strcmp(row_at(i).label, "Place names"))
			row = i;
	CHECK(row > 0 && !strcmp(row_at(row).value, "On"));
	ui_top()->sel = row;
	press(K_OK);
	CHECK(!strcmp(row_at(row).value, "Off") && !names_on);
	press(K_OK);
	CHECK(!strcmp(row_at(row).value, "On") && names_on);
	ui_home();
	press('m');
	// the ball goes on over them, and where there is no square of names there are none
	look_at(-36, 175, 13);
	nm.nput = nm.n = 0;
	ui_dirty();
	run(300);
	CHECK(!nm.nput);
	snprintf(p, sizeof(p), "rm -rf %s/maps", sim_sd);
	(void)!system(p);
	map_card(sim_sd);
	CHECK(!labels_there() && map_names() == -1);
	tiles_use(TILES_TOPO);
	look_at(-39, 175, 14);
	press('c');
	ui_home();
}
// ---- By night ----------------------------------------------------------------------------------------------------------
static int lit(void)			// how light the map is, on the average: 0 .. 255
{
	long sum = 0;
	for (int i = LCD_W * (MAP_Y + 16); i < LCD_W * UI_END; i++) {
		const uint16_t c = hw_fb()[i];
		sum += 77 * (c >> 11 << 3) + 151 * ((c >> 5 & 63) << 2) + 28 * ((c & 31) << 3);
	}
	return (int)(sum / 256 / (LCD_W * (UI_END - MAP_Y - 16)));
}
static const char *night_row(void)
{
	static char t[60];
	press(K_MENU);
	t[0] = 0;
	for (int i = 0; i < mn.n; i++)
		if (row_at(i).key == 'd')
			snprintf(t, sizeof(t), "%s", row_at(i).label);
	press(K_BKSP);
	return t;
}
static bool marked(uint16_t c, int least) { int n = 0; for (int i = LCD_W * (MAP_Y + 16); i < LCD_W * UI_END; i++) n += hw_fb()[i] == c; return n >= least; }
static void test_night(void)
{
	static uint16_t day[LCD_W * LCD_H];
	double wx, wy;
	for (int z = 13; z <= 14; z++) {
		ll_to_world(-370000000, 1750000000, z, &wx, &wy);
		block("topo", z, (int)wx / 256 - 2, (int)wy / 256 - 2, (int)wx / 256 + 2, (int)wy / 256 + 2);
		block("aerial", z, (int)wx / 256 - 2, (int)wy / 256 - 2, (int)wx / 256 + 2, (int)wy / 256 + 2);
	}
	CHECK(map_card(sim_sd));
	char name[NAV_NAME_LEN + 1] = "TENT";
	navigate_mark_at(-370010000, 1750060000, name);
	ui_home();
	press('m');
	for (int photos = 0; photos < 2; photos++) {
		tiles_use(photos ? TILES_AERIAL : TILES_TOPO);
		look_at(-37, 175, 14);
		run(3000);			// (what was said at the last key is gone)
		const int by_day = lit();
		memcpy(day, hw_fb(), sizeof(day));
		CHECK(!S.night && !strcmp(night_row(), "Dark, for the night") && marked(RGB(20, 40, 160), 30));
		press('d');
		CHECK(S.night && th.bg == 0 && strstr(toast, "Night colors") && strstr(toast, "D:") && !strcmp(night_row(), "Day colors again"));
		run(3000);
		SAY(lit() * 2 < by_day && lit() > 4, "By night, %s: %d, and %d by day", photos ? "photos" : "topo", lit(), by_day);
		CHECK(marked(RGB(110, 150, 255), 30) && !marked(RGB(20, 40, 160), 1) && !marked(RGB(255, 255, 255), 1));	// (the waypoint; and nothing is white)
		shot(photos ? "night-photos" : "night-topo");
		S.night = false;		// (it is kept)
		settings_load();
		CHECK(S.night);
		press('D');
		CHECK(!S.night && th.bg != 0 && strstr(toast, "Day colors"));
		run(3000);
		CHECK(!memcmp(day, hw_fb(), sizeof(day)));	// (all as it was)
	}
	// the same switch is in the settings, and the map goes by it, whoever turns it
	tiles_use(TILES_TOPO);
	ui_home();
	press('s');
	for (int i = 0; i < ((list_t *)ui_top())->count(NULL); i++)
		if (!strcmp(row_at(i).label, "Night colors"))
			ui_top()->sel = i;
	press(K_OK);
	CHECK(S.night && !strcmp(row_at(ui_top()->sel).value, "On"));
	ui_home();
	press('m');
	run(3000);
	CHECK(lit() < 60);
	press('h');				// (and the map of the stations)
	run(3000);
	CHECK(lit() < 60);
	shot("night-aprs");
	press(K_OK);
	shot("night-menu");
	press(K_BKSP);
	press('h');
	S.night = false;			// (a tablet does it so)
	gfx_theme(false);
	ui_dirty();
	run(300);
	CHECK(lit() > 60);
	settings_save();
	char p[200];
	snprintf(p, sizeof(p), "rm -rf %s/maps", sim_sd);
	(void)!system(p);
	map_card(sim_sd);
	look_at(-39, 175, 14);
	press('c');
	ui_home();
}
static void test_closer(void)
{
	const int my = MAP_Y + MAP_H / 2;
	double wx, wy;
	// a tile is sea to the left and land to the right: so the picture says by how far apart they are from which zoom it is
	ll_to_world(-370000000, 1750000000, 16, &wx, &wy);
	const int tx = (int)wx / 256, ty = (int)wy / 256;
	block("aerial", 15, tx / 2 - 3, ty / 2 - 3, tx / 2 + 3, ty / 2 + 3);
	block("aerial", 16, tx - tx % 2, ty - ty % 2, tx - tx % 2, ty - ty % 2 + 1);	// (two of the four there)
	tiles_open(sim_sd);
	CHECK(tiles_use(TILES_AERIAL) && tiles_zmax() == 16);
	ui_home();
	press('m');
	look_at(-37, 175, 16);
	// the middle of the first of them, and then of its neighbor to the right, which isn't there
	cx = (tx - tx % 2) * 256 + 128;
	cy = (ty - ty % 2) * 256 + 128;
	ui_dirty();
	run(300);
	CHECK(!is_land(dot(LCD_W / 2 - 60, my)) && is_land(dot(LCD_W / 2 + 60, my)));
	cx += 256;
	ui_dirty();
	run(300);
	CHECK(is_land(dot(LCD_W / 2 - 60, my)) && is_land(dot(LCD_W / 2 + 60, my)));	// (the right half of the one further out, twice the size)
	shot("closer");
	// further off there is neither
	cx += 256 * 40;
	ui_dirty();
	run(300);
	CHECK(dot(LCD_W / 2, my) == AERIAL_SEA);
	press('i');
	CHECK(zv == 16 && strstr(toast, "As close"));
	// Photos that are sharper still, in a town: one step closer on them, where the middle of the picture has one; not beside it, and not on the topo map
	const int ux = 2 * (tx - tx % 2), uy = 2 * (ty - ty % 2);
	block("aerial", 17, ux, uy, ux, uy + 1);	// (two of the four that the first of those is)
	block("topo", 15, tx / 2 - 3, ty / 2 - 3, tx / 2 + 3, ty / 2 + 3);
	tiles_open(sim_sd);
	CHECK(tiles_use(TILES_AERIAL) && tiles_zmax() == 17);
	CHECK(tiles_there(TILES_AERIAL, 17, (uint32_t)ux, (uint32_t)uy) && !tiles_there(TILES_AERIAL, 17, (uint32_t)ux + 1, (uint32_t)uy));
	CHECK(!tiles_there(TILES_AERIAL, 17, (uint32_t)ux + 64, (uint32_t)uy) && !tiles_there(TILES_AERIAL, 18, 0, 0) && !tiles_there(TILES_TOPO, 17, (uint32_t)ux, (uint32_t)uy));
	cx = (tx - tx % 2) * 256 + 192;			// (its right half: none there at 17)
	cy = (ty - ty % 2) * 256 + 64;
	press('i');
	CHECK(zv == 16 && strstr(toast, "No closer photos here"));
	cx -= 128;
	const double wasx = cx, wasy = cy;
	press('i');
	run(300);
	CHECK(zv == 17 && cx == wasx * 2 && cy == wasy * 2);
	CHECK(!is_land(dot(LCD_W / 2 - 60, my)) && is_land(dot(LCD_W / 2 + 60, my)));
	shot("closest");
	press('i');					// (and that is all)
	CHECK(zv == 17 && strstr(toast, "As close"));
	block("aerial", 18, 2 * ux, 2 * uy, 2 * ux, 2 * uy);	// (nor is there more with the closest of all on the card, but for the quarter of it that has one)
	tiles_open(sim_sd);
	tiles_use(TILES_AERIAL);
	press('i');
	CHECK(zv == 17 && tiles_zmax() == 18 && strstr(toast, "No closer photos here"));
	cx -= 64;
	cy -= 64;
	press('i');
	run(300);
	CHECK(zv == 18 && cx == (wasx * 2 - 64) * 2 && !is_land(dot(LCD_W / 2 - 20, my)) && is_land(dot(LCD_W / 2 + 100, my)));
	press('i');
	CHECK(zv == 18 && strstr(toast, "As close"));
	press('o');
	CHECK(zv == 17);
	cx += 64;
	cy += 64;
	cx += 256;					// beside it what there is from further out, four times the size
	ui_dirty();
	run(300);
	CHECK(is_land(dot(LCD_W / 2 - 60, my)) && is_land(dot(LCD_W / 2 + 60, my)));
	press('a');					// the topo map: a step further out by itself, in the same place
	run(300);
	CHECK(tiles_layer() == TILES_TOPO && zv == 16 && fabs(cx - (wasx + 128)) < 1 && fabs(cy - wasy) < 1);
	press('i');
	CHECK(zv == 16 && strstr(toast, "As close"));
	press('a');
	run(300);
	CHECK(tiles_layer() == TILES_AERIAL && zv == 16);
	char p[200];
	snprintf(p, sizeof(p), "rm -rf %s/maps", sim_sd);
	(void)!system(p);
	tiles_open(sim_sd);
	tiles_use(TILES_TOPO);
	look_at(-39, 175, 14);
	press('c');
	ui_home();
}

// ---- The GPS page ------------------------------------------------------------------------------------------------------
extern bool sim_no_gps;
extern char sim_gps_told[100];
static void second(bool is, int least)
{
	static int t = 5000;
	sim_ms += 1000;
	if (is) {
		fix(++t);
	} else {
		nmea("GNGGA,020000.00,,,,,0,00,99.99,,,,,,");
		nmea("GNRMC,020000.00,V,,,,,,,311226,,,N");
	}
	if (least >= 0)
		sim_sky(nmea, least);
	gps_poll();
	run(50);
}
static void test_gps(void)
{
	gps_words_t w;
	sky_t k;
	const int had = fixes;
	fixes = 0;				// (those that come by themselves)
	ui_home();
	for (int i = 0; i < 3; i++)
		second(true, 0);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(!strcmp(w.word, "3D fix") && !w.why[0] && w.used == 19 && w.heard == 26 && w.off_dm == 28 && !w.off_own && !strcmp(w.good, "good"));
	press('g');
	CHECK(on("GPS"));
	shot("gps");
	press(K_OK);
	shot("gps_lines");
	press('m');
	CHECK(on("Map"));
	press(K_BKSP);
	CHECK(on("GPS"));
	press(K_RIGHT);
	press(K_BKSP);
	CHECK(on("Tropo Deck"));
	// for the tablet: the same, and every satellite
	char *j = gps_json();
	CHECK(j && strstr(j, "{\"has\":true,\"fix\":true,\"word\":\"3D fix\",\"why\":\"\",\"mode\":3,\"used\":19,\"heard\":26,\"off_m\":2.8,\"off_own\":false,\"hdop\":0.7,\"vdop\":1.0,\"pdop\":1.2"));
	CHECK(j && strstr(j, "[\"G\",2,62,48,44,1]") && strstr(j, "[\"R\",8,66,140,41,1]") && strstr(j, "[\"S\",122,36,312,37,0]]}") && strstr(j, "\"first_s\":"));
	free(j);
	// lost: why, by what it hears
	for (int i = 0; i < 8; i++)
		second(false, 43);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(!G.fix && !strcmp(w.word, "Looking") && w.heard == 3 && !w.used && strstr(w.why, "takes 4"));
	second(false, 35);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(w.heard > 4 && strstr(w.why, "hears enough"));
	press('g');
	shot("gps_looking");
	press(K_OK);
	shot("gps_looking_lines");
	second(false, 99);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(!w.heard && strstr(w.why, "open sky"));
	j = gps_json();
	CHECK(j && strstr(j, "\"fix\":false,\"word\":\"Looking\"") && !strstr(j, "held_s") && !strstr(j, "off_m"));
	free(j);
	// it doesn't say which it hears: it is asked to, and not every second; one that says nothing at all
	sim_gps_told[0] = 0;
	for (int i = 0; i < 11; i++)
		second(true, -1);
	CHECK(!sim_gps_told[0]);
	for (int i = 0; i < 5; i++)
		second(true, -1);
	CHECK(!strcmp(sim_gps_told, "$PCAS03,1,0,1,1,1,0,0,0,0,0,,,0,0*02\r\n"));
	shot("gps_mute");
	sim_gps_told[0] = 0;
	for (int i = 0; i < 20; i++)
		second(true, -1);
	CHECK(!sim_gps_told[0] && G.fix);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(!k.n && !strcmp(w.word, "Fix") && w.used == 9);
	sim_ms += 20000;
	gps_poll();
	run(1000);
	gps_sky(&k);
	gps_words(&k, &w);
	CHECK(!G.fix && !strcmp(w.word, "Not heard"));
	// with none in it there is no page of one
	ui_home();
	sim_no_gps = true;
	gps_start();
	CHECK(home_tiles() == 14);
	press('g');
	CHECK(on("Tropo Deck"));
	sim_no_gps = false;
	gps_start();
	CHECK(home_tiles() == 15);
	for (int i = 0; i < 70; i++)		// (and so that the navigation has its place again)
		second(true, 0);
	fixes = had;
}

// ---- The bar says what the keys do, on every page -------------------------------------------------------------------
static uint16_t before[LCD_W * LCD_H];
static screen_t *was_top;
static int was_sel;
static void look(void)
{
	toast[0] = 0;
	ui_dirty();
	ui_run_once();
	memcpy(before, hw_fb(), sizeof(before));
	was_top = ui_top();
	was_sel = was_top->sel;
}
static bool changed(void)		// something is not as it was when it was looked at, the status bar apart
{
	ui_dirty();
	ui_run_once();
	return ui_top() != was_top || memcmp(before + UI_BAR * LCD_W, hw_fb() + UI_BAR * LCD_W, sizeof(before) - 2 * UI_BAR * LCD_W) != 0;
}
static bool on_bar(int key)
{
	for (int i = 0; i < nspots; i++)
		if (spots[i].key == key)
			return true;
	return false;
}

static void bar_ok(const char *page)
{
	ui_act_t a[UI_ACTS];
	ui_dirty();
	ui_run_once();
	const int n = acts_of(ui_top(), a);
	bool menu = on_bar(K_MENU), rest = false;
	for (int i = 0; i < nspots; i++) {
		SAY(spots[i].x >= 0 && spots[i].x + spots[i].w <= LCD_W, "%s: key %x is off the bar's end", page, spots[i].key);
		for (int j = 0; j < i; j++)
			SAY(spots[i].x >= spots[j].x + spots[j].w || spots[j].x >= spots[i].x + spots[i].w, "%s: keys %x and %x are over each other", page,
			    spots[i].key, spots[j].key);
	}
	for (int i = 0; i < n; i++) {
		menu |= a[i].label == UI_MENU;
		rest |= !on_bar(a[i].key);
		SAY(!a[i].label || strlen(a[i].label) <= 24, "%s: \"%s\" is a lot for the bar", page, a[i].label);
	}
	SAY(!rest || menu, "%s, row %d: some of it isn't on the bar, and the bar doesn't say where it is", page, ui_top()->sel);
	SAY(on_bar(K_BKSP) || on("Tropo Deck"), "%s: no way back on the bar", page);
}

static void map0(void) { scr_map_open(false); }
static void map1(void) { scr_map_open(true); }
static void sta1(void) { scr_station_open("ZL2TDK-9"); }
static void wpt1(void) { scr_waypoints_open(); press(K_OK); }
static void trip1(void) { scr_nav_menu(); (void)open_row("Trip computer"); }
static void courses1(void) { scr_nav_menu(); (void)open_row("Courses"); }
static void thread1(void) { scr_messages_open(); (void)open_row("ZL2TDK-9"); }
static void text1(void) { scr_compose("ZL2TDK-9"); }
static void num1(void) { scr_radio_open(); (void)open_row("Power"); }
static void pick1(void) { scr_radio_open(); (void)open_row("Calling level"); }
static void mic1(void) { scr_voice_open(); (void)open_row("Microphone test"); }
static void sure1(void) { ui_confirm("Really?", "Yes", NULL, NULL); }
static void nothing(void) { }
enum { TYPED = 1 };			// (what is typed there is a text, so any key does something)
static const struct { const char *name; void (*open)(void); int how; } page[] = {
	{ "Home", nothing, 0 }, { "Map", map0, 0 }, { "APRS map", map1, 0 }, { "Navigate", scr_nav_menu, 0 }, { "Pointer", scr_pointer_open, 0 },
	{ "Waypoints", scr_waypoints_open, 0 }, { "A waypoint", wpt1, 0 }, { "Trip", trip1, 0 }, { "Courses", courses1, 0 }, { "GPS", scr_gps_open, 0 },
	{ "Messages", scr_messages_open, 0 }, { "A conversation", thread1, TYPED }, { "A text", text1, TYPED }, { "A number", num1, TYPED },
	{ "A list to choose from", pick1, 0 }, { "Are you sure?", sure1, 0 }, { "Tropo Chat", scr_chat_open, TYPED }, { "Wi-Fi", scr_wifi_open, 0 },
	{ "Voice", scr_voice_open, 0 }, { "Microphone test", mic1, 0 }, { "Stations", scr_stations_open, 0 }, { "A station", sta1, 0 },
	{ "Weather", scr_weather_open, 0 }, { "Kestrel", scr_kestrel_open, 0 }, { "Phone app", scr_phone_open, 0 }, { "WSPR", scr_wspr_open, 0 },
	{ "CW", scr_cw_open, TYPED }, { "Radio", scr_radio_open, 0 }, { "Settings", scr_settings_open, 0 }, { "Controls", scr_controls_open, 0 },
	{ "Tablet or Pi", scr_tablet_open, 0 }, { "About", scr_about_open, 0 },
};
#define PAGES ((int)(sizeof(page) / sizeof(page[0])))

static settings_t as_was;
static void go(int p, int row)		// that page, as it was at first, with that row picked
{
	ui_home();
	if (cw_on())
		cw_mode(false, hw_ms());
	S = as_was;
	S.night = false;
	gfx_theme(false);
	run(100);				// (what was asked of the navigation is done a little later)
	navigate_stop();
	run(100);
	sel_call[0] = 0;
	center_on_me();
	zv = 14;
	ui_top()->sel = 0;
	page[p].open();
	run(100);
	if (row >= 0)
		ui_top()->sel = row;
	look();
}

static bool does(int p, int r, int k)	// that key does something there, and it isn't only that the page changes by itself
{
	for (int t = 0; t < 3; t++) {
		go(p, r);
		press(k);
		const bool with = changed();
		go(p, r);
		run(50);
		if (!with || changed())
			return false;
	}
	return true;
}

static void test_bar(void)
{
	as_was = S;
	for (int p = 0; p < PAGES; p++) {
		go(p, -1);
		const bool list = ui_top()->draw == list_draw;
		const int rows = list ? list_count((list_t *)ui_top()) : p == 0 ? ((list_t *)ui_top())->count(NULL) : 1, first = ui_top()->sel;
		if (list) {			// (a page of facts, or one with nothing on it, can have none that is picked)
			SAY(rows == 0 || !row_says((list_t *)ui_top(), first) || !list_verb((list_t *)ui_top(), first), "%s begins on a row that can't be picked", page[p].name);
		}
		for (int r = list || p == 0 ? 0 : -1; r < (list || p == 0 ? rows : 0); r++) {
			go(p, r);
			if (list && row_says((list_t *)ui_top(), r))
				continue;
			const bool jumps = list && rows > list_vis((list_t *)ui_top());	// (in a long list letters go to rows)
			char where[60];
			snprintf(where, sizeof(where), "%s, row %d", page[p].name, r);
			bar_ok(where);
			// each key that it names, on the bar or in the menu, does something; and OK only where it is named
			ui_act_t a[UI_ACTS];
			const int n = acts_of(ui_top(), a);
			bool ok = false;
			for (int i = 0; i < n; i++) {
				const int k = a[i].key;
				char what[60];
				if (k == K_BKSP)
					continue;
				snprintf(what, sizeof(what), "%s", a[i].more && a[i].more[0] ? a[i].more : a[i].label);
				ok |= k == K_OK || k == K_ENTER;
				go(p, r);
				if (k == UI_UD || k == UI_LR) {
					press(k == UI_UD ? K_DOWN : K_RIGHT);
					bool did = changed();
					press(k == UI_UD ? K_UP : K_LEFT);
					press(k == UI_UD ? K_UP : K_LEFT);
					SAY(did || changed(), "%s: rolling the ball does nothing", where);
				} else {
					press(k);
					SAY(changed() || cw_on(), "%s: \"%s\" does nothing", where, what);
				}
			}
			if (!ok) {
				go(p, r);
				press(K_OK);
				SAY(!changed(), "%s: OK does something, and the bar doesn't say so", where);
			}
			// ... and there is no other key that does anything
			for (int k = ' '; !(page[p].how & TYPED) && k < 0x7F; k++) {
				bool said = k == '$' || (p == 0 && k != ' ');		// (Home's are on its tiles)
				for (int i = 0; i < n; i++)
					said |= a[i].key == k || (k >= 'A' && k <= 'Z' && a[i].key == k + 32) || (a[i].key == 'i' && k == '+') ||
						(a[i].key == 'o' && k == '-') || (a[i].key == 'c' && (k == ' ' || (k | 32) == 'g'));
						// (the same by another key; and G on the map says what to do first)
				if (said || jumps)
					continue;
				SAY(!does(p, r, k), "%s: '%c' does something that nothing tells", where, k);
			}
		}
		// $ (and the ball held) has the menu everywhere, and Back leaves it as it was
		go(p, -1);
		if (!strcmp(page[p].name, "A text"))	// (there it is the way out: Backspace deletes)
			continue;
		press(K_MENU);
		SAY(ui_top() == menu_scr(), "%s: $ has no menu", page[p].name);
		bar_ok("a menu");
		press(K_BKSP);
		run(300);			// (whatever it does four times a second, too)
		SAY(ui_top() == was_top && ui_top()->sel == was_sel, "%s: not as it was after its menu", page[p].name);
		go(p, -1);
		press(K_BKSP);
		SAY(p == 0 ? on("Tropo Deck") : ui_top() != was_top, "%s: Backspace doesn't go back", page[p].name);
	}
	S = as_was;
	settings_save();
	ui_home();
}

// ---- The map --------------------------------------------------------------------------------------------------------
static bool one_more(const nav_wpt_t *w, void *c) { (void)w; ++*(int *)c; return true; }
static int marks(void) { int n = 0; navigate_wpt_each(one_more, &n); return n; }
static void test_map(void)
{
	nav_view_t v;
	ui_home();
	run(3000);
	press('m');
	CHECK(on("Map") && !panned && zv == 14);
	const int had = marks();
	// a press of the ball marks nothing: it has the menu, whose first row does that, and says where
	press(K_OK);
	CHECK(on("Map menu") && marks() == had && !strcmp(row_at(0).label, "Mark a waypoint where I am") && row_at(0).key == 'w' && strstr(mn.about, "Where you are"));
	press(K_BKSP);
	CHECK(on("Map") && marks() == had);
	press(K_MENU);				// ... and so has the ball held, and $
	CHECK(on("Map menu"));
	press(K_OK);
	CHECK(on("Map") && strstr(toast, "marked"));
	run(500);				// (it goes onto the card)
	CHECK(marks() == had + 1);
	press('W');
	run(500);
	CHECK(marks() == had + 2);
	// each step that the ball is rolled counts. By itself it is a little way, to put the crosshair on a spot
	double x0 = cx, y0 = cy;
	run(1000);
	sim_roll(1, 0);
	run(500);
	CHECK(panned && fabs(cx - x0 - STEP_LEAST) < 1e-3 && cy == y0);
	sim_roll(-1, 0);
	run(500);
	CHECK(fabs(cx - x0) < 1e-3);
	for (int i = 0; i < 5; i++) {		// slowly on: a little each
		sim_roll(0, -1);
		run(200);
	}
	run(500);
	CHECK(fabs(y0 - cy - 5 * STEP_LEAST) < 1e-3);
	// a flick of the thumb: a screen, or not much less; it glides there, always on and less and less, and is still then
	run(1000);
	y0 = cy;
	double was = cy, step = 0;
	int pictures = 0;
	for (int i = 0; i < 8; i++) {
		sim_roll(0, 1);
		sim_ms += 20;
		ui_run_once();
		CHECK(cy >= was);
		was = cy;
	}
	for (; ui_again() && pictures < 100; pictures++) {
		const double at = cy;
		sim_ms += 60;
		ui_run_once();
		CHECK(cy > at && (pictures == 0 || cy - at < step));
		step = cy - at;
	}
	SAY(pictures >= 3 && pictures <= 12 && cy - y0 > 180 && cy - y0 < 330, "a flick: %d pictures more, %.0f dots", pictures, cy - y0);
	was = cy;
	run(1000);
	CHECK(cy == was);
	// faster is further, for as many steps
	double went[4];
	static const int gap[4] = { 20, 45, 90, 160 };
	for (int g = 0; g < 4; g++) {
		run(1000);
		x0 = cx;
		for (int i = 0; i < 10; i++) {
			sim_roll(1, 0);
			sim_ms += (uint32_t)gap[g];
			ui_run_once();
		}
		run(1000);
		went[g] = cx - x0;
	}
	SAY(went[0] > went[1] * 1.1 && went[1] > went[2] * 1.3 && went[2] > went[3] * 1.5 && went[3] < 100, "%.0f %.0f %.0f %.0f", went[0], went[1], went[2], went[3]);
	// back the other way: what was left of the first is dropped, and it is a little again
	for (int i = 0; i < 8; i++)
		sim_roll(1, 0);
	ui_run_once();
	x0 = cx;
	sim_roll(-1, 0);
	run(1000);
	CHECK(x0 - cx > STEP_LEAST - 1 && x0 - cx < STEP_LEAST + 1);
	// a key while it glides: it is done where the crosshair is seen
	for (int i = 0; i < 8; i++)
		sim_roll(0, 1);
	ui_run_once();
	y0 = cy;
	CHECK(ui_again());
	press(K_OK);
	CHECK(on("Map menu"));
	press(K_BKSP);
	run(1000);
	CHECK(on("Map") && cy == y0);
	// the picture that is drawn while the thumb is still isn't drawn over and over
	run(3000);
	CHECK(!ui_again());
	shot("u1_crosshair");
	// what is done at the crosshair says so
	press(K_OK);
	CHECK(on("Map menu") && !strcmp(row_at(0).label, "Mark a waypoint at the crosshair") && !strcmp(row_at(1).label, "Go to the crosshair") && strstr(mn.about, "crosshair") && strstr(mn.about, "from you"));
	shot("u2_map_menu");
	press(K_DOWN);
	press(K_OK);
	navigate_view(&v);
	CHECK(on("Map") && v.target.kind != NAV_TARGET_NONE && abs(v.target.lat - clat) < 200 && abs(v.target.lon - clon) < 200);
	press(K_OK);
	CHECK(!strncmp(row_at(2).label, "Stop going to ", 14) && row_at(2).key == 's');
	press('s');				// (a key that the menu shows works on it too)
	navigate_view(&v);
	CHECK(on("Map") && v.target.kind == NAV_TARGET_NONE);
	press('c');
	CHECK(!panned && !sel_call[0]);
	press(' ');
	CHECK(!panned && on("Map"));
	press('g');				// nowhere to go to: it says what to do first
	navigate_view(&v);
	CHECK(v.target.kind == NAV_TARGET_NONE && strstr(toast, "Roll the ball"));
	// in and out, to the ends and no further
	press('i');
	CHECK(zv == 15);
	press('o');
	press('-');
	CHECK(zv == 13);
	press('+');
	CHECK(zv == 14);
	for (int i = 0; i < 9; i++)
		press('i');
	CHECK(zv == ZMAX_DIGITAL && strstr(toast, "close"));
	for (int i = 0; i < 20; i++)
		press('o');
	CHECK(zv == ZMIN && strstr(toast, "far out"));
	for (int i = 0; i < 9; i++)
		press('i');
	CHECK(zv == 14);
	// stations: the next one picked, and the ball is that one's
	press('n');				// (on the other map there is no next one)
	CHECK(on("Map") && !sel_call[0]);
	press('h');
	press('n');
	CHECK(on("APRS map") && sel_call[0]);
	char who[12];
	snprintf(who, sizeof(who), "%s", sel_call);
	shot("u3_station");
	press(K_OK);
	CHECK(on(who));
	press(K_BKSP);
	CHECK(on("APRS map") && !strcmp(sel_call, who));
	press(K_MENU);
	CHECK(on("APRS map menu") && !strncmp(row_at(0).label, who, strlen(who)) && row_at(0).key == K_OK && !strncmp(row_at(1).label, "Go to ", 6));
	press(K_OK);
	CHECK(on(who));
	press(K_BKSP);
	press('g');
	navigate_view(&v);
	CHECK(v.target.kind != NAV_TARGET_NONE && !strncmp(v.target.name, who, strlen(v.target.name)));
	press('s');
	sim_roll(1, 0);				// away from it: the ball is the map's again
	run(300);
	CHECK(!sel_call[0]);
	press(K_OK);
	CHECK(on("APRS map menu") && !strcmp(row_at(0).label, "Mark a waypoint at the crosshair"));
	press(K_BKSP);
	press('h');
	CHECK(on("Map"));
	press('c');
	press(K_BKSP);
	CHECK(on("Tropo Deck"));
}

// ---- The editors ----------------------------------------------------------------------------------------------------
static char given[ED_MAX + 1];
static int ngiven;
static int32_t gave;
static void take(const char *t, void *c) { (void)c; snprintf(given, sizeof(given), "%s", t); ngiven++; }
static void take_n(int32_t n, void *c) { (void)c; gave = n; ngiven++; }
static void test_editors(void)
{
	ui_home();
	ui_edit_verb("Send");
	ui_edit_text("To me", "", 40, ED_TEXT, take, NULL);
	run(50);
	CHECK(on("To me") && on_bar(K_ENTER) && on_bar(K_MENU) && !strcmp(ed.verb, "Send"));
	type("on my way");
	for (int i = 0; i < 3; i++)
		press(K_LEFT);
	type("long ");
	CHECK(!strcmp(ed.buf, "on my long way") && ed.at == 11);
	for (int i = 0; i < 5; i++)
		press(K_BKSP);
	CHECK(!strcmp(ed.buf, "on my way") && ed.at == 6);
	press(K_UP);
	CHECK(ed.at == 0);
	press(K_BKSP);				// nothing before it: nothing goes, and it stays
	CHECK(on("To me") && !strcmp(ed.buf, "on my way"));
	press(K_LEFT);
	CHECK(ed.at == 0);
	press(K_DOWN);
	press(K_RIGHT);
	CHECK(ed.at == 9);
	// away from it: asked, when something would be lost
	press(K_MENU);
	CHECK(on("Are you sure?") && ui_top()->sel == 0);
	press(K_OK);				// No
	CHECK(on("To me") && !strcmp(ed.buf, "on my way"));
	press(K_MENU);
	press(K_DOWN);
	press(K_OK);
	CHECK(on("Tropo Deck") && ngiven == 0);
	ui_edit_text("Name", "HUT", 8, ED_UPPER, take, NULL);
	run(50);
	press(K_MENU);				// nothing changed, nothing asked
	CHECK(on("Tropo Deck") && ngiven == 0);
	ui_edit_text("Name", "HUT", 8, ED_UPPER, take, NULL);
	run(50);
	CHECK(!strcmp(ed.verb, "Keep"));	// (the one before had a word of its own)
	press(K_LEFT);
	type("3a");
	press(K_ENTER);
	CHECK(on("Tropo Deck") && ngiven == 1 && !strcmp(given, "HU3AT"));
	ui_edit_text("Name", "x", 8, ED_TEXT, take, NULL);
	run(50);
	press(K_BKSP);
	CHECK(on("Name"));
	press(K_BKSP);				// empty: Back
	CHECK(on("Tropo Deck") && ngiven == 1);
	// over more lines: up and down keep to the column, and what is typed goes in where the cursor is
	ui_edit_text("Long", "one two three four five six seven eight nine ten eleven twelve thirteen fourteen", 200, ED_TEXT, take, NULL);
	run(50);
	const int len = (int)strlen(ed.buf);
	press(K_UP);
	const int second = ed.at;
	press(K_UP);
	const int first = ed.at;
	CHECK(second < len && first < second && first > 0);
	press(K_DOWN);
	press(K_DOWN);
	CHECK(ed.at == len);
	press(K_ENTER);
	CHECK(ngiven == 2);
	// a number: the ball, or typed, with the letters that have the digits on them
	ui_edit_num("Power", 10, -9, 22, 1, 0, "dBm", take_n, NULL);
	run(50);
	press(K_UP);
	press(K_UP);
	press(K_DOWN);
	press(K_OK);
	CHECK(ngiven == 3 && gave == 11);
	ui_edit_num("Trim", 0, -2000, 2000, 5, 2, "ppm", take_n, NULL);
	run(50);
	type("-wm");
	press(' ');
	type("e");
	CHECK(!strcmp(ne.typed, "-1.02"));
	press(K_BKSP);
	press('r');
	press(K_OK);
	CHECK(ngiven == 4 && gave == -103);
	ui_edit_num("Power", 10, -9, 22, 1, 0, "dBm", take_n, NULL);
	run(50);
	type("99");
	press(K_OK);
	CHECK(on("Power") && ngiven == 4 && strstr(toast, "Out of range"));
	press(K_BKSP);
	press(K_BKSP);
	press(K_BKSP);
	CHECK(on("Tropo Deck") && ngiven == 4);
}

// ---- Home, and the page about the controls ----------------------------------------------------------------------------
static void test_home(void)
{
	static const struct { char k; const char *page; } is[] = {
		{ 'm', "Map" }, { 'a', "APRS map" }, { 'n', "Navigate" }, { 't', "Messages" }, { 'v', "Voice" }, { 'h', "Stations heard" }, { 'w', "Weather" },
		{ 'k', "Kestrel" }, { 'p', "Phone app" }, { 'b', "WSPR beacon" }, { 'c', "CW" }, { 'r', "Radio" }, { 'g', "GPS" }, { 's', "Settings" }, { 'i', "About" },
	};
	for (unsigned i = 0; i < sizeof(is) / sizeof(is[0]); i++)
		for (int big = 0; big < 2; big++) {
			ui_home();
			press(big ? is[i].k - 32 : is[i].k);
			SAY(on(is[i].page), "Home: %c opens %s", is[i].k, ui_top()->title);
			ui_home();
			SAY(ui_top()->sel == (int)i, "Home: %c leaves tile %d picked", is[i].k, ui_top()->sel);
			run(50);
			if (cw_on())
				cw_mode(false, hw_ms());
		}
	// four beside each other: right and left go through them all, up and down stay in their column
	ui_home();
	ui_top()->sel = 0;
	for (int i = 0; i < 15; i++) {
		CHECK(ui_top()->sel == i);
		press(K_RIGHT);
	}
	CHECK(ui_top()->sel == 0);
	press(K_LEFT);
	CHECK(ui_top()->sel == 14);
	press(K_UP);
	CHECK(ui_top()->sel == 10);
	press(K_DOWN);
	press(K_DOWN);
	CHECK(ui_top()->sel == 2);
	press(K_RIGHT);
	press(K_UP);				// (its last row is a short one)
	CHECK(ui_top()->sel == 11);
	press(K_DOWN);
	CHECK(ui_top()->sel == 3);
	press(K_BKSP);
	CHECK(on("Tropo Deck"));
	press('?');
	CHECK(on("Controls"));
	press(K_OK);
	CHECK(on("Tropo Deck"));
}

static void test_first(void)
{
	start();
	CHECK(on("Controls"));			// before anything else, once
	shot("u0_controls");
	press(K_OK);
	CHECK(on("Tropo Deck"));
	start();
	CHECK(on("Tropo Deck"));
	press('s');
	CHECK(on("Settings") && open_row("How the controls work") && on("Controls"));
	press(K_BKSP);
	CHECK(on("Settings"));
	ui_home();
}

// The menu: what is under the last thing that can be done there is seen before it goes round to the first
static void test_menu(void)
{
	ui_home();
	press('a');
	press('n');
	press(K_MENU);
	const int n = mn.n, vis = list_vis(&mn.l), all = mn_count(NULL);
	CHECK(on("APRS map menu") && n > 8 && all > vis);
	for (int i = 1; i < n; i++)
		press(K_DOWN);
	CHECK(ui_top()->sel == n - 1);
	for (int i = 0; i < 20 && ui_top()->top + vis < all; i++)
		press(K_DOWN);
	CHECK(ui_top()->sel == n - 1 && ui_top()->top + vis == all);
	shot("u4_menu_end");
	press(K_DOWN);
	CHECK(ui_top()->sel == 0);
	press(K_UP);
	CHECK(ui_top()->sel == n - 1);
	press('c');
	CHECK(on("APRS map") && !panned);
	ui_home();
	// the same, with a row's own words: which switch it is
	press('s');
	for (int i = 0; strcmp(row_at(ui_top()->sel).label, "Keyboard light") && i < 30; i++)
		press(K_DOWN);
	const uint8_t light = S.kb_light;
	press(K_MENU);
	CHECK(on("Settings menu") && !strcmp(row_at(0).label, light ? "Turn off: Keyboard light" : "Turn on: Keyboard light"));
	press(K_OK);
	CHECK(on("Settings") && S.kb_light != light && !strcmp(row_at(ui_top()->sel).label, "Keyboard light"));
	press(K_OK);
	CHECK(S.kb_light == light);
	ui_home();
}

// ---- Fingers ----------------------------------------------------------------------------------------------------------
static int home_y0(void) { return UI_BAR + 2 + 40 + 13 + 6 + 4; }	// (in the first row of tiles, with one line or none over them)
static int row_named(const char *label)
{
	for (int i = 0; i < list_count((list_t *)ui_top()); i++)
		if (!strcmp(row_at(i).label, label))
			return i;
	return -1;
}
static screen_t *was_under(void) { return depth > 1 ? stack[depth - 2] : NULL; }
static bool tap_key(int key)
{
	for (int i = 0; i < nspots; i++)
		if (spots[i].key == key) {
			tap(spots[i].x + spots[i].w / 2, UI_END + UI_FOOT / 2);
			return true;
		}
	return false;
}
static void test_fingers(void)
{
	// none there: nothing happens, and the settings say so
	sim_touch_there = false;
	ui_home();
	tap(40, home_y0());
	CHECK(on("Tropo Deck"));
	press('s');
	const int at = row_named("Touch screen");
	CHECK(at > 0 && !strcmp(row_at(at).value, "none found") && row_says((list_t *)ui_top(), at));
	sim_touch_there = true;
	ui_dirty();
	run(50);
	CHECK(!strcmp(row_at(at).value, "On") && !row_says((list_t *)ui_top(), at));
	// a tile opens; a row is picked by the first tap, and the next is OK; Back on the bar goes back
	ui_home();
	run(50);
	tap(LCD_W / 8 + LCD_W / 4 * 3, home_y0() + 12);		// (the fourth: Messages)
	CHECK(on("Messages"));
	tap(100, UI_BAR + 2 + UI_ROW + 8);
	CHECK(on("Messages") && ui_top()->sel == 1);
	tap(100, UI_BAR + 2 + UI_ROW + 8);
	CHECK(on("To everyone"));				// (it says so, all the time that one is written)
	CHECK(tap_key(K_BKSP) && on("To everyone") && tap_key(K_BKSP) && on("Messages"));
	tap(100, UI_BAR + 2 + 2 * UI_ROW + 8);
	CHECK(on("Messages") && ui_top()->sel == 2);
	tap(100, UI_BAR + 2 + 2 * UI_ROW + 8);
	CHECK(on("To (callsign)"));
	CHECK(tap_key(K_BKSP) && on("Messages"));
	CHECK(tap_key(K_OK) && on("To (callsign)"));
	CHECK(tap_key(K_MENU) && on("Messages"));
	hold(100, UI_BAR + 2 + 8);
	CHECK(on("Messages menu") && was_under()->sel == 0);
	tap(100, UI_BAR + 2 + 8);
	CHECK(on("Tropo Chat"));
	ui_home();
	// a list goes with the finger, and what is picked stays in sight
	press('s');
	const int vis = list_vis((list_t *)ui_top()), n = list_count((list_t *)ui_top());
	CHECK(n > vis && ui_top()->top == 0);
	drag(150, 180, 150, 60);
	CHECK(ui_top()->top == (n - vis < 6 ? n - vis : 6) && ui_top()->sel >= ui_top()->top && ui_top()->sel < ui_top()->top + vis && on("Settings"));
	drag(150, 60, 150, 200);
	CHECK(ui_top()->top == 0);
	// a number: up and down at its arrows
	ui_home();
	ui_edit_num("Power", 10, -9, 22, 1, 0, "dBm", take_n, NULL);
	run(50);
	tap(160, UI_BAR + 25);
	tap(160, UI_BAR + 25);
	tap(160, UI_BAR + 117);
	CHECK(ne.v == 11);
	// the map: under the finger, wherever it goes; a tap puts the crosshair there; held, its menu for that place
	ui_home();
	press('m');
	press('c');
	const double x0 = cx, y0 = cy;
	drag(200, 150, 120, 110);
	CHECK(panned && cx - x0 == 80 && cy - y0 == 40);
	tap(100, 60);
	CHECK(on("Map") && cx - x0 == 80 + 100 - LCD_W / 2 && cy - y0 == 40 + 60 - (MAP_Y + MAP_H / 2));
	const int had = marks();
	hold(220, 170);
	CHECK(on("Map menu") && marks() == had && !strcmp(row_at(0).label, "Mark a waypoint at the crosshair") && cx - x0 == 80 + 100 - LCD_W / 2 + 220 - LCD_W / 2);
	press(K_BKSP);
	const int z = zv;
	tap(ZB_X + ZB_W / 2, ZB_Y + ZB_W / 2);
	CHECK(zv == z + 1);
	tap(ZB_X + ZB_W / 2, ZB_Y + ZB_W + 8 + ZB_W / 2);
	CHECK(zv == z && tap_key('i') && zv == z + 1 && tap_key('o') && zv == z);
	CHECK(tap_key('c') && !panned);
	// a station under the finger is picked, and the next tap on the bar is that one's
	press('h');
	press('o');
	press('o');
	int sx = 0, sy = 0;
	char who[12] = "";
	for (int i = 0; i < sta_count(); i++)
		if (sta_at(i)->pos) {
			snprintf(who, sizeof(who), "%s", sta_at(i)->call);
			to_screen(sta_at(i)->lat, sta_at(i)->lon, &sx, &sy);
			if (sx > 10 && sx < 250 && sy > 50 && sy < 200)
				break;
		}
	tap(sx + 5, sy - 5);
	CHECK(!strcmp(sel_call, who));
	CHECK(tap_key(K_OK) && on(who));
	ui_home();
	// turned off: none of it, and it is remembered
	press('s');
	CHECK(open_row("Touch screen") && !ui_fingers());
	tap(100, UI_BAR + 30);
	CHECK(on("Settings") && !strcmp(row_at(ui_top()->sel).label, "Touch screen"));
	fingers_on = -1;
	CHECK(!ui_fingers());
	press(K_OK);
	CHECK(ui_fingers());
	fingers_on = -1;
	CHECK(ui_fingers());
	sim_touch_there = false;
	ui_home();
}

// ---- Anything at all --------------------------------------------------------------------------------------------------
static int shake(unsigned seed, int steps)
{
	static const int ks[] = { K_UP, K_DOWN, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_OK, K_BKSP, K_BKSP, K_MENU, ' ', '?', '4', '.', '-', '+' };
	srand(seed);
	start();
	press(K_OK);
	furnish();
	as_was = S;
	sim_touch_there = true;
	for (int i = 0; i < steps; i++) {
		const int x = rand() % (LCD_W + 20) - 10, y = rand() % (LCD_H + 20) - 10;
		if (rand() % 60 == 0)
			go(rand() % PAGES, -1);
		if (rand() % 400 == 0)
			run(61000);			// the screen goes out: the next key only puts it on
		switch (rand() % 9) {
		case 0: tap(x, y); break;
		case 1: hold(x, y); break;
		case 2: drag(x, y, x + rand() % 200 - 100, y + rand() % 200 - 100); break;
		case 3: press('a' + rand() % 26); break;
		case 4: sim_finger(rand() % 2, x, y); run(50); break;
		case 5: (void)(nspots && tap_key(spots[rand() % nspots].key)); break;
		default: press(ks[(unsigned)rand() % (sizeof(ks) / sizeof(ks[0]))]); break;
		}
		if (rand() % 200 == 0)
			sim_touch_there = !sim_touch_there;
		const int was = fails;
		if (!ui_out())
			bar_ok(ui_top()->title ? ui_top()->title : "?");
		if (ui_top()->draw == list_draw) {
			const list_t *l = (const list_t *)ui_top();
			const int n = l->count(l->ctx);
			CHECK(l->s.sel >= 0 && l->s.top >= 0 && (n == 0 || (l->s.sel < n && l->s.sel >= l->s.top)));
		}
		CHECK(zv >= ZMIN && zv <= ZMAX_DIGITAL && depth > 0 && depth <= STACK && ed.at >= 0 && ed.at <= (int)strlen(ed.buf));
		if (fails != was) {
			printf("shake %u: after %d of them, on %s\n", seed, i, ui_top()->title ? ui_top()->title : "a page with no title");
			return 1;
		}
	}
	printf("shake %u: %d keys and fingers, nothing wrong\n", seed, steps);
	return 0;
}

// The screen goes out once nothing has been pressed for a while, and what is pressed then only puts it on again
static uint32_t drawn_sum(void)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < LCD_W * LCD_H; i++)
		h = (h ^ hw_fb()[i]) * 16777619u;
	return h;
}
static void put_out(void)
{
	ui_set_off(2);
	press('q');			// (nothing's key on Home)
	run(61000);
	CHECK(ui_out() && sim_screen_off);
}
static void test_out(void)
{
	sim_touch_there = true;
	ui_home();
	run(3000);
	// in the settings: beside the brightness, and there at once
	press('s');
	const int at = row_named("Screen off after");
	CHECK(at > 0 && !strcmp(row_at(at).value, "Never") && !strcmp(row_at(at - 1).label, "Brightness"));
	while (ui_top()->sel != at)
		press(K_DOWN);
	press(K_OK);
	CHECK(on("Screen off after") && ui_top()->sel == 5);
	shot("off");
	for (int i = 0; i < 4; i++)
		press(K_UP);
	press(K_OK);
	CHECK(on("Settings") && ui_off() == 1 && !strcmp(row_at(at).value, "30 s"));
	run(29000);
	CHECK(!ui_out() && !sim_screen_off);
	run(2000);
	CHECK(ui_out() && sim_screen_off);
	// nothing is drawn while it is out, though the clock goes on; a key only puts it on: the page is as it was
	const uint32_t was = drawn_sum();
	const int sel = ui_top()->sel;
	run(130000);
	CHECK(ui_out() && drawn_sum() == was);
	press(K_BKSP);
	CHECK(!ui_out() && !sim_screen_off && on("Settings") && ui_top()->sel == sel && drawn_sum() != was);
	press(K_BKSP);
	CHECK(on("Tropo Deck"));
	// a minute; something pressed starts it again
	ui_set_off(2);
	run(50000);
	press('q');
	run(50000);
	CHECK(!ui_out());
	run(11000);
	CHECK(ui_out());
	// the ball: a roll of it puts the screen on, all of that roll and no more; the press as well
	const int home = ui_top()->sel;
	for (int i = 0; i < 4; i++)
		sim_key(K_RIGHT);
	run(50);
	CHECK(!ui_out() && ui_top()->sel == home);
	press(K_RIGHT);
	CHECK(ui_top()->sel == home);
	run(500);
	press(K_RIGHT);
	CHECK(ui_top()->sel != home);
	press(K_LEFT);
	put_out();
	press(K_OK);
	CHECK(!ui_out() && on("Tropo Deck"));
	put_out();
	press(K_MENU);			// (held)
	CHECK(!ui_out() && on("Tropo Deck"));
	put_out();
	press('m');			// and typed words: the first letter
	CHECK(!ui_out() && on("Tropo Deck"));
	press('m');
	CHECK(on("Map"));
	ui_home();
	// a finger, until it is let go
	put_out();
	tap(LCD_W / 8 + LCD_W / 4 * 3, home_y0() + 12);
	CHECK(!ui_out() && on("Tropo Deck"));
	tap(LCD_W / 8 + LCD_W / 4 * 3, home_y0() + 12);
	CHECK(on("Messages"));
	ui_home();
	put_out();
	hold(LCD_W / 8, home_y0() + 12);
	CHECK(!ui_out() && on("Tropo Deck"));
	put_out();
	ui_set_fingers(false);		// with the touch screen turned off it is no input
	tap(100, 100);
	CHECK(ui_out());
	press('q');
	run(50000);
	tap(100, 100);
	run(11000);
	CHECK(ui_out());
	ui_set_fingers(true);
	// the ball held with the screen out starts no recording, and keys no Morse
	press('q');
	press('v');
	CHECK(on("Voice"));
	put_out();
	sim_cw_key = true;
	run(3000);
	CHECK(!voice_busy() && !hw_cw_key());
	sim_cw_key = false;
	ui_home();
	press('q');
	// a new message puts it on, and says who it is from. Ones that were there already don't
	put_out();
	scr_messages_poll();
	run(1000);
	CHECK(ui_out());
	aprs_on_deliver("ZL2XYZ-7", "ZL0TST-7", TL_PT_TEXT, (const uint8_t *)"On my way", 9, TL_L_FSK15K, -80);
	scr_messages_poll();
	run(50);
	CHECK(!ui_out() && !strcmp(toast, "Message from ZL2XYZ-7"));
	shot("off_message");
	scr_messages_poll();
	run(61000);
	scr_messages_poll();
	CHECK(ui_out());
	// kept over a restart; and what isn't one of them is as it comes
	const uint8_t odd = 77;
	ui_set_off(4);
	off_at = -1;
	CHECK(ui_off() == 4);
	hw_kv_set("screen_off", &odd, 1);
	off_at = -1;
	CHECK(ui_off() == 1);
	ui_set_off(-1);
	ui_set_off(UI_OFF_N);
	CHECK(ui_off() == 1);
	// never
	press('q');
	ui_set_off(UI_OFF_N - 1);
	run(3600000);
	CHECK(!ui_out());
	ui_home();
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	sim_ms = 5000;
	sim_sd = "/tmp/tdeck-ui";
	sim_flash = "/tmp/tdeck-ui-flash";
	(void)!system("rm -rf /tmp/tdeck-ui /tmp/tdeck-ui-flash && mkdir -p /tmp/tdeck-ui /tmp/tdeck-ui-flash");
	tnb_glue_init();
	app_navigate_init();
	gps_start();
	chatting_start();
	net_boot();
	if (argc > 3 && !strcmp(argv[1], "--shake"))
		return shake((unsigned)atoi(argv[2]), atoi(argv[3]));
	if (argc > 1)
		pics = argv[1];
	CHECK(ui_off() == 1 && !strcmp(ui_off_names[ui_off()], "30 s"));	// (as it comes)
	ui_set_off(UI_OFF_N - 1);		// never: until its own test
	test_first();
	furnish();
	if (getenv("MAP_CARD"))
		return look_over();
	test_home();
	test_map();
	test_world();
	test_closer();
	test_names();
	test_gps();
	test_night();
	test_menu();
	test_editors();
	test_fingers();
	test_out();
	test_bar();
	tl_link_free(&LINK);
	printf("controls: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
