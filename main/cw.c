// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// CW: see cw.h.
//
// Timing is Morse's own: a dit is one unit, a dah three, the gap inside a character one, between characters three,
// between words seven; at W words a minute a unit is 1200 / W milliseconds.
//
// A decoder (there are two: what is heard, and this radio's own keying) follows the sender's speed from the last
// eight marks: once they hold both kinds (the longest over 2.2 times the shortest), the line between a dit and a dah
// is halfway between those two, and a unit is the average of the short ones. Until then it goes by the set speed.
// So a sender at another speed costs a character or two, not the message. A gap of two units ends a character,
// five a word.
//
// The carrier detector keeps a noise floor (the average of the readings while nothing is heard) and calls a carrier
// present when three readings in a row average over_db above it, gone when they average under half that. A carrier
// that never goes away (ten seconds: no keying is that long) is taken as the new floor, so something that comes on
// and stays doesn't block it for good.
//
// Two tasks meet here. The radio task calls cw_tx_key and cw_rx_sample every few milliseconds and owns the keying,
// the decoders and the detector. Screens and the page's requests come from other tasks: text to key goes into a
// ring only the radio task takes from; stopping, and turning the mode on or off, are left as requests the radio
// task carries out at its next call. The decoded text and the event log are read while they are written: a reader
// may see a line a character behind, never anything out of place.
#include "cw.h"
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CW_CFG_VERSION 1
#define OVER_GAP_MS	2000u		// keying resumed within this is the same over
#define OVER_REST_MS	5000u		// after an over was cut at the limit: the carrier stays off this long
#define KEY_SETTLE_MS	6u		// a hand key's contact counts once it has held this long: its bounce doesn't
#define STUCK_MS	10000u		// a carrier heard this long without a break is the new noise floor

cw_cfg_t CW;

static const struct { char c; const char *code; } morse[] = {
	{ 'A', ".-" }, { 'B', "-..." }, { 'C', "-.-." }, { 'D', "-.." }, { 'E', "." }, { 'F', "..-." }, { 'G', "--." },
	{ 'H', "...." }, { 'I', ".." }, { 'J', ".---" }, { 'K', "-.-" }, { 'L', ".-.." }, { 'M', "--" }, { 'N', "-." },
	{ 'O', "---" }, { 'P', ".--." }, { 'Q', "--.-" }, { 'R', ".-." }, { 'S', "..." }, { 'T', "-" }, { 'U', "..-" },
	{ 'V', "...-" }, { 'W', ".--" }, { 'X', "-..-" }, { 'Y', "-.--" }, { 'Z', "--.." },
	{ '0', "-----" }, { '1', ".----" }, { '2', "..---" }, { '3', "...--" }, { '4', "....-" }, { '5', "....." },
	{ '6', "-...." }, { '7', "--..." }, { '8', "---.." }, { '9', "----." },
	{ '.', ".-.-.-" }, { ',', "--..--" }, { '?', "..--.." }, { '/', "-..-." }, { '=', "-...-" }, { '+', ".-.-." },
	{ '-', "-....-" }, { '@', ".--.-." }, { '\'', ".----." }, { ':', "---..." }, { '(', "-.--." }, { ')', "-.--.-" },
};

const char *cw_code(char c)
{
	if (c >= 'a' && c <= 'z')
		c = (char)(c - 32);
	for (unsigned i = 0; i < sizeof(morse) / sizeof(morse[0]); i++)
		if (morse[i].c == c)
			return morse[i].code;
	return NULL;
}

char cw_char(const char *code)
{
	for (unsigned i = 0; i < sizeof(morse) / sizeof(morse[0]); i++)
		if (strcmp(morse[i].code, code) == 0)
			return morse[i].c;
	return 0;
}

// ---- A decoder ----------------------------------------------------------------------------------------------------
typedef struct {
	uint32_t unit_ms;		// its idea of the sender's unit
	uint16_t marks[8];		// the last marks' lengths, ms
	uint8_t nmarks;
	bool down;
	uint32_t since_ms;		// when the key last changed
	char code[8];
	uint8_t n;
	bool spaced;			// the word's space has been put
	char text[CW_SHOWN + 1];
} dec_t;

static void dec_put(dec_t *d, char c)
{
	size_t n = strlen(d->text);
	if (n >= CW_SHOWN) {
		memmove(d->text, d->text + 40, n - 40 + 1);	// the oldest forty characters go
		n -= 40;
	}
	d->text[n] = c;
	d->text[n + 1] = 0;
}

