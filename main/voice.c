// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Voice memos: see voice.h. Nothing here touches a chip, so all of it runs in the host tests (host/test_voice.c).
//
// Three tasks come through here. The voice task runs voice_step and is the only one that touches the microphone,
// the speaker and the codec; its stack is in the PSRAM, so nothing it calls may write flash (no files, no saved
// settings: those are left for the UI's task, voice_ui_poll). The UI's task gives the orders and reads the memos
// kept on the card. The radio task brings the memos that come. What they share is under the app's lock.
#include "voice.h"
#include "app.h"
#include "companion.h"
#include "codec2/codec2.h"
#include <dirent.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define VOICE_CFG_VERSION 1
#define REC_FILE_MAX	(VOICE_HEAD + 400u * VOICE_MAX_S)	// a memo recorded here
_Static_assert(REC_FILE_MAX <= VOICE_FILE_MAX, "a memo recorded here is one this radio plays");
_Static_assert(VOICE_FILE_MAX <= COMP_FILE_MAX, "a memo is a file the link carries");

const voice_mode_t voice_modes[VOICE_M_N] = {
	{ CODEC2_MODE_3200, "3200", 160, 8, 400 },
	{ CODEC2_MODE_1300, "1300", 320, 7, 175 },
	{ CODEC2_MODE_700C, "700C", 320, 4, 100 },
};
#define FRAME_MAX 320	// the longest frame's samples
// The microphone's converter is sending nothing: 600 ms of one value. Its own start is over well before that
#define DEAD_AFTER	(VOICE_HW_RATE * 6u / 10u)

// ---- Settings -------------------------------------------------------------------------------------------------------
voice_cfg_t VOICE;

static void cfg_defaults(void)
{
	memset(&VOICE, 0, sizeof(VOICE));
	VOICE.version = VOICE_CFG_VERSION;
	VOICE.quality = VOICE_Q_AUTO;
	VOICE.volume = 8;
	VOICE.gain = VOICE_GAIN_DEF;
	VOICE.input = VOICE_IN_AUTO;
	VOICE.autoplay = true;
}

void voice_start(void)
{
	voice_cfg_t c;
	cfg_defaults();
	if (hw_kv_get("voice", &c, sizeof(c)) && c.version == VOICE_CFG_VERSION && c.quality < VOICE_Q_N && c.volume >= 1 &&
	    c.volume <= VOICE_VOL_MAX && c.gain <= VOICE_GAIN_MAX && c.input < VOICE_IN_N) {
		c.to[TL_CALL_LEN - 1] = 0;
		VOICE = c;
	}
}

void voice_save(void) { hw_kv_set("voice", &VOICE, sizeof(VOICE)); }

int voice_gain_db10(uint8_t gain)
{
	static const uint16_t top[4] = { 330, 345, 360, 375 };
	if (gain > VOICE_GAIN_MAX)
		gain = VOICE_GAIN_MAX;
	return gain <= 10 ? gain * 30 : top[gain - 11];
}

// ---- Clicks on the microphone's line ---------------------------------------------------------------------------------
#define CLICK_OF_SPREAD	6	// a click stands this many times further out than the seven's middle distance
#define CLICK_OF_LATELY	6	// ... and than the samples let through lately did

static void sort7(int32_t *v)
{
	for (int i = 1; i < 7; i++) {
		int32_t x = v[i];
		int j = i;
		while (j > 0 && v[j - 1] > x) {
			v[j] = v[j - 1];
			j--;
		}
		v[j] = x;
	}
}

int voice_deglitch(voice_dg_t *st, const int16_t *in, int n, int step, int16_t *out)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		memmove(st->w, st->w + 1, 6 * sizeof(st->w[0]));
		st->w[6] = in[i * step];
		if (st->have < 6) {
			st->have++;
			continue;
		}
		int32_t v[7];
		for (int k = 0; k < 7; k++)
			v[k] = st->w[k];
		sort7(v);
		int32_t mid = v[3];
		for (int k = 0; k < 7; k++)
			v[k] = st->w[k] > mid ? st->w[k] - mid : mid - st->w[k];
		int32_t out_by = v[3];		// the one judged: how far from the middle value of the seven
		sort7(v);
		int32_t most = VOICE_CLICK_MIN, spread = CLICK_OF_SPREAD * v[3],
			lately = CLICK_OF_LATELY * (int32_t)(st->resid >> 6);
		if (spread > most)
			most = spread;
		if (lately > most)
			most = lately;
		if (out_by > most) {
			out[w++] = (int16_t)mid;
			st->taken++;
		} else {
			out[w++] = st->w[3];
			st->resid += (uint32_t)out_by - (st->resid >> 6);
		}
	}
	return w;
}

// ---- 16 kHz <-> 8 kHz -----------------------------------------------------------------------------------------------
// A half-band low-pass for 16 kHz, a windowed sinc (Kaiser, beta 6) in Q15: flat to 3.4 kHz, 6 dB down at 4 kHz,
// more than 60 dB down from 4.7 kHz. Every second coefficient but the middle one is zero, as a half-band's are
static const int16_t fir[VOICE_FIR] = {
	-7, 0, 23, 0, -55, 0, 107, 0, -189, 0, 311, 0, -489, 0, 750, 0, -1150, 0, 1830, 0, -3318, 0, 10377, 16388,
	10377, 0, -3318, 0, 1830, 0, -1150, 0, 750, 0, -489, 0, 311, 0, -189, 0, 107, 0, -55, 0, 23, 0, -7,
};
#define FIR_MID	(VOICE_FIR / 2)		// the middle coefficient: 23
#define UP_N	(VOICE_FIR / 2 + 1)	// 8 kHz samples the way up looks back over: 24

static int16_t sat16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

int voice_down(voice_rs_t *st, const int16_t *in, int n, int step, int16_t *out)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		st->h[st->pos] = in[i * step];
		st->pos = (uint8_t)(st->pos + 1 == VOICE_FIR ? 0 : st->pos + 1);
		st->phase ^= 1;
		if (st->phase)
			continue;	// one out for two in
		int32_t acc = 16384;
		int at = st->pos;	// the oldest sample kept; the filter is the same read either way
		for (int k = 0; k < VOICE_FIR; k++) {
			acc += (int32_t)fir[k] * st->h[at];
			at = at + 1 == VOICE_FIR ? 0 : at + 1;
		}
		out[w++] = sat16(acc >> 15);
	}
	return w;
}

