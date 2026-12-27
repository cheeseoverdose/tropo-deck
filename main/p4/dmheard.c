// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: who the radio hears by packet, and what APRS says of them (Tropo Pi's APRS page). While packet is on the
// radio hands over every frame on its channel (dmpkt.c): each station is a line here, with when and how it was heard; and one
// that sends APRS has its place, on the map too, what it is, how it moves, what it says and its weather. An object or an item
// (a repeater, an event) is a line of its own, and so is what an iGate passes on from the internet. They are kept until the P4
// is switched off
#include "dmapp.h"
#include "pkt.h"
#include "aprs/aprs_fmt.h"
#include "navigate/nav_geo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HK_STATION, HK_OBJECT, HK_ITEM };
#define HEARD	120
#define WAY	24			// places it has been, 25 m or more from one to the next
#define OLD_MS	(30u * 60000u)
typedef struct {
	char call[PK_CALL];		// or an object's name
	char by[PK_CALL];		// who says so of an object; or the iGate that had it from the internet
	uint8_t kind, nway;
	bool igate, pos, wx, in_mice;
	bool heard;			// by itself: not only named by another
	uint32_t count, ms, utc;	// when it was heard last
	uint32_t direct_ms;		// ... and with no digipeater in between; 0: never
	char via[72];
	char how[6];			// what kind of frame that was
	char said[84];			// its text, when it isn't APRS
	int32_t lat, lon, alt;
	uint32_t pos_ms, wx_ms;
	char sym[2];
	uint16_t course, kn;
	char comment[72], status[72];
	uint8_t mice;			// what its Mic-E message is
	aprs_wx_report_t w;
	struct { int32_t lat, lon; } way[WAY];
} hs_t;
static EXT_BSS hs_t hs[HEARD];		// the one heard last is first. (Under the lock)
static int nhs;
static uint32_t serial;

// ---- Hearing them: from the cable's task, with the lock held -------------------------------------------------------
static hs_t *entry(const char *call, int kind)	// moved to the front, or a new one there
{
	int i = 0;
	while (i < nhs && !(hs[i].kind == kind && !strcmp(hs[i].call, call)))
		i++;
	static EXT_BSS hs_t it;
	if (i < nhs) {
		it = hs[i];
	} else {
		memset(&it, 0, sizeof(it));
		snprintf(it.call, sizeof(it.call), "%s", call);
		it.kind = (uint8_t)kind;
		if (nhs < HEARD)
			nhs++;
		else
			i = HEARD - 1;		// the one that has been quiet the longest makes room
	}
	memmove(&hs[1], &hs[0], sizeof(hs[0]) * (size_t)i);
	hs[0] = it;
	serial++;
	return &hs[0];
}

static void plain(char *out, size_t n, const uint8_t *t, int len)	// its text in the screens' letters, on one line
{
	char b[PK_FRAME_MAX + 1];
	dm_from_air(b, sizeof(b), t, len);
	size_t k = 0;
	for (const char *p = b; *p && k < n - 1; p++) {
		const char c = *p == '\n' || *p == '\t' ? ' ' : *p;
		if (c == ' ' && (!k || out[k - 1] == ' '))
			continue;
		out[k++] = c;
	}
	while (k && out[k - 1] == ' ')
		k--;
	out[k] = 0;
}

// What an APRS comment has in it that isn't for reading: the height, which is taken from it already; its power and aerial, a
// range, and the last figures of its place
static void readable(char *t)
{
	static const struct { const char *with; int n; bool first; } drop[] = { { "/A=", 9, false }, { "PHG", 7, true }, { "RNG", 7, true }, { "DFS", 7, true } };
	for (size_t i = 0; i < sizeof(drop) / sizeof(drop[0]); i++) {
		char *p = strstr(t, drop[i].with);
		if (!p || (drop[i].first && p != t) || (int)strlen(p) < drop[i].n)
			continue;
		bool figures = true;
		for (int k = 3; k < drop[i].n; k++)
			figures &= (p[k] >= '0' && p[k] <= '9') || (k == 3 && p[k] == '-');
		if (figures)
			memmove(p, p + drop[i].n, strlen(p + drop[i].n) + 1);
	}
	for (char *p = t; (p = strchr(p, '!')) != NULL; p++)
		if ((p[1] == 'w' || p[1] == 'W') && p[2] && p[3] && p[4] == '!') {
			memmove(p, p + 5, strlen(p + 5) + 1);
			break;
		}
	size_t at = strspn(t, " /"), n = strlen(t);
	memmove(t, t + at, n - at + 1);
	for (n = strlen(t); n && t[n - 1] == ' ';)
		t[--n] = 0;
}