static void dec_flush(dec_t *d)
{
	if (!d->n)
		return;
	d->code[d->n] = 0;
	char c = cw_char(d->code);
	dec_put(d, c ? c : '*');	// keying that is no character
	d->n = 0;
}

static void dec_reset(dec_t *d, unsigned wpm)
{
	memset(d, 0, sizeof(*d));
	d->unit_ms = 1200u / (wpm ? wpm : 15u);
}

// The key changed
static void dec_edge(dec_t *d, bool down, uint32_t now)
{
	uint32_t len = now - d->since_ms;
	if (down == d->down)
		return;
	if (!down) {	// a mark ended
		if (len >= 15u && len <= 1500u) {	// anything else isn't keying to learn a speed from
			d->marks[d->nmarks++ % 8u] = (uint16_t)len;
			uint32_t lo = 0xFFFF, hi = 0, k = d->nmarks < 8u ? d->nmarks : 8u;
			for (uint32_t i = 0; i < k; i++) {
				if (d->marks[i] < lo)
					lo = d->marks[i];
				if (d->marks[i] > hi)
					hi = d->marks[i];
			}
			if (hi * 5u >= lo * 11u) {	// dits and dahs both: a unit is the short ones' average
				uint32_t sum = 0, cnt = 0;
				for (uint32_t i = 0; i < k; i++)
					if (d->marks[i] * 2u < lo + hi) {
						sum += d->marks[i];
						cnt++;
					}
				if (cnt)
					d->unit_ms = sum / cnt;
			}
			if (d->nmarks >= 16u)
				d->nmarks = 8u;	// full, and no wrap of the count
		}
		bool dah = len >= 2u * d->unit_ms;
		if (d->n < sizeof(d->code) - 1)
			d->code[d->n++] = dah ? '-' : '.';
		d->spaced = false;
	}
	d->down = down;
	d->since_ms = now;
}

// Time passing with the key up: a character, then a word, ends
static void dec_time(dec_t *d, uint32_t now)
{
	if (d->down)
		return;
	uint32_t gap = now - d->since_ms;
	if (d->n && gap >= 2u * d->unit_ms)
		dec_flush(d);
	if (!d->spaced && !d->n && gap >= 5u * d->unit_ms && d->text[0] && d->text[strlen(d->text) - 1] != ' ') {
		dec_put(d, ' ');
		d->spaced = true;
	}
}

// ---- State --------------------------------------------------------------------------------------------------------
static bool mode_on;
static uint32_t active_ms;		// the last keying either way
static dec_t heard, keyed;
static cw_event_t events[CW_EVENTS];
static uint32_t seq;
static char note[48];
// the text sender: a ring written at tx_head (under the app's lock) and read at tx_tail (the radio task)
#define TXQ (CW_TEXT_MAX + 1u)
static char txq[TXQ];
static volatile uint8_t tx_head, tx_tail;
static volatile bool tx_flush;		// asked to stop: the radio task drops what was waiting up to tx_flush_to
static volatile uint8_t tx_flush_to;
static volatile bool mode_reset;	// the mode changed: the radio task starts its decoders and detector afresh
static const char *tx_code;		// the character being keyed: the elements left
static bool tx_mark;			// the sender's carrier is on
static uint32_t tx_until;		// ... until then (or the gap is)
static volatile bool tx_active;		// a character, or the gap after it, is in hand
// the hand key, debounced
static bool hand_now, hand_raw;
static uint32_t hand_since;
// the over
static bool key_was;
static uint32_t over_start, key_up_ms, rest_until;
static bool in_over;
// the detector
static int acc[3], acc_n;
static int32_t noise_q8;		// the noise floor, dBm x 256 (0: not measured)
static bool carrier;
static int sig_dbm;
static uint32_t quiet_n, carrier_since;

static void event(uint32_t now, bool down, bool ours)
{
	cw_event_t *e = &events[++seq % CW_EVENTS];
	e->seq = seq;
	e->ms = now;
	e->down = down;
	e->ours = ours;
	active_ms = now;
}

void cw_fit(void)
{
	if (!freq_ok(CW.hz))
		CW.hz = BAND_900 ? CW_HZ_900 : CW_HZ_70CM;
}