int voice_up(voice_rs_t *st, const int16_t *in, int n, int16_t *out)
{
	// Between every two samples a zero, then the same filter at twice the gain: the samples that fall on the even
	// coefficients make one output, the one on the middle coefficient the other
	for (int i = 0; i < n; i++) {
		st->h[st->pos] = in[i];
		st->pos = (uint8_t)(st->pos + 1 == UP_N ? 0 : st->pos + 1);
		int32_t acc = 8192;
		int at = st->pos;	// the oldest: UP_N - 1 samples back
		for (int t = UP_N - 1; t >= 0; t--) {
			acc += (int32_t)fir[2 * t] * st->h[at];
			at = at + 1 == UP_N ? 0 : at + 1;
		}
		int mid = st->pos + UP_N - 1 - FIR_MID / 2;	// FIR_MID / 2 samples back
		mid = mid >= UP_N ? mid - UP_N : mid;
		out[2 * i] = sat16(acc >> 14);
		out[2 * i + 1] = sat16(((int32_t)fir[FIR_MID] * st->h[mid] + 8192) >> 14);
	}
	return 2 * n;
}

// ---- A recording made ready for the codec -------------------------------------------------------------------------
#define WIN		160	// 20 ms: the stretch loudness is measured over
#define EDGE_HEAD	1200	// 150 ms dropped at the start: the key's click, the microphone coming on
#define EDGE_TAIL	800	// 100 ms dropped at the end: the click of letting go
#define PAD_HEAD	960	// 120 ms kept before the first sound
#define PAD_TAIL	1600	// 200 ms kept after the last
#define FADE		40	// 5 ms in and out
#define LEVEL_TARGET	4600.0f	// the loud parts after levelling: 17 dB below full scale, as speech for a codec is
#define PEAK_MAX	29000.0f
#define GAIN_MAX	250.0f	// 48 dB: what a quiet microphone setting may be made up by
#define HEARD_MIN	12	// loud parts below this are an input with nothing on it
#define WINDOWS_MAX	(VOICE_MAX_S * VOICE_RATE / WIN + 2)

// Only the voice task (and a test) measures, one recording at a time
static EXT_BSS uint16_t win_rms[WINDOWS_MAX], win_sorted[WINDOWS_MAX];

static int windows(const int16_t *p, int n)
{
	int nw = n / WIN;
	if (nw > (int)WINDOWS_MAX)
		nw = (int)WINDOWS_MAX;
	for (int w = 0; w < nw; w++) {
		uint64_t sum = 0;
		for (int i = 0; i < WIN; i++) {
			int32_t v = p[w * WIN + i];
			sum += (uint64_t)(v * v);
		}
		win_rms[w] = (uint16_t)sqrtf((float)sum / WIN);
	}
	return nw;
}

static int cmp_u16(const void *a, const void *b) { return (int)*(const uint16_t *)a - (int)*(const uint16_t *)b; }

// The value percent of the windows are at or below; win_sorted has to be sorted
static uint16_t at_percent(int nw, int percent) { return nw ? win_sorted[(nw - 1) * percent / 100] : 0; }

static int measure(const int16_t *p, int n)
{
	int nw = windows(p, n);
	memcpy(win_sorted, win_rms, sizeof(win_rms[0]) * (size_t)nw);
	qsort(win_sorted, (size_t)nw, sizeof(win_sorted[0]), cmp_u16);
	return nw;
}

uint32_t voice_loudness(const int16_t *pcm, int n)
{
	if (n < EDGE_HEAD + EDGE_TAIL + 4 * WIN)
		return 0;
	int nw = measure(pcm + EDGE_HEAD, n - EDGE_HEAD - EDGE_TAIL);
	return at_percent(nw, 95);
}

int voice_condition(int16_t *pcm, int n)
{
	if (n < EDGE_HEAD + EDGE_TAIL + 4 * WIN)
		return 0;
	// Rumble, wind and handling below 150 Hz, and whatever offset the converter has: a second-order Butterworth
	// high-pass (150 Hz at 8 kHz)
	const float b0 = 0.92006616f, b1 = -1.84013232f, b2 = 0.92006616f, a1 = -1.83373266f, a2 = 0.84653197f;
	float z1 = 0, z2 = 0;
	for (int i = 0; i < n; i++) {
		float x = pcm[i], y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2;
		z2 = b2 * x - a2 * y;
		pcm[i] = sat16((int32_t)lrintf(y));
	}
	const int16_t *p = pcm + EDGE_HEAD;
	int m = n - EDGE_HEAD - EDGE_TAIL;
	int nw = measure(p, m);
	uint32_t loud = at_percent(nw, 95), quiet = at_percent(nw, 10);
	// Speech comes and goes from one 20 ms to the next; the room's noise, or an input with nothing on it, doesn't
	if (loud < HEARD_MIN || (loud < 1000u && loud * 2u < quiet * 5u))
		return 0;
	uint32_t thr = loud / 20u > quiet * 2u ? loud / 20u : quiet * 2u;
	if (thr > loud / 2u)
		thr = loud / 2u;
	int first = 0, last = nw - 1;
	while (first < nw && win_rms[first] < thr)
		first++;
	while (last > first && win_rms[last] < thr)
		last--;
	if (first >= nw)
		return 0;
	int a = first * WIN - PAD_HEAD, b = (last + 1) * WIN + PAD_TAIL;
	if (a < 0)
		a = 0;
	if (b > m)
		b = m;
	// how loud the part that is kept is: the quiet that was cut off doesn't count any more
	int kept = last - first + 1;
	memcpy(win_sorted, win_rms + first, sizeof(win_rms[0]) * (size_t)kept);
	qsort(win_sorted, (size_t)kept, sizeof(win_sorted[0]), cmp_u16);
	loud = at_percent(kept, 95);
	// The loud parts to the level speech is given to a codec at. What then stands above the top is held there: the
	// odd peak of a voice, or a knock on the case, which must not be what the level is set by
	float g = LEVEL_TARGET / (float)loud;
	if (g > GAIN_MAX)
		g = GAIN_MAX;
	int len = b - a;
	for (int i = 0; i < len; i++) {
		float v = (float)p[a + i] * g;
		if (i < FADE)
			v *= (float)i / FADE;
		if (len - 1 - i < FADE)
			v *= (float)(len - 1 - i) / FADE;
		pcm[i] = (int16_t)(v > PEAK_MAX ? PEAK_MAX : v < -PEAK_MAX ? -PEAK_MAX : v);	// a + EDGE_HEAD > 0: moves down
	}
	return len;
}

// ---- A memo as a file ------------------------------------------------------------------------------------------------
static const uint8_t magic[3] = { 0xC0, 0xDE, 0xC2 };

uint32_t voice_file_bytes(int mode, uint32_t n)
{
	const voice_mode_t *vm = &voice_modes[mode];
	return VOICE_HEAD + (n + vm->samples - 1u) / vm->samples * vm->bytes;
}

void voice_c2_head(uint8_t *file, int mode)
{
	memcpy(file, magic, 3);
	file[3] = CODEC2_VERSION_MAJOR;
	file[4] = CODEC2_VERSION_MINOR;
	file[5] = voice_modes[mode].c2;
	file[6] = 0;
}

