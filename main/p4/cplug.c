// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "cplug.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Where things are -----------------------------------------------------------------------------------------------
// The blocks that the editors use, in runs of an image; and what is an editor's in them
static const struct { uint32_t addr, len; } runs[] = { { 0x00000, 0xB000 }, { 0x0E000, 0x1000 }, { 0x20000, 0x2000 }, { 0x9B000, 0x14000 } };
static const struct { uint32_t from, to; } ours[] = { { 0x00080, 0x06060 }, { 0x07500, 0x0B000 }, { 0x0E000, 0x0F000 }, { 0x20000, 0x211A0 }, { 0x9B000, 0xAEE60 } };
#define NRUNS ((int)(sizeof(runs) / sizeof(runs[0])))
#define NOURS ((int)(sizeof(ours) / sizeof(ours[0])))
#define VFO_A		0x7590u		// the channel that the radio's VFO is, as it is now
#define VFO_LEN		56u
#define LAST		0x6000u		// "LUCZ", then the channel last used in each zone
#define GENERAL		0x00E0u
#define FLASH		0x20000u

#define PER_BANK	128
#define CH_SIZE		56
#define BANK0		0x3780u		// which channels of the first 128 are in use; they follow it. The other seven banks are elsewhere
#define BANK1		(FLASH + 0x7B1B0u)
#define BANK_STRIDE	(16u + PER_BANK * CH_SIZE)
enum { C_RX = 0x10, C_TX = 0x14, C_MODE = 0x18, C_POWER = 0x19, C_TOT = 0x1B, C_RX_TONE = 0x20, C_TX_TONE = 0x22, C_LFLAG1 = 0x26, C_DMR_ID = 0x27, C_SFR_B = 0x2A,
       C_LIST = 0x2B, C_CC = 0x2C, C_CONTACT = 0x2E, C_FLAG2 = 0x31, C_FLAG4 = 0x33 };
#define F2_TS2		0x40
#define F4_VOX		0x40
#define F4_ZONE_SKIP	0x20
#define F4_ALL_SKIP	0x10
#define F4_RX_ONLY	0x04
#define F4_WIDE		0x02
#define L1_DMO		0x04
#define SB_BURST	0x40
#define SB_CRC		0x30

#define ZONE_MAP	0x8010u
#define ZONE_DATA	0x8030u
#define ZONE_LAYOUT	0x806Fu		// tells the layout with 80 channels in a zone from the older one with 16
#define ZONE_SIZE	(CP_NAME + 2 * CP_IN_ZONE)
#define CONTACTS_AT	(FLASH + 0x87620u)
#define CONTACT_SIZE	24
#define COUNTS_AT	(FLASH + 0x8D620u)
#define LISTS_AT	(FLASH + 0x8D6A0u)
#define LIST_SIZE	(CP_NAME + 2 * CP_IN_LIST)

uint32_t cp_addr(int block)
{
	uint32_t at = (uint32_t)block * CP_BLOCK;
	for (int i = 0; i < NRUNS; i++) {
		if (at < runs[i].len)
			return runs[i].addr + at;
		at -= runs[i].len;
	}
	return 0xFFFFFFFFu;
}
int cp_at(uint32_t addr)
{
	uint32_t at = 0;
	for (int i = 0; i < NRUNS; i++) {
		if (addr >= runs[i].addr && addr - runs[i].addr < runs[i].len)
			return (int)(at + addr - runs[i].addr);
		at += runs[i].len;
	}
	return -1;
}
#define AT(img, addr) ((img) + cp_at(addr))	// (every address below is in one of the runs, with all of its record)

static bool by_itself(uint32_t a) { return (a >= VFO_A && a < VFO_A + VFO_LEN) || (a >= LAST && a < LAST + 4 + CP_ZONES); }
bool cp_differs(const uint8_t *a, const uint8_t *b, int block) { return cp_block_differs(a + (uint32_t)block * CP_BLOCK, b + (uint32_t)block * CP_BLOCK, block); }
bool cp_block_differs(const uint8_t a[CP_BLOCK], const uint8_t b[CP_BLOCK], int block)
{
	const uint32_t at = cp_addr(block);
	if (!memcmp(a, b, CP_BLOCK))
		return false;
	for (int i = 0; i < NOURS; i++)
		for (uint32_t x = ours[i].from > at ? ours[i].from : at; x < ours[i].to && x < at + CP_BLOCK; x++)
			if (a[x - at] != b[x - at] && !by_itself(x))
				return true;
	return false;
}
bool cp_same(const uint8_t *a, const uint8_t *b)
{
	for (int i = 0; i < CP_BLOCKS; i++)
		if (cp_differs(a, b, i))
			return false;
	return true;
}
bool cp_same_edits(const uint8_t *a, const uint8_t *b)
{
	for (int i = 0; i < CP_BLOCKS; i++)
		if (i != CP_SETTINGS && cp_differs(a, b, i))
			return false;
	return true;
}
void cp_empty(uint8_t *img) { memset(img, 0xFF, CP_SIZE); }

