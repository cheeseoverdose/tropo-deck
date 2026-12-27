// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Voice through the DM-32UV: a recording goes down the cable ahead of what goes out, and the radio keys its FM channel,
// plays it and sends its callsign in Morse after it (Tropo's docs/spec/host-voice.md). The radio does its own checks of the
// channel, its band, its battery and its time-out, and PTT on it ends it
#include "dm32_own.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_STATUS, OP_BEGIN, OP_CANCEL = 4 };	// (and DATA and GO: dm_stream_step)
enum { F_BEGUN = 1, F_ON_AIR = 2, F_NARROW = 4 };
enum { ST_IDLE, ST_WAITING, ST_SENDING, ST_NAME, ST_SENT, ST_STOPPED, ST_REFUSED };
enum { WHY_NONE, WHY_CANCELLED, WHY_PTT, WHY_BEHIND, WHY_GONE, WHY_LONG, WHY_BUSY, WHY_NOT_FM, WHY_SCANNING, WHY_NO_PATH, WHY_NOT_HAM,
       WHY_NO_CALL, WHY_TIME_OUT, WHY_DENIED };
#define STATUS_MS	3000u		// while its page is up
#define AFTER_S		6		// the pause and the callsign after a recording

static dm_say_t T;			// what the screens copy
static bool found;
static uint32_t next_status;
static struct { uint8_t *d; uint32_t n; bool cancel; } want;
static struct {
	uint8_t *d;
	uint32_t n;
	bool begun, stopping;
	uint32_t until, next;
	uint16_t number;		// the radio counts the recordings begun: this one
	dm_stream_t s;
} tx;
static struct { uint8_t state, why, deny, flags; uint16_t number; uint32_t played_ms; } now;	// as the radio said last

static const char *why_text(int why, int deny)
{
	static const char *const w[] = { "", "Stopped", "PTT on the radio stopped it", "The cable fell behind", "The P4 stopped sending it",
		"It ran past its time limit", "The channel stayed busy", "The radio isn't on an FM channel", "The radio is scanning",
		"This radio has no way to play it", "The channel isn't in an amateur band", "The radio has no callsign: set it in its Tools > APRS",
		"It is longer than the channel's time-out", "The radio may not send on this channel" };
	switch (why == WHY_DENIED ? deny : 0) {
	case 1: return "The channel is receive only";
	case 2: return "The frequency is outside the radio's bands";
	case 4: return "The channel has no transmit frequency";
	case 13: return "Transmitting is switched off on the radio";
	case 14: return "The radio's battery is too low";
	case 15: return "The air band is receive only";
	case 16: return "The broadcast band is receive only";
	case 18: return "The radio's hardware option isn't set yet";
	case 19: return "The radio's transmitter refused";
	default: return why >= 0 && why < (int)(sizeof(w) / sizeof(w[0])) ? w[why] : "The radio said no";
	}
}

static bool status(void)		// false: no answer
{
	uint8_t r[42 + 12];
	const uint8_t op = OP_STATUS;
	int got = 0;
	const int st = dm_ask(DL_VOICE, &op, 1, r, sizeof(r), &got);
	if (st < 0)
		return false;
	dm_lock();
	const dm_say_t was = T;
	T.known = true;
	T.built = st == DL_OK && got >= 42;
	if (T.built) {
		now.flags = r[1];
		now.state = r[2];
		now.why = r[3];
		now.deny = r[4];
		now.number = dl_u16(r + 5);
		now.played_ms = dl_u32(r + 19);
		const int why = r[33];
		T.narrow = r[1] & F_NARROW;
		T.busy = why == WHY_BUSY;
		T.can = why == WHY_NONE || T.busy;
		snprintf(T.why, sizeof(T.why), "%s", T.can ? "" : why_text(why, r[34]));
		T.hz = dl_u32(r + 35);
		const int most = dl_u16(r + 31), out = dl_u16(r + 39), fits = out ? out - AFTER_S : most;
		T.longest_s = (uint16_t)(fits < most ? fits < 0 ? 0 : fits : most);
		int c = r[41] < got - 42 ? r[41] : got - 42;
		c = c < (int)sizeof(T.call) - 1 ? c : (int)sizeof(T.call) - 1;
		memcpy(T.call, r + 42, (size_t)c);
		T.call[c] = 0;
		if (tx.begun && now.number == tx.number && r[1] & F_BEGUN) {
			T.tx = (uint8_t)(now.state == ST_SENDING ? DMX_SENDING : now.state == ST_NAME ? DMX_NAME : tx.s.go ? DMX_WAITING : DMX_LOADING);
			T.said_s = (uint16_t)(now.played_ms / 1000u);
		}
	}
	const bool moved = memcmp(&was, &T, sizeof(T)) != 0;
	dm_unlock();
	if (moved)
		dm_changed();
	return true;
}