bool voice_c2_check(const uint8_t *file, uint32_t len, int *mode, uint32_t *frames)
{
	if (len <= VOICE_HEAD || len > VOICE_FILE_MAX || memcmp(file, magic, 3) != 0)
		return false;
	for (int m = 0; m < VOICE_M_N; m++) {
		const voice_mode_t *vm = &voice_modes[m];
		if (vm->c2 != file[5])
			continue;
		uint32_t body = len - VOICE_HEAD;
		if (body % vm->bytes != 0 || body / vm->bytes * vm->samples > VOICE_PLAY_S * VOICE_RATE)
			return false;
		*mode = m;
		*frames = body / vm->bytes;
		return true;
	}
	return false;
}

static void frame_of(const int16_t *pcm, uint32_t n, uint32_t frame, unsigned samples, short *out)
{
	uint32_t at = frame * samples, have = at < n ? n - at : 0;
	if (have > samples)
		have = samples;
	memcpy(out, pcm + at, have * sizeof(short));
	memset(out + have, 0, (samples - have) * sizeof(short));	// the last frame is filled out with silence
}

uint32_t voice_encode(int mode, const int16_t *pcm, uint32_t n, uint8_t *file, uint32_t max)
{
	if (mode < 0 || mode >= VOICE_M_N || n == 0 || voice_file_bytes(mode, n) > max)
		return 0;
	const voice_mode_t *vm = &voice_modes[mode];
	struct CODEC2 *c = codec2_create(vm->c2);
	if (c == NULL)
		return 0;
	uint32_t frames = (n + vm->samples - 1u) / vm->samples;
	short fr[FRAME_MAX];
	voice_c2_head(file, mode);
	for (uint32_t f = 0; f < frames; f++) {
		frame_of(pcm, n, f, vm->samples, fr);
		codec2_encode(c, file + VOICE_HEAD + f * vm->bytes, fr);
	}
	codec2_destroy(c);
	return VOICE_HEAD + frames * vm->bytes;
}

uint32_t voice_decode(const uint8_t *file, uint32_t len, int16_t *pcm, uint32_t max)
{
	int mode;
	uint32_t frames;
	if (!voice_c2_check(file, len, &mode, &frames) || frames * voice_modes[mode].samples > max)
		return 0;
	const voice_mode_t *vm = &voice_modes[mode];
	struct CODEC2 *c = codec2_create(vm->c2);
	if (c == NULL)
		return 0;
	for (uint32_t f = 0; f < frames; f++)
		codec2_decode(c, (short *)pcm + f * vm->samples, file + VOICE_HEAD + f * vm->bytes);
	codec2_destroy(c);
	return frames * vm->samples;
}

int voice_pick_mode(uint8_t quality, uint32_t n, uint32_t fits, uint32_t (*air)(uint32_t bytes, void *ctx), void *ctx)
{
	uint32_t said_ms = n / (VOICE_RATE / 1000u), limit = said_ms * 5u / 2u;
	if (limit < 20000u)
		limit = 20000u;
	int smallest = -1;
	for (int m = quality == VOICE_Q_AUTO ? 0 : quality - VOICE_Q_3200; m < VOICE_M_N; m++) {
		uint32_t bytes = voice_file_bytes(m, n);
		if (bytes > fits)
			continue;
		if (quality != VOICE_Q_AUTO || air == NULL || air(bytes, ctx) <= limit)
			return m;
		smallest = m;
	}
	return smallest;
}

uint32_t voice_play_lead(uint32_t frames, uint32_t frame_ms, uint32_t done, uint32_t done_ms)
{
	// The speaker takes a frame every frame_ms; unpacking one takes done_ms / done, reckoned 15% slower to be safe.
	// Unpacking that is faster than talking needs only a few frames in hand; unpacking that is slower has to be far
	// enough ahead that it ends before the speaker catches up
	const uint32_t cushion = 3;
	if (frames <= cushion)
		return frames;
	if (done < cushion)
		return cushion;
	uint64_t each = (uint64_t)done_ms * 115u, real = (uint64_t)frame_ms * 100u * done;	// each / real: unpacking to talking
	uint32_t lead = cushion;
	if (each > real)
		lead += (uint32_t)((uint64_t)frames * (each - real) / each) + 1u;
	return lead > frames ? frames : lead;
}

// ---- What is going ------------------------------------------------------------------------------------------------
static struct {
	uint8_t state;
	// orders, set by the other tasks under the app's lock
	bool rec_want, cancel, test_want, play_pending;
	voice_raw_fn raw;		// what is recorded is for this, not for a station on the link
	char to[TL_CALL_LEN];
	uint32_t pend_len;
	char pend_who[TL_CALL_LEN + 8];
	// recording and the microphone test
	int16_t *rec[2];		// the two inputs at 8 kHz
	uint32_t rec_n, rec_max;
	voice_dg_t dg[2];
	voice_rs_t down[2];
	uint8_t level[2];
	bool clip;
	uint32_t test_ms;		// when the test turns itself off
	// whether the converter is sending anything, and the clicks on its line
	uint32_t same_n, sec_n;		// samples in a row that were one value; samples of the second being counted
	bool live, dead, again;		// something came that wasn't one value; nothing has, for too long; set up a second time
	uint16_t clicks;
	// packing
	struct CODEC2 *c2;
	int mode;
	int16_t *pcm;
	uint32_t pcm_n, frames, frame;
	// the last memo recorded here
	bool have_last;
	uint32_t last_len, last_ms;
	int last_mode;
	char last_to[TL_CALL_LEN];
	uint16_t last_no;
	int send_id;
	// playing
	uint32_t play_len, play_t0, dec, dec_ms, fed, chunk_n, chunk_have, chunk_off;
	bool spk;
	voice_rs_t up;
	char play_who[TL_CALL_LEN + 8];
	char note[56];
	bool warn, save_due;
} V;

static EXT_BSS uint8_t last_file[REC_FILE_MAX];		// the last memo recorded here
static EXT_BSS uint8_t work_file[REC_FILE_MAX];		// the one being packed
static EXT_BSS uint8_t pend_file[VOICE_FILE_MAX];	// the one to play next
static EXT_BSS uint8_t play_file[VOICE_FILE_MAX];	// the one playing: the voice task's own
static int16_t io[2 * 320], clean[320], chunk[2 * 160];