// ---- Fields -----------------------------------------------------------------------------------------------------------
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}
static bool bcd(uint32_t w, int digits, uint32_t *v)
{
	*v = 0;
	for (int i = digits - 1; i >= 0; i--) {
		const uint32_t d = w >> (4 * i) & 15u;
		if (d > 9)
			return false;
		*v = *v * 10 + d;
	}
	return true;
}
static uint32_t to_bcd(uint32_t v, int digits)
{
	uint32_t w = 0;
	for (int i = 0; i < digits; i++, v /= 10)
		w |= v % 10 << (4 * i);
	return w;
}
static uint32_t freq(const uint8_t *p)	// Hz; 0: it isn't one
{
	uint32_t v;
	return bcd((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24, 8, &v) ? v * 10u : 0;
}
static void put_freq(uint8_t *p, uint32_t hz)
{
	const uint32_t w = to_bcd(hz / 10u, 8);
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(w >> (8 * i));
}
static uint32_t dmr_id(const uint8_t *p)
{
	uint32_t v;
	return bcd((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3], 8, &v) ? v : 0;
}
static void put_id(uint8_t *p, uint32_t id)
{
	const uint32_t w = to_bcd(id, 8);
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(w >> (24 - 8 * i));
}
static void name_of(char *out, const uint8_t *p, int most)
{
	int n = 0;
	for (; n < most && p[n] && p[n] != 0xFF; n++)
		out[n] = p[n] >= ' ' && p[n] <= '~' ? (char)p[n] : '?';
	out[n] = 0;
}
static void put_name(uint8_t *p, const char *t, int most)
{
	const size_t n = strnlen(t, (size_t)most);
	memset(p, 0xFF, (size_t)most);
	memcpy(p, t, n);
}
static bool all_are(const uint8_t *p, int v, int n)
{
	for (int i = 0; i < n; i++)
		if (p[i] != v)
			return false;
	return true;
}

const uint16_t cp_ctcss[] = { 670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462, 1500, 1514,
			      1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541 };
const int cp_nctcss = sizeof(cp_ctcss) / sizeof(cp_ctcss[0]);
const uint16_t cp_dcs[] = { 23, 25, 26, 31, 32, 36, 43, 47, 51, 53, 54, 65, 71, 72, 73, 74, 114, 115, 116, 122, 125, 131, 132, 134, 143, 145, 152, 155, 156, 162, 165, 172, 174, 205,
			    212, 223, 225, 226, 243, 244, 245, 246, 251, 252, 255, 261, 263, 265, 266, 271, 274, 306, 311, 315, 325, 331, 332, 343, 346, 351, 356, 364, 365, 371, 411,
			    412, 413, 423, 431, 432, 445, 446, 452, 454, 455, 462, 464, 465, 466, 503, 506, 516, 523, 526, 532, 546, 565, 606, 612, 624, 627, 631, 632, 654, 662, 664,
			    703, 712, 723, 731, 732, 734, 743, 754 };
const int cp_ndcs = sizeof(cp_dcs) / sizeof(cp_dcs[0]);

void cp_tone_text(char *b, size_t n, uint16_t w)
{
	uint32_t v;
	b[0] = 0;
	if (!w || w == CP_NO_TONE)
		return;
	if (w & 0x8000) {
		const int a = w >> 8 & 15, c = w >> 4 & 15, d = w & 15;
		if (a < 8 && c < 8 && d < 8)
			snprintf(b, n, "D%d%d%d%c", a, c, d, w & 0x4000 ? 'I' : 'N');
	} else if (!(w & 0x4000) && bcd(w, 4, &v) && v >= 300 && v <= 3000) {
		snprintf(b, n, "%u.%u", (unsigned)(v / 10), (unsigned)(v % 10));
	}
}
bool cp_tone_word(const char *t, uint16_t *w)
{
	while (*t == ' ')
		t++;
	*w = CP_NO_TONE;
	if (!*t || !strcasecmp(t, "none") || !strcasecmp(t, "off"))
		return true;
	if (*t == 'D' || *t == 'd') {
		int code = 0, k = 0;
		for (; k < 3 && t[1 + k] >= '0' && t[1 + k] <= '7'; k++)
			code = code * 10 + t[1 + k] - '0';
		const char end = t[1 + k];
		if (k < 3 || (end && !strchr("NnIi", end)) || (end && t[5]))
			return false;
		for (int i = 0; i < cp_ndcs; i++)
			if (cp_dcs[i] == code) {
				*w = (uint16_t)(0x8000u | (end == 'I' || end == 'i' ? 0x4000u : 0) | to_bcd((uint32_t)code, 3));
				return true;
			}
		return false;
	}
	char *end;
	const double v = strtod(t, &end);
	while (*end == ' ')
		end++;
	if (end == t || *end || !(v > 0 && v < 1000))
		return false;
	const int tenths = (int)(v * 10 + 0.5);
	for (int i = 0; i < cp_nctcss; i++)
		if (cp_ctcss[i] == tenths) {
			*w = (uint16_t)to_bcd((uint32_t)tenths, 4);
			return true;
		}
	return false;
}

// Letters with an accent, a macron say, without it: the radio has none of them. The rest of the Latin ones that somebody may write
static const char *plain(uint32_t c)
{
	static const struct { uint16_t from, to; const char *is; } a[] = {
		{ 0xC0, 0xC5, "A" }, { 0xC7, 0xC7, "C" }, { 0xC8, 0xCB, "E" }, { 0xCC, 0xCF, "I" }, { 0xD1, 0xD1, "N" }, { 0xD2, 0xD6, "O" }, { 0xD9, 0xDC, "U" }, { 0xDD, 0xDD, "Y" },
		{ 0xE0, 0xE5, "a" }, { 0xE7, 0xE7, "c" }, { 0xE8, 0xEB, "e" }, { 0xEC, 0xEF, "i" }, { 0xF1, 0xF1, "n" }, { 0xF2, 0xF6, "o" }, { 0xF9, 0xFC, "u" }, { 0xFD, 0xFD, "y" },
		{ 0x100, 0x100, "A" }, { 0x101, 0x101, "a" }, { 0x112, 0x112, "E" }, { 0x113, 0x113, "e" }, { 0x12A, 0x12A, "I" }, { 0x12B, 0x12B, "i" }, { 0x14C, 0x14C, "O" }, { 0x14D, 0x14D, "o" },
		{ 0x16A, 0x16A, "U" }, { 0x16B, 0x16B, "u" }, { 0x2018, 0x2019, "'" }, { 0x201C, 0x201D, "\"" }, { 0x2010, 0x2014, "-" }, { 0xA0, 0xA0, " " } };
	for (size_t i = 0; i < sizeof(a) / sizeof(a[0]); i++)
		if (c >= a[i].from && c <= a[i].to)
			return a[i].is;
	return NULL;
}
bool cp_name(char out[CP_NAME + 1], const char *t, int most)
{
	int n = 0;
	while (*t == ' ')
		t++;
	while (*t && n < most) {
		const uint8_t *p = (const uint8_t *)t;
		if (*p < 0x80) {
			if (*p < ' ' || *p > '~')
				return false;
			out[n++] = *t++;
			continue;
		}
		const int more = *p >= 0xF0 ? 3 : *p >= 0xE0 ? 2 : 1;
		uint32_t c = *p & (0x3Fu >> more);
		for (int i = 1; i <= more; i++) {
			if ((p[i] & 0xC0) != 0x80)
				return false;
			c = c << 6 | (p[i] & 0x3Fu);
		}
		const char *is = plain(c);
		if (!is)
			return false;
		out[n++] = *is;
		t += more + 1;
	}
	while (n && out[n - 1] == ' ')
		n--;
	out[n] = 0;
	return n > 0;
}
bool cp_sends(uint32_t hz) { return (hz >= 136000000u && hz <= 174000000u) || (hz >= 400000000u && hz <= 480000000u); }
bool cp_ham(uint32_t hz) { return (hz >= 144000000u && hz <= 148000000u) || (hz >= 430000000u && hz <= 440000000u); }

// ---- Channels -----------------------------------------------------------------------------------------------------------
static uint32_t bank_of(int n) { return n <= PER_BANK ? BANK0 : BANK1 + (uint32_t)((n - 1) / PER_BANK - 1) * BANK_STRIDE; }
static uint32_t chan_at(int n) { return bank_of(n) + 16u + (uint32_t)((n - 1) % PER_BANK) * CH_SIZE; }
static void set_bit(uint8_t *map, int k, bool on) { map[k / 8] = (uint8_t)(on ? map[k / 8] | 1u << (k % 8) : map[k / 8] & ~(1u << (k % 8))); }
static bool erased(const uint8_t *img, int n) { return all_are(AT(img, bank_of(n)), 0xFF, 16); }
static bool in_use(const uint8_t *img, int n)
{
	const int k = (n - 1) % PER_BANK;
	return !erased(img, n) && (AT(img, bank_of(n))[k / 8] >> (k % 8) & 1);
}
static int power_of(int b)		// the byte, on a scale of ten steps, as the radio reads it
{
	const int step = b - 1 > 9 ? 9 : b - 1;
	return !b ? -1 : (step * (CP_POWERS - 1) + 4) / 9;
}
static uint8_t power_byte(int level) { return (uint8_t)(level < 0 ? 0 : (level * 9 + (CP_POWERS - 1) / 2) / (CP_POWERS - 1) + 1); }

static bool there(const uint8_t *img, int n)
{
	if (n < 1 || n > CP_CHANNELS || !in_use(img, n))
		return false;
	const uint8_t *r = AT(img, chan_at(n));
	return freq(r + C_RX) && freq(r + C_TX);
}
bool cp_chan(const uint8_t *img, int n, cp_chan_t *c)
{
	if (!there(img, n))
		return false;
	const uint8_t *r = AT(img, chan_at(n));
	memset(c, 0, sizeof(*c));
	name_of(c->name, r, CP_NAME);
	c->rx = freq(r + C_RX);
	c->tx = freq(r + C_TX);
	c->dmr = r[C_MODE] == 1;
	c->power = (int8_t)power_of(r[C_POWER]);
	c->tot = (uint16_t)(r[C_TOT] * 15u);
	char t[8];				// (a field that is no tone is none)
	cp_tone_text(t, sizeof(t), get16(r + C_RX_TONE));
	c->rx_tone = t[0] ? get16(r + C_RX_TONE) : CP_NO_TONE;
	cp_tone_text(t, sizeof(t), get16(r + C_TX_TONE));
	c->tx_tone = t[0] ? get16(r + C_TX_TONE) : CP_NO_TONE;
	c->wide = r[C_FLAG4] & F4_WIDE;
	c->rx_only = r[C_FLAG4] & F4_RX_ONLY;
	c->skip = r[C_FLAG4] & F4_ZONE_SKIP;
	c->vox = r[C_FLAG4] & F4_VOX;
	c->cc = r[C_CC] & 15;
	c->ts = r[C_FLAG2] & F2_TS2 ? 2 : 1;
	c->contact = get16(r + C_CONTACT);
	c->list = r[C_LIST];
	c->dmo = r[C_LFLAG1] & L1_DMO;
	c->burst = r[C_SFR_B] != 0xFF && r[C_SFR_B] & SB_BURST;
	return true;
}
int cp_chan_free(const uint8_t *img)
{
	for (int n = 1; n <= CP_CHANNELS; n++)
		if (!there(img, n))
			return n;
	return 0;
}
void cp_chan_new(cp_chan_t *c)
{
	memset(c, 0, sizeof(*c));
	c->power = -1;
	c->rx_tone = c->tx_tone = CP_NO_TONE;
	c->cc = 1;
	c->ts = 1;
}
const char *cp_chan_wrong(const cp_chan_t *c)
{
	if (!c->name[0])
		return "Give the channel a name";
	if (c->rx < 65000000u || c->rx > 740000000u)
		return "The radio receives from 65 to 740 MHz";
	if (!c->rx_only && !cp_sends(c->tx))
		return "The radio sends on 136 to 174 and 400 to 480 MHz only. Turn on Receive only for a channel that it just listens on";
	if (c->dmr && !cp_sends(c->rx))
		return "A DMR channel is on 136 to 174 or 400 to 480 MHz";
	return NULL;
}
void cp_chan_put(uint8_t *img, int n, const cp_chan_t *c)
{
	const int k = (n - 1) % PER_BANK;
	uint8_t *map = AT(img, bank_of(n)), *r = AT(img, chan_at(n));
	if (erased(img, n))
		memset(map, 0, 16);
	if (!(map[k / 8] >> (k % 8) & 1) || !freq(r + C_RX)) {	// a new one: as the editors begin one, with nothing set
		memset(r, 0, CH_SIZE);
		put16(r + C_RX_TONE, CP_NO_TONE);
		put16(r + C_TX_TONE, CP_NO_TONE);
		r[C_DMR_ID + 1] = 0x16;
	}
	put_name(r, c->name, CP_NAME);
	put_freq(r + C_RX, c->rx);
	put_freq(r + C_TX, c->tx);
	r[C_MODE] = c->dmr;
	r[C_POWER] = power_byte(c->power);
	r[C_TOT] = (uint8_t)(c->tot > 255 * 15 ? 255 : (c->tot + 14) / 15);
	put16(r + C_RX_TONE, c->rx_tone);
	put16(r + C_TX_TONE, c->tx_tone);
	r[C_FLAG4] = (uint8_t)((r[C_FLAG4] & ~(F4_VOX | F4_ZONE_SKIP | F4_ALL_SKIP | F4_RX_ONLY | F4_WIDE)) | (c->vox ? F4_VOX : 0) | (c->skip ? F4_ZONE_SKIP | F4_ALL_SKIP : 0) |
			       (c->rx_only ? F4_RX_ONLY : 0) | (c->wide ? F4_WIDE : 0));
	r[C_FLAG2] = (uint8_t)((r[C_FLAG2] & ~F2_TS2) | (c->ts == 2 ? F2_TS2 : 0));
	r[C_CC] = c->cc;
	put16(r + C_CONTACT, c->contact);
	r[C_LIST] = c->list;
	r[C_LFLAG1] = (uint8_t)((r[C_LFLAG1] & ~L1_DMO) | (c->dmo ? L1_DMO : 0));
	// the byte with the tone burst has a field that is never both ones: all ones reads as a byte that isn't set
	uint8_t b = r[C_SFR_B] != 0xFF ? r[C_SFR_B] : 0;
	b = (uint8_t)((b & ~SB_BURST) | (c->burst ? SB_BURST : 0));
	if ((b & SB_CRC) != 0 && (b & SB_CRC) != 0x20)
		b &= (uint8_t)~SB_CRC;
	r[C_SFR_B] = b;
	map[k / 8] |= (uint8_t)(1u << (k % 8));
}
void cp_chan_delete(uint8_t *img, int n)
{
	cp_zone_t z;
	for (int s = 0; s < CP_ZONES; s++) {
		if (!cp_zone(img, s, &z))
			continue;
		int k = 0;
		for (int i = 0; i < z.n; i++)
			if (z.ch[i] != n)
				z.ch[k++] = z.ch[i];
		if (k == z.n)
			continue;
		z.n = k;
		cp_zone_put(img, s, &z);
	}
	const int k = (n - 1) % PER_BANK;
	if (!erased(img, n))
		AT(img, bank_of(n))[k / 8] &= (uint8_t)~(1u << (k % 8));
}

// ---- Zones --------------------------------------------------------------------------------------------------------------
static bool zone_used(const uint8_t *img, int slot) { return !all_are(AT(img, ZONE_MAP), 0xFF, 32) && (AT(img, ZONE_MAP)[slot / 8] >> (slot % 8) & 1); }
static bool no_zones(const uint8_t *img) { return all_are(AT(img, ZONE_MAP), 0xFF, 32) || all_are(AT(img, ZONE_MAP), 0, 32); }
static int zone_size(const uint8_t *img) { return CP_NAME + 2 * (*AT(img, ZONE_LAYOUT) <= 4 ? CP_IN_ZONE : 16); }
bool cp_zone(const uint8_t *img, int slot, cp_zone_t *z)
{
	if (slot < 0 || slot >= CP_ZONES || !(AT(img, ZONE_MAP)[slot / 8] >> (slot % 8) & 1))
		return false;
	const int size = zone_size(img);
	const uint8_t *r = AT(img, ZONE_DATA) + slot * size;
	if (!r[0] || r[0] == 0xFF)
		return false;
	name_of(z->name, r, CP_NAME);
	for (z->n = 0; z->n < (size - CP_NAME) / 2; z->n++) {
		const uint16_t c = get16(r + CP_NAME + 2 * z->n);
		if (!c || c == 0xFFFF)
			break;
		z->ch[z->n] = c;
	}
	return true;
}
int cp_zone_free(const uint8_t *img)
{
	static cp_zone_t z;
	for (int s = 0; s < CP_ZONES; s++)
		if (!cp_zone(img, s, &z))
			return s;
	return -1;
}
void cp_zone_put(uint8_t *img, int slot, const cp_zone_t *z)
{
	uint8_t *map = AT(img, ZONE_MAP), *data = AT(img, ZONE_DATA);
	if (zone_size(img) != ZONE_SIZE) {	// the older layout: all of them written again in the one with room for 80
		cp_zone_t *old = calloc(CP_ZONES, sizeof(*old));
		bool had[CP_ZONES] = { false };
		if (!old)
			return;
		for (int s = 0; s < CP_ZONES; s++)
			had[s] = cp_zone(img, s, &old[s]);
		memset(data, 0, CP_ZONES * ZONE_SIZE);
		memset(map, 0, 32);
		for (int s = 0; s < CP_ZONES; s++)
			if (had[s])
				cp_zone_put(img, s, &old[s]);
		free(old);
	}
	uint8_t r[ZONE_SIZE], *at = data + slot * ZONE_SIZE, *last = AT(img, LAST);
	memset(r, 0, sizeof(r));
	put_name(r, z->name, CP_NAME);
	for (int i = 0; i < z->n && i < CP_IN_ZONE; i++)
		put16(r + CP_NAME + 2 * i, z->ch[i]);
	if (memcmp(at, r, ZONE_SIZE)) {
		memcpy(at, r, ZONE_SIZE);
		if (!memcmp(last, "LUCZ", 4))
			last[4 + slot] = 0;	// the channel last used in it: the first again
	}
	if (all_are(map, 0xFF, 32))
		memset(map, 0, 32);
	map[slot / 8] |= (uint8_t)(1u << (slot % 8));
}
void cp_zone_delete(uint8_t *img, int slot)
{
	if (zone_used(img, slot))
		set_bit(AT(img, ZONE_MAP), slot, false);
}
int cp_zone_move(uint8_t *img, int slot, int by)
{
	cp_zone_t a, b;
	int to = slot;
	if (!cp_zone(img, slot, &a))
		return slot;
	do {
		to += by > 0 ? 1 : -1;
	} while (to >= 0 && to < CP_ZONES && !cp_zone(img, to, &b));
	if (to < 0 || to >= CP_ZONES)
		return slot;
	cp_zone_put(img, to, &a);
	cp_zone_put(img, slot, &b);
	return to;
}

// ---- Contacts and RX group lists -----------------------------------------------------------------------------------------
bool cp_contact(const uint8_t *img, int n, cp_contact_t *c)
{
	if (n < 1 || n > CP_CONTACTS)
		return false;
	const uint8_t *r = AT(img, CONTACTS_AT) + (n - 1) * CONTACT_SIZE;
	if (r[0] == 0xFF || r[0x14] > 2)
		return false;
	const uint32_t id = r[0x14] == CPC_ALL ? CP_ALL_CALL : dmr_id(r + 0x10);
	if (!id)
		return false;
	name_of(c->name, r, CP_NAME);
	c->id = id;
	c->type = r[0x14];
	c->ts = r[0x17] == 0xFF || r[0x17] & 1 ? 0 : r[0x17] & 2 ? 2 : 1;
	return true;
}
int cp_contact_free(const uint8_t *img)
{
	cp_contact_t c;
	for (int n = 1; n <= CP_CONTACTS; n++)
		if (!cp_contact(img, n, &c))
			return n;
	return 0;
}
void cp_contact_put(uint8_t *img, int n, const cp_contact_t *c)
{
	uint8_t r[CONTACT_SIZE] = { 0 }, *at = AT(img, CONTACTS_AT) + (n - 1) * CONTACT_SIZE;
	put_name(r, c->name, CP_NAME);
	put_id(r + 0x10, c->type == CPC_ALL ? CP_ALL_CALL : c->id);
	r[0x14] = c->type;
	r[0x17] = (uint8_t)(!c->ts ? 1 : (c->ts - 1) << 1);
	if (at[0] != 0xFF) {			// (how it rings: the maker's own fields)
		r[0x15] = at[0x15];
		r[0x16] = at[0x16];
	}
	memcpy(at, r, sizeof(r));
}
void cp_contact_delete(uint8_t *img, int n)
{
	cp_list_t g;
	for (int i = 1; i <= CP_LISTS; i++) {
		if (!cp_list(img, i, &g))
			continue;
		int k = 0;
		for (int j = 0; j < g.n; j++)
			if (g.c[j] != n)
				g.c[k++] = g.c[j];
		if (k == g.n)
			continue;
		g.n = k;
		cp_list_put(img, i, &g);
	}
	for (int c = 1; c <= CP_CHANNELS; c++)
		if (there(img, c) && get16(AT(img, chan_at(c)) + C_CONTACT) == n)
			put16(AT(img, chan_at(c)) + C_CONTACT, 0);
	memset(AT(img, CONTACTS_AT) + (n - 1) * CONTACT_SIZE, 0xFF, CONTACT_SIZE);
}

bool cp_list(const uint8_t *img, int n, cp_list_t *g)
{
	if (n < 1 || n > CP_LISTS)
		return false;
	const int count = AT(img, COUNTS_AT)[n - 1];	// how many are in it, and one
	const uint8_t *r = AT(img, LISTS_AT) + (n - 1) * LIST_SIZE;
	if (!count || count == 0xFF)
		return false;
	name_of(g->name, r, CP_NAME);
	for (g->n = 0; g->n < count - 1 && g->n < CP_IN_LIST; g->n++) {
		const uint16_t c = get16(r + CP_NAME + 2 * g->n);
		if (!c || c > CP_CONTACTS)
			break;
		g->c[g->n] = c;
	}
	return true;
}
int cp_list_free(const uint8_t *img)
{
	cp_list_t g;
	for (int n = 1; n <= CP_LISTS; n++)
		if (!cp_list(img, n, &g))
			return n;
	return 0;
}
void cp_list_put(uint8_t *img, int n, const cp_list_t *g)
{
	uint8_t r[LIST_SIZE] = { 0 }, *counts = AT(img, COUNTS_AT);
	const int k = g->n > CP_IN_LIST ? CP_IN_LIST : g->n;
	put_name(r, g->name, CP_NAME);
	for (int i = 0; i < k; i++)
		put16(r + CP_NAME + 2 * i, g->c[i]);
	memcpy(AT(img, LISTS_AT) + (n - 1) * LIST_SIZE, r, sizeof(r));
	if (all_are(counts, 0xFF, CP_LISTS))
		memset(counts, 0, CP_LISTS);
	counts[n - 1] = (uint8_t)(k + 1);
}
void cp_list_delete(uint8_t *img, int n)
{
	for (int c = 1; c <= CP_CHANNELS; c++)
		if (there(img, c) && AT(img, chan_at(c))[C_LIST] == n)
			AT(img, chan_at(c))[C_LIST] = 0;
	AT(img, COUNTS_AT)[n - 1] = 0;
}

// ---- The radio, and all of it ---------------------------------------------------------------------------------------------
void cp_radio(const uint8_t *img, cp_radio_t *r)
{
	static cp_zone_t z;
	cp_contact_t c;
	cp_list_t g;
	memset(r, 0, sizeof(*r));
	name_of(r->name, AT(img, GENERAL), 8);
	r->id = dmr_id(AT(img, GENERAL) + 8);
	for (int n = 1; n <= CP_CHANNELS; n++)
		r->channels += there(img, n);
	for (int n = 0; n < CP_ZONES; n++)
		r->zones += cp_zone(img, n, &z);
	for (int n = 1; n <= CP_CONTACTS; n++)
		r->contacts += cp_contact(img, n, &c);
	for (int n = 1; n <= CP_LISTS; n++)
		r->lists += cp_list(img, n, &g);
}
void cp_radio_put(uint8_t *img, const char *name, uint32_t id)
{
	put_name(AT(img, GENERAL), name, 8);
	put_id(AT(img, GENERAL) + 8, id);
}

void cp_want(uint8_t *want, const uint8_t *has, const uint8_t *base, const uint8_t *mine)
{
	memcpy(want, has, CP_SIZE);
	for (int i = 0; i < NOURS; i++) {
		if (base && ours[i].from == cp_addr(CP_SETTINGS))
			continue;
		const int at = cp_at(ours[i].from);
		for (uint32_t k = 0; k < ours[i].to - ours[i].from; k++)
			if (!base || mine[(uint32_t)at + k] != base[(uint32_t)at + k])
				want[(uint32_t)at + k] = mine[(uint32_t)at + k];
	}
	if (!base || !memcmp(has, base, CP_SIZE))
		return;
	// The radio's isn't what mine was made of. A record goes in whole where mine is another, and is left as the radio has it where it isn't,
	// or where there is none in either: never some letters of each. Which are in use is a bit for each of them, eight to a byte
#define OTHER(addr, n) (memcmp(AT(mine, addr), AT(base, addr), n) != 0)
#define THEIRS(addr, n) memcpy(AT(want, addr), AT(has, addr), n)
#define OURS(addr, n) memcpy(AT(want, addr), AT(mine, addr), n)
	if (OTHER(GENERAL, 12))
		OURS(GENERAL, 12);
	for (int n = 1; n <= CP_CHANNELS; n++) {
		const int k = (n - 1) % PER_BANK;
		const uint32_t map = bank_of(n), r = chan_at(n);
		if (!k)
			THEIRS(map, BANK_STRIDE);
		const bool is = in_use(mine, n), was = in_use(base, n);
		if ((!is && !was) || (is == was && !OTHER(r, CH_SIZE)))
			continue;
		if (erased(want, n))
			memset(AT(want, map), 0, 16);
		OURS(r, CH_SIZE);
		set_bit(AT(want, map), k, is);
	}
	const uint32_t all = 0x20u + CP_ZONES * ZONE_SIZE;	// (the map of the zones, and the zones)
	const bool other = OTHER(ZONE_MAP, all);
	THEIRS(ZONE_MAP, all);
	if (other && zone_size(mine) == ZONE_SIZE && (zone_size(base) == ZONE_SIZE || no_zones(base)) && (zone_size(has) == ZONE_SIZE || no_zones(has))) {
		uint8_t *map = AT(want, ZONE_MAP);
		if (zone_size(has) != ZONE_SIZE || all_are(map, 0xFF, 32))
			memset(map, 0, all);
		for (int s = 0; s < CP_ZONES; s++) {
			const uint32_t r = ZONE_DATA + (uint32_t)s * ZONE_SIZE;
			const bool is = zone_used(mine, s), was = zone_used(base, s);
			if ((!is && !was) || (is == was && !OTHER(r, ZONE_SIZE)))
				continue;
			OURS(r, ZONE_SIZE);
			set_bit(map, s, is);
		}
	} else if (other) {			// (in the older layout, with 16 channels, they can't be told apart by place)
		OURS(ZONE_MAP, all);
	}
	cp_contact_t c;
	THEIRS(CONTACTS_AT, CP_CONTACTS * CONTACT_SIZE);
	for (int n = 1; n <= CP_CONTACTS; n++) {
		const uint32_t r = CONTACTS_AT + (uint32_t)(n - 1) * CONTACT_SIZE;
		if (OTHER(r, CONTACT_SIZE) && (cp_contact(mine, n, &c) || cp_contact(base, n, &c)))
			OURS(r, CONTACT_SIZE);
	}
	uint8_t *counts = AT(want, COUNTS_AT);
	THEIRS(COUNTS_AT, CP_LISTS);
	THEIRS(LISTS_AT, CP_LISTS * LIST_SIZE);
	for (int n = 0; n < CP_LISTS; n++) {
		const uint32_t r = LISTS_AT + (uint32_t)n * LIST_SIZE;
		const uint8_t is = AT(mine, COUNTS_AT)[n] % 255, was = AT(base, COUNTS_AT)[n] % 255;	// (none is 0, or 0xFF where there never was one)
		if ((!is && !was) || (is == was && !OTHER(r, LIST_SIZE)))
			continue;
		if (all_are(counts, 0xFF, CP_LISTS))
			memset(counts, 0, CP_LISTS);
		OURS(r, LIST_SIZE);
		counts[n] = is;
	}
#undef OURS
#undef THEIRS
#undef OTHER
}

static void count(cp_diff_t *d, bool was, bool is, bool same)
{
	d->added += is && !was;
	d->gone += was && !is;
	d->changed += was && is && !same;
}
void cp_diffs(const uint8_t *a, const uint8_t *b, cp_diffs_t *d)	// (each is read, not its bytes compared: padding isn't a change)
{
	memset(d, 0, sizeof(*d));
	for (int n = 1; n <= CP_CHANNELS; n++) {
		cp_chan_t x, y;
		memset(&x, 0, sizeof(x));
		memset(&y, 0, sizeof(y));
		const bool was = cp_chan(a, n, &x), is = cp_chan(b, n, &y);
		count(&d->ch, was, is, !memcmp(&x, &y, sizeof(x)));
	}
	cp_zone_t *z = calloc(2, sizeof(*z));
	for (int n = 0; z && n < CP_ZONES; n++) {
		memset(z, 0, 2 * sizeof(*z));
		const bool was = cp_zone(a, n, &z[0]), is = cp_zone(b, n, &z[1]);
		count(&d->zone, was, is, !memcmp(&z[0], &z[1], sizeof(*z)));
	}
	free(z);
	for (int n = 1; n <= CP_CONTACTS; n++) {
		cp_contact_t x, y;
		memset(&x, 0, sizeof(x));
		memset(&y, 0, sizeof(y));
		const bool was = cp_contact(a, n, &x), is = cp_contact(b, n, &y);
		count(&d->contact, was, is, !memcmp(&x, &y, sizeof(x)));
	}
	for (int n = 1; n <= CP_LISTS; n++) {
		cp_list_t x, y;
		memset(&x, 0, sizeof(x));
		memset(&y, 0, sizeof(y));
		const bool was = cp_list(a, n, &x), is = cp_list(b, n, &y);
		count(&d->list, was, is, !memcmp(&x, &y, sizeof(x)));
	}
	d->radio = memcmp(AT(a, GENERAL), AT(b, GENERAL), 12) != 0;
	d->all = d->ch.added + d->ch.changed + d->ch.gone + d->zone.added + d->zone.changed + d->zone.gone + d->contact.added + d->contact.changed + d->contact.gone + d->list.added +
		 d->list.changed + d->list.gone + d->radio;
}

// ---- CRC-32, four bits at a time ----
uint32_t cp_crc(const uint8_t *b, uint32_t n) { return cp_crc_on(0, b, n); }
uint32_t cp_crc_on(uint32_t so_far, const uint8_t *b, uint32_t n)
{
	static const uint32_t t[16] = { 0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
					0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
	uint32_t c = ~so_far;
	for (; n; n--) {
		c ^= *b++;
		c = c >> 4 ^ t[c & 15];
		c = c >> 4 ^ t[c & 15];
	}
	return ~c;
}

uint32_t cp_sum(const uint8_t *img)
{
	uint32_t s = 0;
	for (int i = 0; i < NOURS; i++) {	// (the pieces between what doesn't count)
		static const struct { uint32_t from, to; } not_[] = { { LAST, LAST + 4 + CP_ZONES }, { VFO_A, VFO_A + VFO_LEN } };
		uint32_t a = ours[i].from;
		for (int k = 0; k < 2; k++)
			if (not_[k].from >= a && not_[k].to <= ours[i].to) {
				s = s * 31u + cp_crc(AT(img, a), not_[k].from - a);
				a = not_[k].to;
			}
		s = s * 31u + cp_crc(AT(img, a), ours[i].to - a);
	}
	return s;
}

// ---- LZ4 --------------------------------------------------------------------------------------------------------------------
static uint8_t *length(uint8_t *o, int n)	// what is over 15 of a length
{
	for (; n >= 255; n -= 255)
		*o++ = 255;
	*o++ = (uint8_t)n;
	return o;
}
int cp_lz_pack(uint8_t *out, const uint8_t b[CP_BLOCK])
{
	static uint16_t last[1024];		// where four bytes like these were last, and one
	uint8_t *o = out;
	int from = 0, i = 0;
	memset(last, 0, sizeof(last));
	while (i < (int)CP_BLOCK - 12) {	// (the last match begins twelve bytes before the end, and five of them are as they are)
		uint32_t v;
		memcpy(&v, b + i, 4);
		uint16_t *l = &last[v * 2654435761u >> 22];
		const int at = *l - 1;
		*l = (uint16_t)(i + 1);
		if (at < 0 || memcmp(b + at, b + i, 4)) {
			i++;
			continue;
		}
		int n = 4;
		while (i + n < (int)CP_BLOCK - 5 && b[at + n] == b[i + n])
			n++;
		const int lit = i - from;
		*o++ = (uint8_t)((lit < 15 ? lit : 15) << 4 | (n - 4 < 15 ? n - 4 : 15));
		if (lit >= 15)
			o = length(o, lit - 15);
		memcpy(o, b + from, (size_t)lit);
		o += lit;
		put16(o, (unsigned)(i - at));
		o += 2;
		if (n - 4 >= 15)
			o = length(o, n - 4 - 15);
		i += n;
		from = i;
	}
	const int lit = (int)CP_BLOCK - from;
	*o++ = (uint8_t)((lit < 15 ? lit : 15) << 4);
	if (lit >= 15)
		o = length(o, lit - 15);
	memcpy(o, b + from, (size_t)lit);
	return (int)(o + lit - out);
}
bool cp_lz_open(uint8_t block[CP_BLOCK], const uint8_t *b, int n)
{
	int i = 0, o = 0;
	while (i < n) {
		const int t = b[i++];
		int lit = t >> 4, m = t & 15;
		for (int x = lit == 15 ? 255 : 0; x == 255; lit += x) {
			if (i >= n)
				return false;
			x = b[i++];
		}
		if (lit > n - i || lit > (int)CP_BLOCK - o)
			return false;
		memcpy(block + o, b + i, (size_t)lit);
		o += lit;
		i += lit;
		if (i == n)
			return o == (int)CP_BLOCK && !m;
		if (n - i < 2)
			return false;
		const int back = b[i] | b[i + 1] << 8;
		i += 2;
		for (int x = m == 15 ? 255 : 0; x == 255; m += x) {
			if (i >= n)
				return false;
			x = b[i++];
		}
		m += 4;
		if (!back || back > o || m > (int)CP_BLOCK - o)
			return false;
		for (int k = 0; k < m; k++, o++)
			block[o] = block[o - back];
	}
	return false;
}