static void when_heard(hs_t *h, const pk_frame_t *f)
{
	h->ms = hw_ms();
	h->utc = app_time();
	h->count++;
	pk_via(f, h->via, sizeof(h->via));
	if (pk_direct(f))
		h->direct_ms = h->ms ? h->ms : 1;
}

void dm_heard_frame(const pk_frame_t *f)
{
	char call[16];
	ax25_addr_format(&f->src, false, call);
	hs_t *h = entry(call, HK_STATION);
	h->heard = true;
	when_heard(h, f);
	snprintf(h->how, sizeof(h->how), "%s", pk_kind(f));
	if ((pk_is_i(f) || pk_is_ui(f)) && f->pid == AX25_PID_NONE)
		plain(h->said, sizeof(h->said), f->info, f->len);
	if (h->said[0] == '}')
		snprintf(h->said, sizeof(h->said), "An iGate");
}

static void took(hs_t *h, const aprs_parsed_t *p)
{
	if (p->has_pos) {
		if (!h->nway || nav_distance_m(p->pos.lat, p->pos.lon, h->way[h->nway - 1].lat, h->way[h->nway - 1].lon) >= 25) {
			if (h->nway == WAY)
				memmove(&h->way[0], &h->way[1], sizeof(h->way[0]) * --h->nway);
			h->way[h->nway].lat = p->pos.lat;
			h->way[h->nway++].lon = p->pos.lon;
		}
		h->pos = true;
		h->pos_ms = hw_ms();
		h->lat = p->pos.lat;
		h->lon = p->pos.lon;
		h->course = p->pos.course;
		h->kn = p->pos.speed_kn;
		h->alt = p->pos.alt_m;
		h->sym[0] = p->pos.sym_table;
		h->sym[1] = p->pos.sym_code;
		plain(h->comment, sizeof(h->comment), (const uint8_t *)p->text, p->text_len);
		readable(h->comment);
		h->in_mice = p->type == APRS_T_MICE;
		h->mice = p->mice_msg;
	}
	if (p->type == APRS_T_STATUS)
		plain(h->status, sizeof(h->status), (const uint8_t *)p->text, p->text_len);
	aprs_wx_report_t w;
	if (aprs_parse_weather(p, &w)) {
		h->w = w;
		h->w.comment = NULL;
		h->wx = true;
		h->wx_ms = hw_ms();
		if (h->sym[1] == '_')
			h->comment[0] = 0;	// (its weather, in figures)
	}
}

void dm_heard_aprs(const pk_frame_t *f)
{
	aprs_parsed_t p;
	ax25_frame_t in;
	char src[16], by[16] = "", line[PK_FRAME_MAX + 1];
	if (f->pid != AX25_PID_NONE || !aprs_parse(&f->dst, f->info, f->len, &p))
		return;
	ax25_addr_format(&f->src, false, src);
	const bool igate = p.type == APRS_T_THIRD_PARTY;
	if (igate) {				// "}ZL1ABC-9>APRS,TCPIP,ZL2XYZ*:...": from the internet, by way of whoever sent it
		if (f->len < 2 || f->len > sizeof(line))
			return;
		memcpy(line, f->info + 1, (size_t)f->len - 1);
		if (!ax25_from_tnc2(line, (size_t)f->len - 1, &in) || !aprs_parse(&in.dst, in.info, in.info_len, &p))
			return;
		snprintf(by, sizeof(by), "%s", src);
		ax25_addr_format(&in.src, false, src);
	}
	switch (p.type) {
	case APRS_T_POSITION: case APRS_T_MICE: case APRS_T_STATUS: case APRS_T_WEATHER: case APRS_T_OBJECT: case APRS_T_ITEM: break;
	default: return;
	}
	const bool thing = p.type == APRS_T_OBJECT || p.type == APRS_T_ITEM;
	if (thing && p.killed) {		// its owner has taken it back
		for (int i = 0; i < nhs; i++)
			if (hs[i].kind != HK_STATION && !strcmp(hs[i].call, p.name)) {
				memmove(&hs[i], &hs[i + 1], sizeof(hs[0]) * (size_t)(--nhs - i));
				serial++;
				break;
			}
		return;
	}
	if (thing && !p.has_pos)
		return;
	hs_t *h = entry(thing ? p.name : src, !thing ? HK_STATION : p.type == APRS_T_OBJECT ? HK_OBJECT : HK_ITEM);
	h->igate = igate;
	snprintf(h->by, sizeof(h->by), "%.9s", thing ? src : by);
	if (thing || igate || !h->heard)	// (a station's own frame is counted as it is heard)
		when_heard(h, f);
	took(h, &p);
}