static void say(bool warn, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(bool warn, const char *fmt, ...)
{
	char line[sizeof(V.note)];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	app_lock();
	memcpy(V.note, line, sizeof(V.note));
	V.warn = warn;
	app_unlock();
	ui_dirty_from_task();
}

static void set_state(uint8_t state)
{
	app_lock();
	V.state = state;
	app_unlock();
	ui_dirty_from_task();
}

void voice_status(voice_status_t *st)
{
	memset(st, 0, sizeof(*st));
	app_lock();
	st->state = V.state;
	st->talking = V.state == VS_REC || V.rec_want;
	st->rec_ms = V.rec_n / (VOICE_RATE / 1000u);
	st->max_ms = V.rec_max / (VOICE_RATE / 1000u);
	st->level[0] = V.level[0];
	st->level[1] = V.level[1];
	st->clip = V.clip;
	bool mic = V.state == VS_REC || V.state == VS_TEST;
	st->dead = mic && V.dead && VOICE.gain >= VOICE_GAIN_LIVE;
	st->clicks = mic ? V.clicks : 0;
	st->pct = V.state == VS_PACK && V.frames ? (uint8_t)(V.frame * 100u / V.frames) : 0;
	if (V.state == VS_PLAY) {
		st->play_ms = V.fed / (VOICE_RATE / 1000u);
		st->play_total_ms = V.frames * voice_modes[V.mode].samples / (VOICE_RATE / 1000u);
		memcpy(st->play_who, V.play_who, sizeof(st->play_who));
	}
	memcpy(st->note, V.note, sizeof(st->note));
	st->warn = V.warn;
	st->have_last = V.have_last;
	st->last_ms = V.last_ms;
	st->last_bytes = V.last_len;
	st->last_mode = (uint8_t)V.last_mode;
	memcpy(st->last_to, V.last_to, sizeof(st->last_to));
	st->send_id = V.send_id;
	app_unlock();
}

bool voice_busy(void)
{
	app_lock();
	bool busy = V.state != VS_IDLE || V.rec_want || V.play_pending || V.test_want;
	app_unlock();
	return busy;
}

// The most seconds a memo to call may last now: what fits in its time on the air in the smallest mode
static uint32_t most_seconds(const char *call)
{
	uint32_t fits = companion_fits(call);
	uint32_t s = fits > VOICE_HEAD ? (fits - VOICE_HEAD) / voice_modes[VOICE_M_N - 1].bytes_s : 0;
	return s > VOICE_MAX_S ? VOICE_MAX_S : s;
}

// Why a memo for call can't go, or can't be as long as it is: its link is too slow for any, or for this one
static void too_long(const char *call, char *why, size_t n)
{
	uint32_t most = most_seconds(call);
	if (most < 3u)
		snprintf(why, n, "The link to %s is too slow for voice now", call);
	else
		snprintf(why, n, "Too long for %s now: %u s at most", call, (unsigned)most);
}

bool voice_rec_start(const char *to, char *why, size_t n)
{
	char call[TL_CALL_LEN];
	int e = companion_file_check(to, VOICE_HEAD + 2u * voice_modes[VOICE_M_N - 1].bytes_s);
	if (e != COMP_OK && e != COMP_E_AIR) {
		snprintf(why, n, "%s", companion_err(e));
		return false;
	}
	if (!hw_mic_present()) {
		snprintf(why, n, "No microphone found");
		return false;
	}
	(void)companion_call(to, call);
	uint32_t most = most_seconds(call);
	if (most < 3u) {
		too_long(call, why, n);
		return false;
	}
	app_lock();
	// the talk key stops a memo that is playing, and the microphone test; a memo being packed is finished first
	bool free_now = (V.state == VS_IDLE || V.state == VS_PLAY || V.state == VS_TEST) && !V.rec_want && !V.play_pending;
	if (free_now) {
		memcpy(V.to, call, sizeof(V.to));
		V.rec_max = most * VOICE_RATE;
		V.rec_n = 0;
		V.cancel = false;
		V.test_want = false;
		V.raw = NULL;
		V.rec_want = true;
	}
	app_unlock();
	if (!free_now)
		snprintf(why, n, "Something else is still going");
	return free_now;
}

bool voice_rec_raw(voice_raw_fn got, int most_s, char *why, size_t n)
{
	if (!hw_mic_present()) {
		snprintf(why, n, "No microphone found");
		return false;
	}
	app_lock();
	const bool free_now = (V.state == VS_IDLE || V.state == VS_PLAY || V.state == VS_TEST) && !V.rec_want && !V.play_pending;
	if (free_now) {
		V.rec_max = ((uint32_t)most_s < VOICE_MAX_S ? (uint32_t)most_s : VOICE_MAX_S) * VOICE_RATE;
		V.rec_n = 0;
		V.cancel = V.test_want = false;
		V.raw = got;
		V.rec_want = true;
	}
	app_unlock();
	if (!free_now)
		snprintf(why, n, "Something else is still going");
	return free_now;
}

void voice_rec_stop(void)
{
	app_lock();
	V.rec_want = false;
	app_unlock();
}

void voice_cancel(void)
{
	app_lock();
	if (V.state != VS_IDLE || V.rec_want || V.play_pending)
		V.cancel = true;
	V.rec_want = false;
	V.play_pending = false;
	V.test_want = false;
	app_unlock();
}

bool voice_play(const uint8_t *file, uint32_t len, const char *who)
{
	int mode;
	uint32_t frames;
	if (!voice_c2_check(file, len, &mode, &frames))
		return false;
	app_lock();
	// one that is playing makes way for the next; a recording, or the packing after it, doesn't
	bool ok = (V.state == VS_IDLE || V.state == VS_PLAY || V.state == VS_TEST) && !V.rec_want;
	if (ok) {
		memcpy(pend_file, file, len);
		V.pend_len = len;
		snprintf(V.pend_who, sizeof(V.pend_who), "%s", who ? who : "");
		V.test_want = false;
		V.play_pending = true;
	}
	app_unlock();
	return ok;
}

bool voice_play_last(void)
{
	static EXT_BSS uint8_t copy[REC_FILE_MAX];	// the UI's task only
	app_lock();
	uint32_t len = V.have_last ? V.last_len : 0;
	memcpy(copy, last_file, len);
	app_unlock();
	return len && voice_play(copy, len, "your own");
}

void voice_test(bool on)
{
	app_lock();
	V.test_want = on && V.state != VS_REC && V.state != VS_PACK && !V.rec_want;
	app_unlock();
}

void voice_ui_poll(void)
{
	app_lock();
	bool due = V.save_due;
	V.save_due = false;
	app_unlock();
	if (due)
		voice_save();
}

// ---- Sending ------------------------------------------------------------------------------------------------------
static uint32_t air_to(uint32_t bytes, void *ctx)
{
	app_lock();
	uint32_t ms = tl_link_least_air_ms(&LINK, (const char *)ctx, bytes + INBOX_HEAD_MAX);
	app_unlock();
	return ms;
}

// The last memo, as a file on the link to station to. False and why when it can't go
static bool send_last(const char *to, char *why, size_t n)
{
	char name[24];
	app_lock();
	uint32_t len = V.have_last ? V.last_len : 0;
	uint8_t *msg = len ? malloc(INBOX_HEAD_MAX + len) : NULL;
	uint32_t head = 0;
	if (msg != NULL) {
		snprintf(name, sizeof(name), "voice-%05u.c2", (unsigned)V.last_no);
		head = inbox_file_begin(name, msg);
		memcpy(msg + head, last_file, len);
		inbox_file_end(msg, len);
	}
	app_unlock();
	if (msg == NULL) {
		snprintf(why, n, "%s", len ? "Not enough memory" : "Nothing recorded yet");
		return false;
	}
	int id = 0, e = companion_send_file(to, msg, head + len, &id);
	free(msg);
	if (e == COMP_E_AIR) {	// a memo made for a faster station, or a link that has got slower since
		char call[TL_CALL_LEN];
		(void)companion_call(to, call);
		too_long(call, why, n);
		return false;
	}
	if (e != COMP_OK) {
		snprintf(why, n, "%s", companion_err(e));
		return false;
	}
	app_lock();
	V.send_id = id;
	(void)companion_call(to, V.last_to);
	if (strcmp(VOICE.to, V.last_to) != 0) {
		memcpy(VOICE.to, V.last_to, sizeof(VOICE.to));
		V.save_due = true;
	}
	app_unlock();
	return true;
}

bool voice_send_last(const char *to, char *why, size_t n)
{
	app_lock();
	bool packing = V.state == VS_REC || V.state == VS_PACK || V.rec_want;
	app_unlock();
	if (packing) {
		snprintf(why, n, "Something else is still going");
		return false;
	}
	return send_last(to, why, n);
}

// ---- The voice task's steps -----------------------------------------------------------------------------------------
// The microphone has just been turned on: nothing is known of what it sends yet
static void mic_fresh(void)
{
	memset(V.dg, 0, sizeof(V.dg));
	memset(V.down, 0, sizeof(V.down));
	app_lock();
	V.same_n = V.sec_n = 0;
	V.live = V.dead = false;
	V.clicks = 0;
	app_unlock();
}

// What came from the microphone, as it came: whether it is anything at all, and how many clicks a second are taken
// out of it. A converter that hasn't started sends one value over and over; one that is working never does, at
// the gains that count (VOICE_GAIN_LIVE)
static void mic_seen(const int16_t *pairs, int n)
{
	bool same = true;	// all of this lot, on both inputs
	for (int i = 1; i < n && same; i++)
		same = pairs[2 * i] == pairs[0] && pairs[2 * i + 1] == pairs[1];
	app_lock();
	if (same) {
		V.same_n += (uint32_t)n;
		if (!V.live && V.same_n >= DEAD_AFTER)
			V.dead = true;
	} else {
		V.same_n = 0;
		V.live = true;
		V.dead = false;
	}
	V.sec_n += (uint32_t)n;
	if (V.sec_n >= VOICE_HW_RATE) {
		uint32_t most = V.dg[0].taken > V.dg[1].taken ? V.dg[0].taken : V.dg[1].taken;
		V.clicks = (uint16_t)(most > 9999u ? 9999u : most);
		V.dg[0].taken = V.dg[1].taken = 0;
		V.sec_n = 0;
	}
	app_unlock();
}

// A converter that sends nothing is set up once more. False: it didn't start
static bool mic_again(void)
{
	hw_mic_stop();
	if (!hw_mic_start(VOICE.gain))
		return false;
	mic_fresh();
	app_lock();
	V.dead = true;	// nothing has come yet, and the screen goes on saying so until something does
	app_unlock();
	return true;
}

static void levels(int ch, const int16_t *p, int n)
{
	int32_t peak = 0;
	for (int i = 0; i < n; i++) {
		int32_t v = p[i];
		v = v < 0 ? -v : v;
		if (v > peak)
			peak = v;
	}
	// 60 dB below full scale to full scale as 0 to 100; it falls back slowly so the eye can follow it
	int lvl = peak > 32 ? (int)(100.0f + 20.0f * log10f((float)peak / 32768.0f) * (100.0f / 60.0f)) : 0;
	int was = V.level[ch] > 6 ? V.level[ch] - 6 : 0;
	if (lvl < was)
		lvl = was;
	V.level[ch] = (uint8_t)(lvl < 0 ? 0 : lvl > 100 ? 100 : lvl);
	if (peak >= 32700)
		V.clip = true;
}

static void rec_free(void)
{
	free(V.rec[0]);
	free(V.rec[1]);
	if (V.pcm != V.rec[0] && V.pcm != V.rec[1])
		free(V.pcm);
	V.rec[0] = V.rec[1] = V.pcm = NULL;
	if (V.c2 != NULL)
		codec2_destroy(V.c2);
	V.c2 = NULL;
}

static void rec_begin(void)
{
	V.rec[0] = malloc(V.rec_max * sizeof(int16_t));
	V.rec[1] = malloc(V.rec_max * sizeof(int16_t));
	if (V.rec[0] == NULL || V.rec[1] == NULL || !hw_mic_start(VOICE.gain)) {
		bool mem = V.rec[0] == NULL || V.rec[1] == NULL;
		rec_free();
		app_lock();
		V.rec_want = false;
		app_unlock();
		say(true, "%s", mem ? "Not enough memory to record" : "The microphone didn't start");
		return;
	}
	mic_fresh();
	V.again = false;
	V.level[0] = V.level[1] = 0;
	V.clip = false;
	V.frame = V.frames = 0;
	V.note[0] = 0;
	set_state(VS_REC);
}

static void pack_begin(void);

static void rec_step(void)
{
	int16_t half[160];
	bool failed = false;
	int got = hw_mic_read(io, 320, 40);
	if (got > 0) {
		uint32_t room = V.rec_max - V.rec_n, w = 0;
		mic_seen(io, got);
		for (int ch = 0; ch < 2; ch++) {
			int n = voice_deglitch(&V.dg[ch], io + ch, got, 2, clean);
			levels(ch, clean, n);
			w = (uint32_t)voice_down(&V.down[ch], clean, n, 1, half);
			if (w > room)
				w = room;
			memcpy(V.rec[ch] + V.rec_n, half, w * sizeof(int16_t));
		}
		app_lock();
		V.rec_n += w;
		app_unlock();
		// Nothing but one value since it was turned on: it is set up again, once, and the memo starts from there
		// (what a converter does as it comes on is at the start of a recording, where it is cut off)
		if (V.dead && !V.again && VOICE.gain >= VOICE_GAIN_LIVE) {
			failed = !mic_again();
			V.again = true;
			app_lock();
			V.rec_n = 0;
			app_unlock();
		}
	}
	app_lock();
	bool cancel = V.cancel, over = !V.rec_want || V.rec_n >= V.rec_max || failed;
	if (cancel || over)
		V.rec_want = V.cancel = false;
	app_unlock();
	if (!cancel && !over)
		return;
	bool live = V.live || VOICE.gain < VOICE_GAIN_LIVE;
	hw_mic_stop();
	if (failed) {
		rec_free();
		set_state(VS_IDLE);
		say(true, "The microphone didn't start");
	} else if (cancel) {
		rec_free();
		set_state(VS_IDLE);
		say(false, "Thrown away");
	} else if (V.rec_n < VOICE_MIN_MS * (VOICE_RATE / 1000u)) {
		rec_free();
		set_state(VS_IDLE);
		say(true, "Too short: hold it down while you talk");
	} else if (!live) {
		rec_free();
		set_state(VS_IDLE);
		say(true, "No sound from the microphone: try its test");
	} else {
		pack_begin();
	}
}

static void pack_begin(void)
{
	// The input with the microphone on it: the one named, or the louder of the two
	int ch = VOICE.input == VOICE_IN_2 ? 1 : 0;
	if (VOICE.input == VOICE_IN_AUTO)
		ch = voice_loudness(V.rec[1], (int)V.rec_n) > voice_loudness(V.rec[0], (int)V.rec_n) ? 1 : 0;
	free(V.rec[1 - ch]);
	V.rec[1 - ch] = NULL;
	V.pcm = V.rec[ch];
	V.pcm_n = (uint32_t)voice_condition(V.pcm, (int)V.rec_n);
	const char *fail = NULL;
	char line[sizeof(V.note)];
	if (V.pcm_n == 0) {
		fail = "Nothing heard: try the microphone test";
	} else if (V.raw) {
		set_state(VS_PACK);
		V.raw(V.pcm, V.pcm_n);
		rec_free();
		set_state(VS_IDLE);
		return;
	} else {
		V.mode = voice_pick_mode(VOICE.quality, V.pcm_n, companion_fits(V.to), air_to, V.to);
		if (V.mode < 0) {
			too_long(V.to, line, sizeof(line));
			fail = line;
		} else if ((V.c2 = codec2_create(voice_modes[V.mode].c2)) == NULL) {
			fail = "Not enough memory to pack it";
		}
	}
	if (fail != NULL) {
		rec_free();
		set_state(VS_IDLE);
		say(true, "%s", fail);
		return;
	}
	voice_c2_head(work_file, V.mode);
	app_lock();
	V.frames = (V.pcm_n + voice_modes[V.mode].samples - 1u) / voice_modes[V.mode].samples;
	V.frame = 0;
	V.state = VS_PACK;
	app_unlock();
	ui_dirty_from_task();
}

static void pack_step(void)
{
	const voice_mode_t *vm = &voice_modes[V.mode];
	short fr[FRAME_MAX];
	app_lock();
	bool cancel = V.cancel;
	V.cancel = false;
	app_unlock();
	if (cancel) {
		rec_free();
		set_state(VS_IDLE);
		say(false, "Thrown away");
		return;
	}
	for (int k = 0; k < 4 && V.frame < V.frames; k++) {
		frame_of(V.pcm, V.pcm_n, V.frame, vm->samples, fr);
		codec2_encode(V.c2, work_file + VOICE_HEAD + V.frame * vm->bytes, fr);
		app_lock();
		V.frame++;
		app_unlock();
	}
	if (V.frame < V.frames) {
		ui_dirty_from_task();
		return;
	}
	rec_free();
	char to[TL_CALL_LEN], why[sizeof(V.note)];
	app_lock();
	V.last_len = VOICE_HEAD + V.frames * vm->bytes;
	memcpy(last_file, work_file, V.last_len);
	V.last_ms = V.pcm_n / (VOICE_RATE / 1000u);
	V.last_mode = V.mode;
	V.last_no = VOICE.count++;
	V.have_last = true;
	V.send_id = 0;
	memcpy(V.last_to, V.to, sizeof(V.last_to));
	memcpy(to, V.to, sizeof(to));
	V.save_due = true;
	V.state = VS_IDLE;
	app_unlock();
	if (send_last(to, why, sizeof(why)))
		say(false, "%u.%u s to %s", (unsigned)(V.last_ms / 1000u), (unsigned)(V.last_ms % 1000u / 100u), to);
	else
		say(true, "%s", why);
}

static void play_end(void)
{
	if (V.spk)
		hw_spk_end();
	V.spk = false;
	free(V.pcm);
	V.pcm = NULL;
	if (V.c2 != NULL)
		codec2_destroy(V.c2);
	V.c2 = NULL;
	set_state(VS_IDLE);
}

static void play_begin(void)
{
	app_lock();
	V.play_len = V.pend_len;
	memcpy(play_file, pend_file, V.play_len);
	memcpy(V.play_who, V.pend_who, sizeof(V.play_who));
	V.play_pending = false;
	V.cancel = false;
	app_unlock();
	uint32_t frames;
	if (!voice_c2_check(play_file, V.play_len, &V.mode, &frames))
		return;
	const voice_mode_t *vm = &voice_modes[V.mode];
	V.pcm = malloc(frames * vm->samples * sizeof(int16_t));
	V.c2 = V.pcm ? codec2_create(vm->c2) : NULL;
	if (V.c2 == NULL) {
		free(V.pcm);
		V.pcm = NULL;
		say(true, "Not enough memory to play it");
		return;
	}
	memset(&V.up, 0, sizeof(V.up));
	app_lock();
	V.frames = frames;
	V.dec = V.dec_ms = V.fed = V.chunk_n = V.chunk_have = V.chunk_off = 0;
	V.spk = false;
	V.state = VS_PLAY;
	app_unlock();
	V.play_t0 = hw_ms();
	ui_dirty_from_task();
}

// Volume: 3 dB a step below full, in 1/1024
static const uint16_t vol_q10[VOICE_VOL_MAX + 1] = { 0, 46, 65, 91, 129, 182, 257, 363, 513, 725, 1024 };

static void play_step(void)
{
	const voice_mode_t *vm = &voice_modes[V.mode];
	app_lock();
	bool stop = V.cancel || V.play_pending || V.rec_want;	// a memo gives way to the next, and to the talk key
	V.cancel = false;
	app_unlock();
	if (stop) {
		play_end();
		return;
	}
	// A frame a step, so the speaker is looked after between any two; how fast the frames come is reckoned from the
	// clock, with whatever else this task and the others above it did in that time
	if (V.dec < V.frames) {
		codec2_decode(V.c2, (short *)V.pcm + V.dec * vm->samples, play_file + VOICE_HEAD + V.dec * vm->bytes);
		V.dec++;
		V.dec_ms = hw_ms() - V.play_t0;
	}
	bool all = V.dec == V.frames;
	if (!V.spk) {
		uint32_t frame_ms = vm->samples / (VOICE_RATE / 1000u);
		if (V.dec < voice_play_lead(V.frames, frame_ms, V.dec, V.dec_ms))
			return;
		if (!hw_spk_begin()) {
			play_end();
			say(true, "The speaker is busy");
			return;
		}
		V.spk = true;
	}
	// What is unpacked goes to the speaker as far as it takes it: without waiting while there is more to unpack
	uint32_t ready = V.dec * vm->samples, total = V.frames * vm->samples;
	for (;;) {
		if (V.chunk_have == 0) {
			if (V.fed >= ready)
				break;
			V.chunk_n = ready - V.fed > 160u ? 160u : ready - V.fed;
			V.chunk_have = (uint32_t)voice_up(&V.up, V.pcm + V.fed, (int)V.chunk_n, chunk);
			V.chunk_off = 0;
			uint32_t vol = vol_q10[VOICE.volume <= VOICE_VOL_MAX ? VOICE.volume : VOICE_VOL_MAX];
			for (uint32_t i = 0; i < V.chunk_have; i++)
				chunk[i] = (int16_t)((int32_t)chunk[i] * (int32_t)vol / 1024);
		}
		int took = hw_spk_write(chunk + V.chunk_off, (int)(V.chunk_have - V.chunk_off), all ? 60u : 0u);
		V.chunk_off += (uint32_t)(took > 0 ? took : 0);
		if (V.chunk_off < V.chunk_have)
			break;	// the speaker has all it can hold
		app_lock();
		V.fed += V.chunk_n;
		app_unlock();
		V.chunk_have = 0;
	}
	if (all && V.fed >= total && V.chunk_have == 0)
		play_end();
}

#define TEST_MAX_MS 120000u	// the microphone isn't left on by a test somebody walked away from

static void test_step(void)
{
	bool failed = false;
	int got = hw_mic_read(io, 320, 40);
	if (got > 0) {
		mic_seen(io, got);
		for (int ch = 0; ch < 2; ch++)
			levels(ch, clean, voice_deglitch(&V.dg[ch], io + ch, got, 2, clean));
		// one that sends nothing is set up again every second for as long as the test is open
		if (!V.live && V.same_n >= VOICE_HW_RATE && VOICE.gain >= VOICE_GAIN_LIVE)
			failed = !mic_again();
	}
	app_lock();
	bool on = V.test_want && !V.rec_want && !V.play_pending && !V.cancel && (int32_t)(V.test_ms - hw_ms()) > 0 && !failed;
	if (!on)
		V.test_want = V.cancel = false;
	app_unlock();
	if (on)
		return;
	hw_mic_stop();
	set_state(VS_IDLE);
	if (failed)
		say(true, "The microphone didn't start");
}

bool voice_step(void)
{
	switch (V.state) {
	case VS_REC:
		rec_step();
		return true;
	case VS_PACK:
		pack_step();
		return true;
	case VS_PLAY:
		play_step();
		return true;
	case VS_TEST:
		test_step();
		return true;
	default:
		break;
	}
	app_lock();
	bool rec = V.rec_want, play = V.play_pending, test = V.test_want;
	V.cancel = false;
	app_unlock();
	if (rec) {
		rec_begin();
	} else if (play) {
		play_begin();
	} else if (test) {
		if (hw_mic_start(VOICE.gain)) {
			mic_fresh();
			V.level[0] = V.level[1] = 0;
			V.clip = false;
			V.test_ms = hw_ms() + TEST_MAX_MS;
			set_state(VS_TEST);
		} else {
			app_lock();
			V.test_want = false;
			app_unlock();
			say(true, "The microphone didn't start");
		}
	} else {
		return false;
	}
	return true;
}

// ---- Memos that came ------------------------------------------------------------------------------------------------
// Kept in voice/ on the card, or in the radio's own flash without one, named by their number here, when they came
// (UTC) and who sent them: 00012_20261222-231405_ZL1ABC-7.c2. The number orders them whatever the clock says.
#define FRESH_MAX 16
static uint16_t fresh[FRESH_MAX];	// the numbers of those not played yet (0: none)
static uint32_t changes;

uint32_t voice_changes(void)
{
	app_lock();
	uint32_t n = changes;
	app_unlock();
	return n;
}

static void changed(void)
{
	app_lock();
	changes++;
	app_unlock();
}

static const char *voice_root(void) { return hw_sd_ok() ? hw_sd_root() : hw_flash_root(); }

static bool memo_path(const char *name, char *path, size_t max)
{
	size_t n = name ? strlen(name) : 0;
	if (n < 4 || n >= sizeof(((voice_memo_t *)0)->name) || strcasecmp(name + n - 3, ".c2") != 0)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = name[i];
		bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' ||
			  (c == '.' && i > 0);
		if (!ok)
			return false;
	}
	int w = snprintf(path, max, "%s/voice/%s", voice_root(), name);
	return w > 0 && (size_t)w < max;
}