void cw_start(void)
{
	cw_cfg_t c;
	memset(&CW, 0, sizeof(CW));
	CW.version = CW_CFG_VERSION;
	CW.wpm = 15;
	CW.power_dbm = hw_rf_max_dbm() > 22 ? 20 : 10;
	CW.over_db = 8;
	if (hw_kv_get("cw", &c, sizeof(c)) && c.version == CW_CFG_VERSION && c.wpm >= CW_WPM_MIN && c.wpm <= CW_WPM_MAX)
		CW = c;
	cw_fit();
	dec_reset(&heard, CW.wpm);
	dec_reset(&keyed, CW.wpm);
}

void cw_save(void) { hw_kv_set("cw", &CW, sizeof(CW)); }
bool cw_on(void) { return mode_on; }
bool cw_sending(void)
{
	// text waiting (past anything a stop has asked to drop), or a character in hand
	if (tx_flush)
		return tx_head != tx_flush_to;
	return tx_head != tx_tail || tx_active;
}
const char *cw_heard(void) { return heard.text; }
const char *cw_keyed(void) { return keyed.text; }
int cw_noise_dbm(void) { return noise_q8 / 256; }
int cw_signal_dbm(void) { return sig_dbm; }
bool cw_carrier(void) { return carrier; }
const char *cw_note(void) { return note; }
uint32_t cw_seq(void) { return seq; }

void cw_stop_sending(void)
{
	app_lock();
	tx_flush_to = tx_head;	// what is waiting now; text sent after this still goes
	tx_flush = true;
	app_unlock();
}

void cw_mode(bool on, uint32_t now_ms)
{
	if (on == mode_on)
		return;
	cw_stop_sending();
	active_ms = now_ms;
	mode_reset = true;	// the radio task's state: it starts afresh at its next call
	mode_on = on;
}

// The radio task, at its first call after the mode changed
static void fresh(void)
{
	mode_reset = false;
	carrier = false;
	acc_n = 0;
	noise_q8 = 0;
	quiet_n = 0;
	in_over = false;
	key_was = false;
	hand_now = hand_raw = false;
	rest_until = 0;
	note[0] = 0;
	dec_reset(&heard, CW.wpm);
	dec_reset(&keyed, CW.wpm);
}

bool cw_send_text(const char *text)
{
	char add[CW_TEXT_MAX + 1];
	size_t n = 0;
	for (const char *p = text; *p; p++) {
		char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		if (c != ' ' && !cw_code(c))
			return false;
		if (c == ' ' && (n == 0 || add[n - 1] == ' '))
			continue;
		if (n >= CW_TEXT_MAX)
			return false;
		add[n++] = c;
	}
	add[n] = 0;
	if (n == 0)
		return false;
	app_lock();
	// what is waiting, less anything a stop has already asked to drop; a space joins the new text to it
	uint8_t head = tx_head, from = tx_flush ? tx_flush_to : tx_tail;
	size_t have = (size_t)((head + TXQ - from) % TXQ);
	bool fits = have + n + (have ? 1u : 0u) <= CW_TEXT_MAX;
	if (fits) {
		if (have) {
			txq[head] = ' ';
			head = (uint8_t)((head + 1u) % TXQ);
		}
		for (size_t i = 0; i < n; i++) {
			txq[head] = add[i];
			head = (uint8_t)((head + 1u) % TXQ);
		}
		tx_head = head;	// published last: the radio task sees whole characters only
	}
	app_unlock();
	return fits;
}

bool cw_set(const char *key, const char *value, char *why, size_t n)
{
	char *end = NULL;
	long v = strtol(value, &end, 10);
	bool num = value[0] && end && *end == 0;
	if (n)
		why[0] = 0;
	if (strcmp(key, "wpm") == 0) {
		if (num && v >= CW_WPM_MIN && v <= CW_WPM_MAX) {
			CW.wpm = (uint8_t)v;
			return true;
		}
		snprintf(why, n, "The speed is %d to %d words a minute", CW_WPM_MIN, CW_WPM_MAX);
	} else if (strcmp(key, "power") == 0) {
		if (num && v >= hw_rf_min_dbm() && v <= hw_rf_max_dbm()) {
			CW.power_dbm = (int8_t)v;
			return true;
		}
		snprintf(why, n, "This radio's power is %d to %d dBm", hw_rf_min_dbm(), hw_rf_max_dbm());
	} else if (strcmp(key, "over") == 0) {
		if (num && v >= 4 && v <= 20) {
			CW.over_db = (uint8_t)v;
			return true;
		}
		snprintf(why, n, "A carrier counts from 4 to 20 dB above the noise");
	} else if (strcmp(key, "mhz") == 0) {
		// "432.4", "432.400", "432.4125": megahertz with up to six decimals
		uint32_t mhz = 0, frac = 0, scale = 100000;
		const char *p = value;
		bool ok = *p >= '0' && *p <= '9';
		for (; *p >= '0' && *p <= '9' && mhz < 10000; p++)
			mhz = mhz * 10u + (uint32_t)(*p - '0');
		if (*p == '.')
			for (p++; *p >= '0' && *p <= '9'; p++, scale /= 10)
				frac += (uint32_t)(*p - '0') * scale;
		uint32_t hz = mhz * 1000000u + frac;
		if (ok && *p == 0 && mhz < 4000 && freq_ok(hz)) {
			CW.hz = hz;
			return true;
		}
		snprintf(why, n, "A frequency from %s", FREQ_RANGE_TEXT);
	} else {
		snprintf(why, n, "No such setting");
	}
	return false;
}