void dm_heard_clear(void)
{
	app_lock();
	nhs = 0;
	serial++;
	app_unlock();
}
uint32_t dm_heard_serial(void) { return serial; }
int dm_heard_count(int *placed)
{
	int n = 0;
	app_lock();
	for (int i = 0; i < nhs; i++)
		n += hs[i].pos;
	const int all = nhs;
	app_unlock();
	if (placed)
		*placed = n;
	return all;
}

// ---- What it is ---------------------------------------------------------------------------------------------------
// The names of APRS's symbols, and which of the P4's icons is nearest. The first table's; the other's are named with those that
// are sure of it, and carry a figure or a letter that says more
static const struct { char c; uint8_t icon; const char *name; } first_[] = {
	{ '!', IC_FLAG, "Police" }, { '#', IC_ANTENNA, "Digipeater" }, { '$', IC_PHONE, "Phone" }, { '%', IC_STATIONS, "DX cluster" },
	{ '&', IC_WIFI, "HF gateway" }, { '\'', IC_PLANE, "Small plane" }, { '(', IC_SATELLITE, "Satellite station" },
	{ '*', IC_TRUCK, "Snowmobile" }, { '+', IC_ADD, "Red Cross" }, { ',', IC_FLAG, "Scouts" }, { '-', IC_HOME, "House" },
	{ '.', IC_CLOSE, "X" }, { '/', IC_TARGET, "Dot" }, { ':', IC_WARN, "Fire" }, { ';', IC_FLAG, "Campsite" }, { '<', IC_BIKE, "Motorcycle" },
	{ '=', IC_TRUCK, "Train" }, { '>', IC_CAR, "Car" }, { 'A', IC_ADD, "Aid station" }, { 'B', IC_TERMINAL, "BBS" }, { 'C', IC_BOAT, "Canoe" },
	{ 'E', IC_SEARCH, "Eyeball" }, { 'F', IC_TRUCK, "Tractor" }, { 'H', IC_HOME, "Hotel" }, { 'I', IC_WIFI, "TCP/IP station" },
	{ 'K', IC_HOME, "School" }, { 'L', IC_TERMINAL, "PC user" }, { 'N', IC_STATIONS, "NTS station" }, { 'O', IC_PLANE, "Balloon" },
	{ 'P', IC_FLAG, "Police" }, { 'R', IC_TRUCK, "Motorhome" }, { 'S', IC_PLANE, "Space shuttle" }, { 'T', IC_TV, "SSTV" },
	{ 'U', IC_TRUCK, "Bus" }, { 'V', IC_TV, "ATV" }, { 'W', IC_WEATHER, "Weather service" }, { 'X', IC_PLANE, "Helicopter" },
	{ 'Y', IC_BOAT, "Yacht" }, { '[', IC_TRIP, "Walker" }, { '\\', IC_TARGET, "DF station" }, { ']', IC_MAIL, "Post office" },
	{ '^', IC_PLANE, "Large plane" }, { '_', IC_WEATHER, "Weather station" }, { '`', IC_SATELLITE, "Dish" }, { 'a', IC_TRUCK, "Ambulance" },
	{ 'b', IC_BIKE, "Bicycle" }, { 'c', IC_FLAG, "Incident command" }, { 'd', IC_HOME, "Fire station" }, { 'e', IC_TRIP, "Horse" },
	{ 'f', IC_TRUCK, "Fire truck" }, { 'g', IC_PLANE, "Glider" }, { 'h', IC_ADD, "Hospital" }, { 'i', IC_WAVES, "Island" },
	{ 'j', IC_CAR, "Jeep" }, { 'k', IC_TRUCK, "Truck" }, { 'l', IC_TERMINAL, "Laptop" }, { 'm', IC_ANTENNA, "Mic-E repeater" },
	{ 'n', IC_TERMINAL, "Node" }, { 'o', IC_FLAG, "Emergency operations" }, { 'p', IC_TRIP, "Dog" }, { 'r', IC_ANTENNA, "Repeater" },
	{ 's', IC_BOAT, "Boat" }, { 't', IC_TRUCK, "Truck stop" }, { 'u', IC_TRUCK, "Semi truck" }, { 'v', IC_TRUCK, "Van" },
	{ 'w', IC_WAVES, "Water station" }, { 'y', IC_HOME, "House with a beam" },
}, other[] = {
	{ '!', IC_WARN, "Emergency" }, { '#', IC_ANTENNA, "Digipeater" }, { '&', IC_WIFI, "Gateway" }, { '-', IC_HOME, "House" }, { '>', IC_CAR, "Car" },
	{ '_', IC_WEATHER, "Weather station" }, { 'k', IC_CAR, "SUV" }, { 's', IC_BOAT, "Boat" }, { 'v', IC_TRUCK, "Van" }, { 'u', IC_TRUCK, "Truck" },
};
static const char *what_is(const hs_t *h, uint8_t *icon)
{
	*icon = h->kind == HK_STATION ? IC_STATIONS : IC_PIN;
	if (!h->pos)
		return h->kind == HK_STATION ? NULL : h->kind == HK_OBJECT ? "Object" : "Item";
	const bool one = h->sym[0] == '/';
	const int n = one ? (int)(sizeof(first_) / sizeof(first_[0])) : (int)(sizeof(other) / sizeof(other[0]));
	for (int i = 0; i < n; i++)
		if ((one ? first_[i].c : other[i].c) == h->sym[1]) {
			*icon = one ? first_[i].icon : other[i].icon;
			if (!one && h->sym[1] == '&' && strchr("IT2", h->sym[0]) && h->sym[0])
				return "iGate";
			if (!one && h->sym[1] == '&' && h->sym[0] == 'R')
				return "iGate that only receives";
			return one ? first_[i].name : other[i].name;
		}
	return NULL;
}