// Days from 2000-01-01 to a date and back, in the calendar as it runs for these years
static void date_of(uint32_t days, int *y, int *m, int *d)
{
	uint32_t z = days + 730425u;	// days since 0000-03-01
	uint32_t era = z / 146097u, doe = z - era * 146097u;
	uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
	uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u), mp = (5u * doy + 2u) / 153u;
	*d = (int)(doy - (153u * mp + 2u) / 5u + 1u);
	*m = (int)(mp < 10u ? mp + 3u : mp - 9u);
	*y = (int)(yoe + era * 400u) + (*m <= 2 ? 1 : 0);
}

static uint32_t days_of(int y, int m, int d)
{
	y -= m <= 2 ? 1 : 0;
	uint32_t era = (uint32_t)y / 400u, yoe = (uint32_t)y - era * 400u;
	uint32_t doy = (153u * (uint32_t)(m > 2 ? m - 3 : m + 9) + 2u) / 5u + (uint32_t)d - 1u;
	uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
	return era * 146097u + doe - 730425u;
}

// A memo's name taken apart. False: not one of ours
static bool memo_parse(const char *name, unsigned *no, uint32_t *time, char from[TL_CALL_LEN])
{
	char stamp[20], call[16];
	int end = 0;
	if (sscanf(name, "%5u_%19[0-9a-z-]_%15[A-Z0-9-].c2%n", no, stamp, call, &end) != 3 || name[end] != 0 ||
	    strlen(call) >= TL_CALL_LEN)
		return false;
	int y, mo, d, h, mi, s;
	*time = 0;
	if (sscanf(stamp, "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6 && y >= 2000 && mo >= 1 && mo <= 12 && d >= 1 &&
	    d <= 31)
		*time = days_of(y, mo, d) * 86400u + (uint32_t)(h * 3600 + mi * 60 + s);
	snprintf(from, TL_CALL_LEN, "%s", call);
	return true;
}

static int memo_cmp(const void *a, const void *b)
{
	return strcmp(((const voice_memo_t *)b)->name, ((const voice_memo_t *)a)->name);	// the highest number first
}

int voice_list(voice_memo_t *out, int max)
{
	char path[200];
	if (max <= 0 || snprintf(path, sizeof(path), "%s/voice", voice_root()) >= (int)sizeof(path))
		return 0;
	DIR *dir = opendir(path);
	if (dir == NULL)
		return 0;
	int n = 0;
	struct dirent *e;
	while (n < max && (e = readdir(dir)) != NULL) {
		voice_memo_t *m = &out[n];
		unsigned no;
		uint8_t head[VOICE_HEAD];
		struct stat st;
		memset(m, 0, sizeof(*m));
		if (!memo_path(e->d_name, path, sizeof(path)) || !memo_parse(e->d_name, &no, &m->time, m->from) ||
		    stat(path, &st) != 0 || st.st_size <= (off_t)VOICE_HEAD || st.st_size > (off_t)VOICE_FILE_MAX)
			continue;
		FILE *f = fopen(path, "rb");
		bool ok = f != NULL && fread(head, 1, sizeof(head), f) == sizeof(head) && memcmp(head, magic, 3) == 0;
		if (f != NULL)
			fclose(f);
		int mode = -1;
		for (int k = 0; ok && k < VOICE_M_N; k++)
			if (voice_modes[k].c2 == head[5])
				mode = k;
		if (mode < 0)
			continue;
		snprintf(m->name, sizeof(m->name), "%s", e->d_name);
		m->mode = (uint8_t)mode;
		m->seconds10 = (uint16_t)(((uint32_t)st.st_size - VOICE_HEAD) * 10u / voice_modes[mode].bytes_s);
		app_lock();
		for (int k = 0; k < FRESH_MAX; k++)
			m->fresh = m->fresh || (fresh[k] != 0 && fresh[k] == no);
		app_unlock();
		n++;
	}
	closedir(dir);
	qsort(out, (size_t)n, sizeof(out[0]), memo_cmp);
	return n;
}

int voice_fresh(void)
{
	int n = 0;
	app_lock();
	for (int k = 0; k < FRESH_MAX; k++)
		n += fresh[k] != 0;
	app_unlock();
	return n;
}

static void fresh_set(unsigned no, bool on)
{
	app_lock();
	int slot = -1;
	for (int k = 0; k < FRESH_MAX; k++) {
		if (fresh[k] == no)
			fresh[k] = 0;
		if (fresh[k] == 0 && slot < 0)
			slot = k;
	}
	if (on && no != 0) {
		if (slot < 0) {	// more unplayed than are counted: the oldest count is given up
			memmove(&fresh[0], &fresh[1], sizeof(fresh[0]) * (FRESH_MAX - 1));
			slot = FRESH_MAX - 1;
		}
		fresh[slot] = (uint16_t)no;
	}
	app_unlock();
}

void voice_played(const char *name)
{
	unsigned no;
	uint32_t t;
	char from[TL_CALL_LEN];
	if (memo_parse(name, &no, &t, from))
		fresh_set(no, false);
	changed();
}

uint32_t voice_load(const char *name, uint8_t *buf, uint32_t max)
{
	char path[200];
	int mode;
	uint32_t frames;
	if (!memo_path(name, path, sizeof(path)))
		return 0;
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		return 0;
	uint32_t n = (uint32_t)fread(buf, 1, max, f);
	bool whole = feof(f) != 0 || fgetc(f) == EOF;
	fclose(f);
	return whole && voice_c2_check(buf, n, &mode, &frames) ? n : 0;
}

bool voice_delete(const char *name)
{
	char path[200];
	if (!memo_path(name, path, sizeof(path)) || remove(path) != 0)
		return false;
	voice_played(name);
	changed();
	return true;
}

int voice_delete_all(void)
{
	static EXT_BSS voice_memo_t all[VOICE_KEEP + 8];	// the UI's task only
	int gone = 0;
	for (int pass = 0; pass < 4; pass++) {
		int n = voice_list(all, VOICE_KEEP + 8);
		if (n == 0)
			break;
		for (int i = 0; i < n; i++)
			gone += voice_delete(all[i].name);
	}
	return gone;
}

bool voice_on_file(const char *src, const uint8_t *data, uint32_t len, inbox_note_fn note, void *ctx)
{
	static EXT_BSS voice_memo_t have[VOICE_KEEP + 8];	// the radio task only
	char name[INBOX_NAME + 1], path[200], line[INBOX_LINE + 1], from[TL_CALL_LEN];
	const uint8_t *body;
	uint32_t size, frames;
	int mode;
	if (!inbox_file_parse(data, len, name, &body, &size))
		return false;	// the inbox says what is wrong with it
	size_t nl = strlen(name);
	if (nl < 4 || strcasecmp(name + nl - 3, ".c2") != 0 || !voice_c2_check(body, size, &mode, &frames))
		return false;	// some other file, or speech this radio can't play: kept as any file is
	// who it is from, as a file's name may have it
	size_t fl = 0;
	for (const char *p = src; *p && fl < sizeof(from) - 1; p++)
		if ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')
			from[fl++] = *p;
	from[fl] = 0;
	if (fl == 0)
		snprintf(from, sizeof(from), "NOCALL");
	// its number: one more than the highest there; the oldest go when there are too many
	int n = voice_list(have, VOICE_KEEP + 8);
	unsigned no = 1, other;
	uint32_t t;
	char who[TL_CALL_LEN];
	if (n > 0 && memo_parse(have[0].name, &other, &t, who))
		no = other % 99999u + 1u;
	for (int i = n - 1; i >= VOICE_KEEP - 1; i--)
		(void)voice_delete(have[i].name);
	char stamp[20] = "nodate";
	uint32_t now = app_time();
	if (now) {
		int y, mo, d;
		uint32_t sod = now % 86400u;
		date_of(now / 86400u, &y, &mo, &d);
		snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02u%02u%02u", y, mo, d, (unsigned)(sod / 3600u),
			 (unsigned)(sod / 60u % 60u), (unsigned)(sod % 60u));
	}
	bool kept = false;
	snprintf(name, sizeof(name), "%05u_%s_%s.c2", no, stamp, from);
	if (snprintf(path, sizeof(path), "%s/voice", voice_root()) < (int)sizeof(path)) {
		mkdir(path, 0775);
		if (memo_path(name, path, sizeof(path))) {
			FILE *f = fopen(path, "wb");
			if (f != NULL) {
				kept = fwrite(body, 1, size, f) == size;
				kept = fclose(f) == 0 && kept;
				if (!kept)
					remove(path);	// a full card: no half memo left behind
			}
		}
	}
	// played now if that is set and nothing else is going; otherwise it waits in the list, marked as not played
	bool played = VOICE.autoplay && !voice_busy() && voice_play(body, size, from);
	if (kept && !played)
		fresh_set(no, true);
	changed();
	unsigned s10 = (unsigned)(frames * voice_modes[mode].samples / (VOICE_RATE / 10u));
	snprintf(line, sizeof(line), "Voice memo, %u.%u s%s", s10 / 10u, s10 % 10u,
		 kept ? (played ? "" : ": Home > Voice plays it") : (played ? ": not kept, nowhere to" : ": nowhere to keep it"));
	note(ctx, src, line);
	return true;
}