void cw_tx_refused(const char *why)
{
	snprintf(note, sizeof(note), "%s", why);
	cw_stop_sending();
}

// The text sender: is its carrier on at now?
static bool sender(uint32_t now)
{
	uint32_t unit = 1200u / CW.wpm;
	if (tx_flush) {	// asked to stop: the character in hand and what was waiting then are dropped
		tx_tail = tx_flush_to;
		tx_flush = false;
		tx_code = NULL;
		tx_mark = false;
		tx_active = false;
	}
	if (!tx_active && tx_head == tx_tail)
		return false;
	if (tx_active && (int32_t)(now - tx_until) < 0)
		return tx_mark;		// inside a mark or a gap
	if (tx_mark) {			// a mark ended: the gap after it
		tx_mark = false;
		tx_until = now + (*tx_code ? unit : 3u * unit);	// inside the character, or after it
		if (!*tx_code)
			tx_code = NULL;
		return false;
	}
	if (tx_code && *tx_code) {	// the next element
		tx_mark = true;
		tx_until = now + (*tx_code == '-' ? 3u * unit : unit);
		tx_code++;
		return true;
	}
	// the next character
	if (tx_head == tx_tail) {
		tx_active = false;	// all of it has gone
		return false;
	}
	char c = txq[tx_tail];
	tx_tail = (uint8_t)((tx_tail + 1u) % TXQ);
	tx_active = true;
	tx_code = cw_code(c);
	if (c == ' ' || !tx_code) {
		tx_until = now + 4u * unit;	// with the three after the last character: seven
		tx_code = NULL;
		return false;
	}
	tx_mark = true;
	tx_until = now + (*tx_code == '-' ? 3u * unit : unit);
	tx_code++;
	return true;
}

bool cw_tx_key(uint32_t now, bool hand_key)
{
	if (!mode_on)
		return false;
	if (mode_reset)
		fresh();
	// the hand key's contact, once it has settled
	if (hand_key != hand_raw) {
		hand_raw = hand_key;
		hand_since = now;
	}
	if (hand_now != hand_raw && now - hand_since >= KEY_SETTLE_MS)
		hand_now = hand_raw;
	bool want = sender(now) || hand_now;
	// the owner's limit: one over, the gaps inside it included, and then a rest
	if (rest_until && (int32_t)(now - rest_until) < 0)
		want = false;
	else
		rest_until = 0;
	if (in_over && !key_was && now - key_up_ms > OVER_GAP_MS)
		in_over = false;	// silence that long ended the over
	if (want && !in_over) {
		in_over = true;
		over_start = now;
	}
	if (in_over && want && now - over_start >= APP_AIR_MAX_MS) {
		want = false;
		in_over = false;
		rest_until = now + OVER_REST_MS;
		cw_stop_sending();
		snprintf(note, sizeof(note), "Stopped: " APP_AIR_MAX_TEXT " on the air");
	}
	if (want != key_was) {
		if (want)
			note[0] = 0;
		else
			key_up_ms = now;
		event(now, want, true);
		dec_edge(&keyed, want, now);
		key_was = want;
		// what we send isn't what we hear: the detector starts again once we listen
		acc_n = 0;
		if (carrier) {
			carrier = false;
			event(now, false, false);
			dec_edge(&heard, false, now);
		}
	}
	dec_time(&keyed, now);
	return want;
}