static bool get(const char *call, int kind, hs_t *out)
{
	bool ok = false;
	app_lock();
	for (int i = 0; i < nhs && !ok; i++)
		if (hs[i].kind == kind && !strcmp(hs[i].call, call)) {
			*out = hs[i];
			ok = true;
		}
	app_unlock();
	return ok;
}

// ---- On the map ---------------------------------------------------------------------------------------------------
int dm_heard_marks(dm_mark_t *m, int max)
{
	int n = 0;
	app_lock();
	for (int i = nhs - 1; i >= 0 && n < max; i--) {	// (the newest last: drawn over the others)
		const hs_t *h = &hs[i];
		if (!h->pos)
			continue;
		memset(&m[n], 0, sizeof(m[n]));
		snprintf(m[n].call, sizeof(m[n].call), "%s", h->call);
		m[n].kind = h->kind;
		m[n].lat = h->lat;
		m[n].lon = h->lon;
		(void)what_is(h, &m[n].icon);
		m[n].how = h->igate ? DMH_NET : h->direct_ms && h->ms - h->direct_ms < 600000u ? DMH_DIRECT : DMH_DIGI;
		m[n].old = hw_ms() - h->pos_ms > OLD_MS;
		m[n].course = h->kn != APRS_SPEED_NONE && h->kn > 0 && h->course != APRS_COURSE_NONE ? h->course : DM_NO_COURSE;
		n++;
	}
	app_unlock();
	return n;
}
int dm_heard_way(const char *call, int kind, int32_t (*at)[2], int max)	// where it has been, the oldest first
{
	int n = 0;
	app_lock();
	for (int i = 0; i < nhs && !n; i++)
		if (hs[i].kind == kind && !strcmp(hs[i].call, call))
			for (int k = 0; k < hs[i].nway && n < max; k++, n++) {
				at[n][0] = hs[i].way[k].lat;
				at[n][1] = hs[i].way[k].lon;
			}
	app_unlock();
	return n;
}