static void over(int state, const char *why)
{
	dm_lock();
	free(tx.d);
	memset(&tx, 0, sizeof(tx));
	T.tx = (uint8_t)state;
	if (state == DMX_SENT)
		T.said_s = T.total_s;
	snprintf(T.tx_why, sizeof(T.tx_why), "%s", why);
	dm_unlock();
	dm_changed();
	next_status = dm_ms();
}

static void begin(void)
{
	uint8_t q[5] = { OP_BEGIN }, r[12];
	dl_p32(q + 1, tx.n);
	int got = 0;
	tx.next = dm_ms() + 200u;
	const int st = dm_ask(DL_VOICE, q, 5, r, sizeof(r), &got);
	if (st < 0 || (st == DL_BUSY && !dm_due(tx.until)))
		return;
	if (st != DL_OK || got < 12) {
		over(DMX_FAILED, st == DL_REFUSED && got >= 2 ? why_text(r[0], r[1]) : st == DL_BAD_ARG ? "It is too long for the radio" :
		     st == DL_BUSY ? "The radio is busy sending" : st == DL_UNKNOWN || st == DL_UNAVAILABLE ?
		     "The radio's firmware can't play recordings: update Tropo on it" : "The radio said no");
		return;
	}
	tx.s = (dm_stream_t){ .cmd = DL_VOICE, .total = tx.n, .ring = dl_u16(r) };
	tx.begun = true;
	tx.number = 0;
	tx.next = dm_ms() + 500u;
	if (status())
		tx.number = now.number;
	dm_lock();
	T.tx = DMX_LOADING;
	dm_unlock();
	dm_changed();
}

static void finish(void)		// the radio has it no longer
{
	if (!status())
		return;
	if (now.number != tx.number)
		over(DMX_FAILED, "The radio lost it");
	else if (now.state == ST_SENT)
		over(DMX_SENT, "");
	else
		over(now.state == ST_REFUSED ? DMX_FAILED : DMX_STOPPED, now.why ? why_text(now.why, now.deny) : "Stopped");
}

static void give(uint32_t at, uint8_t *out, int n) { memcpy(out, tx.d + at, (size_t)n); }

void dm_say_found(void)
{
	found = true;
	next_status = dm_ms();
	dm_lock();
	T.known = false;
	dm_unlock();
}

void dm_say_lost(void)
{
	if (!found && !tx.d)
		return;
	found = false;
	if (tx.d)
		over(DMX_FAILED, "The radio stopped answering");
	dm_lock();
	if (want.d) {
		T.tx = DMX_FAILED;
		snprintf(T.tx_why, sizeof(T.tx_why), "The radio stopped answering");
	}
	free(want.d);
	want.d = NULL;
	want.cancel = false;
	T.known = T.built = T.can = false;
	dm_unlock();
}

bool dm_say_busy(void) { return tx.d != NULL; }

bool dm_say_step(uint32_t *wait)
{
	if (!found)
		return false;
	dm_lock();
	if (want.d && !tx.d) {
		memset(&tx, 0, sizeof(tx));
		tx.d = want.d;
		tx.n = want.n;
		want.d = NULL;
		want.cancel = false;
		tx.until = dm_ms() + 5000u;
		tx.next = dm_ms();
	}
	const bool cancel = want.cancel;
	want.cancel = false;
	dm_unlock();
	if (!tx.d) {
		if (dm_watched() != DMW_SAY || !dm_due(next_status))
			return false;
		next_status = dm_ms() + STATUS_MS;
		status();
		return true;
	}
	if (cancel && !tx.begun) {
		over(DMX_STOPPED, "Stopped");
		return true;
	}
	if (cancel && !tx.stopping) {
		const uint8_t op = OP_CANCEL;
		dm_ask(DL_VOICE, &op, 1, NULL, 0, NULL);
		tx.stopping = true;
		return true;
	}
	if (!dm_due(tx.next) && !tx.begun) {
		*wait = *wait < 50 ? *wait : 50;
		return false;
	}
	if (dm_due(tx.next)) {
		if (!tx.begun) {
			begin();
		} else {
			tx.next = dm_ms() + 500u;
			status();
		}
		return true;
	}
	switch (dm_stream_step(&tx.s, tx.stopping, give, wait)) {
	case DMS_NOT_DUE: return false;
	case DMS_GONE: finish(); return true;
	default: return true;
	}
}

// ---- For the screens ----------------------------------------------------------------------------------------------
void dm32_say(dm_say_t *s)
{
	dm_lock();
	*s = T;
	dm_unlock();
}

bool dm32_say_send(uint8_t *adpcm, uint32_t n)
{
	dm_lock();
	const bool ok = adpcm && n && found && !want.d && !tx.d;
	if (ok) {
		want.d = adpcm;
		want.n = n;
		want.cancel = false;
		T.tx = DMX_STARTING;
		T.tx_why[0] = 0;
		T.said_s = 0;
		T.total_s = (uint16_t)((n * 2u + DM_SAY_RATE / 2u) / DM_SAY_RATE);
	}
	dm_unlock();
	if (!ok)
		free(adpcm);
	return ok;
}