void cw_rx_sample(uint32_t now, int rssi)
{
	if (!mode_on)
		return;
	if (mode_reset)
		fresh();
	if (key_was)
		return;
	acc[acc_n++ % 3] = rssi;
	if (acc_n < 3) {
		dec_time(&heard, now);
		return;
	}
	int avg = (acc[0] + acc[1] + acc[2]) / 3;
	if (noise_q8 == 0)
		noise_q8 = avg * 256;
	int over = avg - noise_q8 / 256;
	bool was = carrier;
	if (!carrier && over >= (int)CW.over_db)
		carrier = true;
	else if (carrier && over < (int)CW.over_db / 2)
		carrier = false;
	if (!carrier) {
		// the floor follows the quiet readings: quickly at first, then slowly
		quiet_n++;
		int shift = quiet_n < 64 ? 3 : 6;
		noise_q8 += (avg * 256 - noise_q8) / (1 << shift);
	} else if (!was || avg > sig_dbm) {
		sig_dbm = avg;	// this mark's strongest reading: its edges read low
	}
	if (carrier && !was)
		carrier_since = now;
	if (carrier && was && now - carrier_since > STUCK_MS) {
		// it never went away: not keying but something that is simply there now. From here it is the floor
		carrier = false;
		noise_q8 = avg * 256;
		quiet_n = 0;
	}
	if (carrier != was) {
		event(now, carrier, false);
		dec_edge(&heard, carrier, now);
	}
	dec_time(&heard, now);
	if (mode_on && now - active_ms > CW_IDLE_OFF_MS)
		cw_mode(false, now);	// nobody is using it: back to the link
}

int cw_events_since(uint32_t since, cw_event_t *out, int max)
{
	int n = 0;
	uint32_t last = seq;
	if (since >= last)
		return 0;
	uint32_t first = last > CW_EVENTS - 1 ? last - (CW_EVENTS - 1) : 1;
	if (since + 1 > first)
		first = since + 1;
	for (uint32_t s = first; s <= last && n < max; s++) {
		out[n] = events[s % CW_EVENTS];
		if (out[n].seq == s)	// not one the radio task was writing over just then
			n++;
	}
	return n;
}

size_t cw_json(char *buf, size_t max, uint32_t since, uint32_t now)
{
	char mhz[16];
	snprintf(mhz, sizeof(mhz), "%lu.%06lu", (unsigned long)(CW.hz / 1000000u), (unsigned long)(CW.hz % 1000000u));
	app_lock();
	// The events after since: at most 160 at a time, so the answer has a size its buffer always holds. "seq" is the
	// last one given (the newest of all when none is left to give): the page asks from there next time
	static cw_event_t ev[CW_EVENTS];
	uint32_t newest = seq;
	int k = cw_events_since(since, ev, 160);
	uint32_t upto = k ? ev[k - 1].seq : newest;
	// the decoded text is Morse's own characters: letters, digits and punctuation with no quote or backslash in them
	int n = snprintf(buf, max,
			 "{\"on\":%s,\"mhz\":\"%s\",\"wpm\":%u,\"power\":%d,\"over\":%u,\"pmin\":%d,\"pmax\":%d,\"sending\":%s,"
			 "\"carrier\":%s,\"noise\":%d,\"signal\":%d,\"note\":\"%s\",\"heard\":\"%s\",\"keyed\":\"%s\",\"now\":%lu,"
			 "\"seq\":%lu,\"events\":[",
			 mode_on ? "true" : "false", mhz, (unsigned)CW.wpm, (int)CW.power_dbm, (unsigned)CW.over_db,
			 (int)hw_rf_min_dbm(), (int)hw_rf_max_dbm(), cw_sending() ? "true" : "false", carrier ? "true" : "false",
			 (int)(noise_q8 / 256), sig_dbm, note, heard.text, keyed.text, (unsigned long)now, (unsigned long)upto);
	bool ok = n > 0 && (size_t)n < max;
	for (int i = 0; ok && i < k; i++) {
		int w = snprintf(buf + n, max - (size_t)n, "%s[%lu,%lu,%u,%u]", i ? "," : "", (unsigned long)ev[i].seq,
				 (unsigned long)ev[i].ms, (unsigned)ev[i].down, (unsigned)ev[i].ours);
		ok = w > 0 && (size_t)(n + w) < max;
		n += w;
	}
	app_unlock();
	if (!ok || (size_t)n + 3 > max)
		return 0;
	buf[n++] = ']';
	buf[n++] = '}';
	buf[n] = 0;
	return (size_t)n;
}