static void how_text(const hs_t *h, char *b, size_t n)
{
	if (h->igate)
		snprintf(b, n, "from the internet, by %s", h->by);
	else if (h->direct_ms == h->ms || (h->direct_ms && h->ms - h->direct_ms < 30000u))
		snprintf(b, n, "direct");
	else if (h->via[0]) {
		char v[24];
		snprintf(v, sizeof(v), "%.*s", (int)strcspn(h->via, "*"), h->via);
		const char *last = strrchr(v, ',');
		snprintf(b, n, "by %s", last ? last + 1 : v);
	} else {
		snprintf(b, n, "direct");
	}
}

bool dm_heard_lines(const char *call, int kind, const nav_view_t *v, char *line, size_t n, char *more, size_t m)
{
	static EXT_BSS hs_t h;
	char d[40], ago[24], how[48];
	uint8_t icon;
	if (!get(call, kind, &h) || !h.pos)
		return false;
	fmt_away(d, sizeof(d), v, h.lat, h.lon);
	app_fmt_ago(h.pos_ms, ago, sizeof(ago));
	how_text(&h, how, sizeof(how));
	snprintf(line, n, "%s%s%s, %s", d, d[0] ? " " T_DOT " " : "", ago, how);
	const char *what = what_is(&h, &icon);
	snprintf(more, m, "%s%s%s", what ? what : "", what && h.comment[0] ? ": " : "", h.comment);
	return true;
}

// ---- The list -----------------------------------------------------------------------------------------------------
static scr_t list, page;
static char who[PK_CALL];
static int who_kind;
enum { L_ROW = 1, L_CLEAR };
static EXT_BSS hs_t all[HEARD];		// copied: the cable's task isn't kept waiting while they are drawn
static int nall;

static void now_and_then(scr_t *s)
{
	(void)s;
	static uint32_t t, was;
	if (serial != was || hw_ms() - t > 2000u) {
		was = serial;
		t = hw_ms();
		ui_dirty();
	}
}

static void list_draw(scr_t *s)
{
	(void)s;
	nav_view_t v;
	here(&v);
	if (ui_piece() != 1) {
		app_lock();
		nall = nhs;
		memcpy(all, hs, sizeof(hs[0]) * (size_t)nhs);
		app_unlock();
	}
	if (!nall) {
		const dm_pkt_t *p = &dm_now()->pkt;
		if (dm_now()->state != DM_READY)
			dm_notice(IC_HANDHELD, "No DM-32 on the cable", "It is what hears them.", false);
		else if (!dm32_pkt_wanted())
			dm_notice(IC_STATIONS, "Packet is off", "Turn it on, on the page before this one, for the radio to hand over what it hears.", false);
		else
			dm_notice(IC_STATIONS, "Nobody heard yet", p->hears ? "They show here as the radio hears them on its channel." :
				  "The radio isn't on an FM channel.", !p->hears);
		ui_note("APRS stations are on 144.575 MHz in New Zealand, and 432.575 on 70 cm.");
		return;
	}
	ui_card();
	for (int i = 0; i < nall; i++) {
		const hs_t *h = &all[i];
		char b[48] = "", ago[24], how[48], sub[128];
		uint8_t icon;
		const char *what = what_is(h, &icon);
		if (h->pos)
			fmt_away(b, sizeof(b), &v, h->lat, h->lon);
		app_fmt_ago(h->ms, ago, sizeof(ago));
		if (h->igate)
			snprintf(how, sizeof(how), "by the internet");
		else
			how_text(h, how, sizeof(how));
		const char *last = what ? what : h->status[0] ? h->status : h->said;
		snprintf(sub, sizeof(sub), "%s, %s%s%s", ago, how, last[0] ? "  " T_DOT "  " : "", last);
		ui_row(L_ROW, i, &(row_t){ .icon = icon, .label = h->call, .sub = sub, .value = b, .flags = R_NEXT,
					   .color = hw_ms() - h->ms > OLD_MS ? th.dim : 0 });
	}
	ui_card_end();
	static const char *const w[1] = { "Clear the list" };
	ui_buttons(L_CLEAR, w, NULL, 1, -1);
	ui_note("Kept until the P4 is switched off.");
}