void dm32_say_cancel(void)
{
	dm_lock();
	if (want.d) {
		free(want.d);
		want.d = NULL;
		T.tx = DMX_STOPPED;
		snprintf(T.tx_why, sizeof(T.tx_why), "Stopped");
	} else if (tx.d) {
		want.cancel = true;
	}
	dm_unlock();
}

void dm32_say_seen(void)
{
	dm_lock();
	if (!want.d && !tx.d)
		T.tx = DMX_NONE;
	dm_unlock();
}

// ---- Speech, as the radio wants it --------------------------------------------------------------------------------
// From 8 kHz to 6: each sample is made of those about it, by a filter that leaves out what 6 kHz can't carry
#define TAPS 28
static void down(const int16_t *in, uint32_t n, float *out, uint32_t m)
{
	float h[3][TAPS];
	for (int p = 0; p < 3; p++) {		// a sample falls on one of the old ones, or a third or two thirds of the way on
		float sum = 0;
		for (int k = 0; k < TAPS; k++) {
			const float t = (float)(k - TAPS / 2 + 1) - (float)p / 3.0f, x = 3.1415927f * t * 0.69f;	// 2760 Hz
			const float u = 3.1415927f * t / (TAPS / 2.0f);
			h[p][k] = (fabsf(x) < 1e-4f ? 1 : sinf(x) / x) * (fabsf(t) < TAPS / 2.0f ? 0.42f + 0.5f * cosf(u) + 0.08f * cosf(2 * u) : 0);
			sum += h[p][k];
		}
		for (int k = 0; k < TAPS; k++)
			h[p][k] /= sum;
	}
	for (uint32_t i = 0; i < m; i++) {
		const uint32_t at = i * 4u / 3u;
		const float *f = h[i * 4u % 3u];
		float v = 0;
		for (int k = 0; k < TAPS; k++) {
			const int64_t j = (int64_t)at + k - TAPS / 2 + 1;
			v += j >= 0 && j < n ? f[k] * (float)in[j] : 0;
		}
		out[i] = v / 32768.0f;
	}
}

static const int16_t steps[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
	107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
	1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
	10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };

uint8_t *dm32_say_pack(const int16_t *pcm, uint32_t n, bool narrow, uint32_t *bytes)
{
	uint32_t m = n * 3u / 4u;
	const uint32_t most = DM_SAY_MAX_S * DM_SAY_RATE;
	m = m < most ? m : most;
	m &= ~1u;
	float *x = malloc((m ? m : 1) * sizeof(float));
	uint8_t *o = calloc(m / 2u + 1, 1);
	if (!x || !o || !m) {
		free(x);
		free(o);
		return NULL;
	}
	down(pcm, n, x, m);
	// what is over a tenth of full is brought down to a third as far over it, quickly, and let go of slowly: the quiet parts of
	// speech carry on FM as the loud ones do
	float env = 0, peak = 0, lx = 0, ly = 0;
	for (uint32_t i = 0; i < m; i++) {
		const float hp = 0.79f * (ly + x[i] - lx);	// (what is under 250 Hz only takes deviation)
		lx = x[i];
		ly = hp;
		const float a = fabsf(hp);
		env += (a - env) * (a > env ? 0.0165f : 0.00167f);	// 10 ms, 100 ms
		x[i] = env > 0.1f ? hp * powf(env * 10.0f, -2.0f / 3.0f) : hp;
		peak = fabsf(x[i]) > peak ? fabsf(x[i]) : peak;
	}
	const float gain = peak > 0.001f ? (narrow ? 0.60f : 0.89f) * 32767.0f / peak : 0;
	int pred = 0, index = 0;
	for (uint32_t i = 0; i < m; i++) {
		int v = (int)lroundf(x[i] * gain), step = steps[index], diff, code = 0, delta = step >> 3;
		v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		diff = v - pred;
		if (diff < 0) {
			code = 8;
			diff = -diff;
		}
		if (diff >= step) {
			code |= 4;
			diff -= step;
			delta += step;
		}
		if (diff >= step >> 1) {
			code |= 2;
			diff -= step >> 1;
			delta += step >> 1;
		}
		if (diff >= step >> 2) {
			code |= 1;
			delta += step >> 2;
		}
		pred += code & 8 ? -delta : delta;
		pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
		static const int8_t by[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
		index += by[code & 7];
		index = index < 0 ? 0 : index > 88 ? 88 : index;
		o[i / 2] |= (uint8_t)(i & 1 ? code << 4 : code);
	}
	free(x);
	*bytes = m / 2u;
	return o;
}