static void clear_all(void *c) { (void)c; dm_heard_clear(); }
static void list_tap(scr_t *s, int id, int arg)
{
	(void)s;
	if (id == L_ROW && arg < nall)
		dm_heard_page(all[arg].call, all[arg].kind);
	else if (id == L_CLEAR)
		ui_confirm("Clear the list of stations heard? They go from the map as well, and come back as they are heard again.", "Clear it", true, clear_all, NULL);
	else if (id == UI_ACT0)
		scr_map_heard(NULL, 0);
}
static void watching(scr_t *s) { (void)s; dm32_watch(DMW_PKT); }

void dm_heard_open(void)
{
	list = (scr_t){ .title = "Stations heard", .draw = list_draw, .tap = list_tap, .tick = now_and_then, .show = watching, .act = { IC_MAP } };
	ui_push(&list);
}

// ---- One of them --------------------------------------------------------------------------------------------------
enum { P_MSG = 1, P_CALL, P_MAP = 5, P_GO };

static void wx_line(const hs_t *h, char *b, size_t n)
{
	size_t o = 0;
	b[0] = 0;
	const aprs_wx_report_t *w = &h->w;
#define ADD(...) o += (size_t)snprintf(b + o, n > o ? n - o : 0, __VA_ARGS__)
#define GAP (o ? "  " T_DOT "  " : "")
	if (w->temp_c10 != INT16_MIN)
		ADD("%s%d.%d" DEG "C", w->temp_c10 < 0 ? T_MINUS : "", abs(w->temp_c10) / 10, abs(w->temp_c10) % 10);
	if (w->rh10 != 0xFFFF)
		ADD("%s%u%%", GAP, (w->rh10 + 5u) / 10u);
	if (w->baro_hpa10)
		ADD("%s%u hPa", GAP, (w->baro_hpa10 + 5u) / 10u);
	if (w->wind_mph != APRS_SPEED_NONE) {
		ADD("%swind %u km/h", GAP, (unsigned)(w->wind_mph * 1.609344f + 0.5f));
		if (w->wind_from != APRS_COURSE_NONE)
			ADD(" from %03u" DEG, w->wind_from % 360u);
	}
	if (w->gust_mph != APRS_SPEED_NONE && w->gust_mph)
		ADD(", gusts %u", (unsigned)(w->gust_mph * 1.609344f + 0.5f));
#undef ADD
#undef GAP
}

static void page_draw(scr_t *s)
{
	(void)s;
	static EXT_BSS hs_t h;
	nav_view_t v;
	char b[96], c[96];
	uint8_t icon;
	here(&v);
	if (!get(who, who_kind, &h)) {
		ui_note("Not heard since the list was cleared.");
		return;
	}
	const char *what = what_is(&h, &icon);
	if (h.pos) {
		const int y = ui_y(), w = UI_W / 2;
		d_round(UI_SIDE, y, UI_W, 116, 20, th.card);
		snprintf(b, sizeof(b), "-");
		snprintf(c, sizeof(c), "-");
		if (v.fix) {
			fmt_dist(b, sizeof(b), nav_distance_m(v.pos.lat, v.pos.lon, h.lat, h.lon));
			fmt_bearing(c, sizeof(c), nav_bearing(v.pos.lat, v.pos.lon, h.lat, h.lon));
		}
		ui_fact(UI_SIDE + 20, y + 14, w - 26, "Distance", b, th.fg);
		ui_fact(UI_SIDE + 20 + w, y + 14, w - 26, "Bearing", c, th.fg);
		ui_space(116 + 14);
	}
	static const char *const a[2] = { "Message", "Connect" }, *const d[2] = { "On the map", "Go to" };
	static const uint8_t ai[2] = { IC_MESSAGE, IC_PLUG }, di[2] = { IC_MAP, IC_GOTO };
	if (h.kind == HK_STATION)
		ui_buttons(P_MSG, a, ai, h.heard ? 2 : 1, 0);
	if (h.pos)
		ui_buttons(P_MAP, d, di, 2, -1);
	ui_card();
	app_fmt_ago(h.ms, b, sizeof(b));
	how_text(&h, c, sizeof(c));
	c[0] = (char)(c[0] >= 'a' && c[0] <= 'z' && !h.igate && c[0] == 'd' ? 'D' : c[0] == 'b' ? 'B' : c[0] == 'f' ? 'F' : c[0]);
	ui_row(0, 0, &(row_t){ .icon = IC_CLOCK, .label = "Heard", .value = b, .sub = c, .flags = R_STILL });
	if (h.via[0])
		ui_row(0, 0, &(row_t){ .icon = IC_ROUTE, .label = "The way it came", .sub = h.via, .flags = R_STILL });
	if (h.kind != HK_STATION)
		ui_row(0, 0, &(row_t){ .icon = IC_STATIONS, .label = h.kind == HK_OBJECT ? "An object, sent by" : "An item, sent by", .value = h.by, .flags = R_STILL });
	snprintf(b, sizeof(b), "%u time%s", (unsigned)h.count, h.count == 1 ? "" : "s");
	ui_row(0, 0, &(row_t){ .icon = IC_LIST, .label = "Heard so far", .value = b, .flags = R_STILL });
	if (what)
		ui_row(0, 0, &(row_t){ .icon = icon, .label = what, .flags = R_STILL });
	if (h.pos) {
		fmt_grid(b, sizeof(b), h.lat, h.lon);
		fmt_latlon(c, sizeof(c), h.lat, h.lon);
		ui_row(0, 0, &(row_t){ .icon = IC_LOCATE, .label = b, .sub = c, .flags = R_STILL });
		if (h.kn != APRS_SPEED_NONE && h.kn) {
			int o = snprintf(c, sizeof(c), "%u km/h", (unsigned)(h.kn * 1.852f + 0.5f));
			if (h.course != APRS_COURSE_NONE)
				snprintf(c + o, sizeof(c) - (size_t)o, ", heading %03u" DEG, h.course % 360u);
			ui_row(0, 0, &(row_t){ .icon = IC_TRIP, .label = "Moving", .value = c, .flags = R_STILL });
		}
		if (h.alt != APRS_ALT_NONE) {
			snprintf(c, sizeof(c), "%d m", (int)h.alt);
			ui_row(0, 0, &(row_t){ .icon = IC_MOUNTAIN, .label = "Height", .value = c, .flags = R_STILL });
		}
	}
	if (h.in_mice) {
		static const char *const std[8] = { "Off duty", "En route", "In service", "Returning", "Committed", "Special", "Priority", "Emergency" };
		if (h.mice < 8)
			snprintf(b, sizeof(b), "%s", std[h.mice]);
		else
			snprintf(b, sizeof(b), "Custom %u", h.mice - 8u);
		ui_row(0, 0, &(row_t){ .icon = h.mice == 7 ? IC_WARN : IC_INFO, .label = "Its message", .value = b, .flags = (uint16_t)(R_STILL | (h.mice == 7 ? R_WARN : 0)) });
	}
	ui_card_end();
	const char *const said[3] = { h.comment, h.status, h.pos || h.status[0] || h.wx ? "" : h.said }, *const name[3] = { "Says", "Status", "Its last packet" };
	for (int i = 0; i < 3; i++)
		if (said[i][0]) {
			ui_head(name[i]);
			ui_para(said[i]);
		}
	if (h.wx) {
		wx_line(&h, b, sizeof(b));
		app_fmt_ago(h.wx_ms, c, sizeof(c));
		ui_head("Weather");
		ui_para(b);
		ui_note(c);
	}
}

static void page_tap(scr_t *s, int id, int arg)
{
	(void)s;
	(void)arg;
	static EXT_BSS hs_t h;
	switch (id) {
	case P_MSG: dm_thread_open(who); break;
	case P_CALL: dm_term_call(who); break;
	case P_MAP: scr_map_heard(who, who_kind); break;
	case P_GO:
		if (!get(who, who_kind, &h) || !h.pos)
			break;
		app_lock();
		navigate_goto_point(h.lat, h.lon, h.call);
		app_unlock();
		scr_pointer_open();
		break;
	default: break;
	}
}

void dm_heard_page(const char *call, int kind)
{
	char c[PK_CALL];
	snprintf(c, sizeof(c), "%s", call);
	snprintf(who, sizeof(who), "%s", c);
	who_kind = kind;
	page = (scr_t){ .title = who, .draw = page_draw, .tap = page_tap, .tick = now_and_then, .show = watching };
	ui_push(&page);
}
