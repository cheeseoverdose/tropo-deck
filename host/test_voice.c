// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Voice memos (main/voice.c) with the real codec, the real link and the real services under them: the filters, a
// recording made ready, memos as files, the choice of mode, the voice task's steps against a microphone and a
// speaker that stand in for the T-Deck's, memos sent to another radio and memos that come from one.
//
// With Codec2's own tools at hand the files are also checked against them: CODEC2_TOOLS=<folder of c2enc and c2dec>
// make test (they are not in this repository; without them that part is skipped and says so).
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app.h"
#include "companion.h"
#include "voice.h"

extern uint32_t sim_ms, sim_ms_step;
extern const char *sim_sd;
extern const int16_t *sim_mic;
extern int sim_mic_pairs;
extern bool sim_mic_fitted, sim_mic_fails;
extern uint8_t sim_mic_gain;
extern int sim_mic_starts, sim_mic_dead;
bool sim_mic_on(void);
extern int16_t sim_spk[];
extern int sim_spk_n, sim_spk_dry, sim_spk_begins;
extern bool sim_spk_busy;
bool sim_spk_on(void);
void ui_dirty_from_task(void) {}

static int checks, fails;
static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("  FAIL %s\n", what);
	}
}

// ---- Something to say ---------------------------------------------------------------------------------------------
// Speech-like sound: syllables of a buzz at a gliding pitch through three resonances, a hiss now and then, short
// gaps between them. Not speech, but it comes and goes as speech does, which is what the codec and the level
// measuring are tried on. rate: 8000 or 16000; peak: the loudest sample, about
static uint32_t rng = 12345;
static float frand(void)
{
	rng = rng * 1664525u + 1013904223u;
	return (float)(rng >> 8) / 16777216.0f;
}

static void speech(int16_t *out, int n, int rate, int peak, uint32_t seed)
{
	static float buf[16000 * 40];
	rng = seed;
	memset(buf, 0, sizeof(float) * (size_t)n);
	int at = 0;
	while (at < n) {
		int len = (int)((0.14f + 0.2f * frand()) * (float)rate), gap = (int)((0.03f + 0.09f * frand()) * (float)rate);
		bool hiss = frand() < 0.2f;
		float f0 = 95.0f + 70.0f * frand(), glide = (frand() - 0.5f) * 40.0f, amp = 0.5f + 0.5f * frand();
		float fm[3] = { 300.0f + 500.0f * frand(), 900.0f + 1400.0f * frand(), 2300.0f + 700.0f * frand() };
		float y1[3] = { 0 }, y2[3] = { 0 }, ph = 0;
		for (int i = 0; i < len && at + i < n; i++) {
			float t = (float)i / (float)len, env = sinf((float)M_PI * t);
			float x;
			if (hiss) {
				x = (frand() - 0.5f) * 0.6f;
			} else {
				ph += (f0 + glide * t) / (float)rate;
				ph -= floorf(ph);
				x = ph < 0.1f ? 1.0f : -0.11f;	// a narrow pulse: all the harmonics
			}
			float y = 0;
			for (int k = 0; k < 3; k++) {
				float r = 0.97f, c = 2.0f * r * cosf(2.0f * (float)M_PI * fm[k] / (float)rate);
				float v = x + c * y1[k] - r * r * y2[k];
				y2[k] = y1[k];
				y1[k] = v;
				y += v * (k == 0 ? 1.0f : k == 1 ? 0.6f : 0.3f);
			}
			buf[at + i] = (hiss ? x * 0.35f : y * 0.05f) * env * amp;
		}
		at += len + gap;
	}
	float top = 1e-6f;
	for (int i = 0; i < n; i++)
		top = fabsf(buf[i]) > top ? fabsf(buf[i]) : top;
	for (int i = 0; i < n; i++)
		out[i] = (int16_t)(buf[i] / top * (float)peak);
}

static void tone(int16_t *out, int n, int rate, float hz, float amp)
{
	for (int i = 0; i < n; i++)
		out[i] = (int16_t)lrintf(amp * sinf(2.0f * (float)M_PI * hz * (float)i / (float)rate));
}

static float rms(const int16_t *p, int n)
{
	double s = 0;
	for (int i = 0; i < n; i++)
		s += (double)p[i] * p[i];
	return n ? (float)sqrt(s / n) : 0;
}

static float db(float a, float b) { return 20.0f * log10f((a + 1e-9f) / (b + 1e-9f)); }

// How alike two sounds' loudness is from one 20 ms to the next, whatever their sample rates and however one lags
// the other (up to 200 ms): 1 for the same shape
static float alike(const int16_t *a, int na, int rate_a, const int16_t *b, int nb, int rate_b)
{
	static float ea[4000], eb[4000];
	int wa = rate_a / 50, wb = rate_b / 50, ca = na / wa, cb = nb / wb;
	if (ca > 4000)
		ca = 4000;
	if (cb > 4000)
		cb = 4000;
	for (int i = 0; i < ca; i++)
		ea[i] = rms(a + i * wa, wa);
	for (int i = 0; i < cb; i++)
		eb[i] = rms(b + i * wb, wb);
	float best = -1;
	for (int lag = -10; lag <= 10; lag++) {
		double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
		int m = 0;
		for (int i = 0; i < ca; i++) {
			int j = i + lag;
			if (j < 0 || j >= cb)
				continue;
			sa += ea[i];
			sb += eb[j];
			saa += (double)ea[i] * ea[i];
			sbb += (double)eb[j] * eb[j];
			sab += (double)ea[i] * eb[j];
			m++;
		}
		if (m < 10)
			continue;
		double va = saa - sa * sa / m, vb = sbb - sb * sb / m, cv = sab - sa * sb / m;
		float r = va > 0 && vb > 0 ? (float)(cv / sqrt(va * vb)) : 0;
		best = r > best ? r : best;
	}
	return best;
}

// ---- The other radio, and the wire between ---------------------------------------------------------------------------
typedef struct {
	tl_link_t L;
	unsigned files;
	uint32_t last_len;
	uint8_t last[TL_MAX_MSG];
} peer_t;
static peer_t other;
static tl_link_t *links[2];

static void peer_deliver(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
			 uint8_t level, int rssi)
{
	peer_t *p = ctx;
	(void)src; (void)dst; (void)level; (void)rssi;
	if (ptype != TL_PT_FILE)
		return;
	p->files++;
	p->last_len = len;
	memcpy(p->last, data, len);
}
static uint32_t rnd(void *ctx) { (void)ctx; return (uint32_t)rand(); }

static void peer_init(peer_t *p, const char *call, uint8_t top)
{
	memset(p, 0, sizeof(*p));
	tl_cfg_t c = { .top = top, .calling = TL_L_SHARED, .ctx = p, .deliver = peer_deliver, .rand32 = rnd };
	snprintf(c.mycall, sizeof(c.mycall), "%s", call);
	tl_link_init(&p->L, &c);
	tl_link_set_noise(&p->L, -126);
}

// One turn of the wire: whoever has something to send sends it, and the other hears all of it
static int wire_rssi = -90;
static void pump(void)
{
	for (int i = 0; i < 2; i++) {
		tl_tx_t *tx;
		if (!tl_link_poll(links[i], sim_ms, &tx))
			continue;
		uint32_t hdr_ms = tl_hdr_airtime_us(tx->calling) / 1000u + 1u;
		uint32_t air = hdr_ms + tx->nblk * (tl_airtime_us(tx->level, tx->blen, 0) / 1000u + 1u);
		uint8_t h[TL_HDR_LEN], b[255];
		tl_rxplan_t plan;
		memcpy(h, tx->hdr, TL_HDR_LEN);
		if (tl_link_rx_header(links[1 - i], h, NULL, wire_rssi, sim_ms + hdr_ms, &plan)) {
			for (unsigned k = 0; k < tx->nblk; k++) {
				memcpy(b, tx->blk[k], tx->blen);
				tl_link_rx_block(links[1 - i], b, NULL, wire_rssi, sim_ms + air);
			}
			tl_link_rx_end(links[1 - i], sim_ms + air);
		}
		sim_ms += air;
		tl_link_tx_done(links[i], sim_ms);
	}
	sim_ms += 5;
}

// The voice task and the wire, for ms
static void run_ms(uint32_t ms)
{
	uint32_t t0 = sim_ms;
	while (sim_ms - t0 < ms) {
		voice_step();
		voice_ui_poll();
		pump();
	}
}
// The voice task alone, while it has something to do (the wire stays still)
static void steps(int most)
{
	while (most-- > 0 && (voice_step() || voice_busy()))
		;
}
// The voice task until the clock is ms past t0. The microphone and the speaker move the clock: when the task has
// nothing left to do, nothing will move it any more, and this gives up instead of waiting for ever
static void until(uint32_t t0, uint32_t ms)
{
	for (int k = 0; k < 200000 && sim_ms - t0 < ms; k++)
		if (!voice_step() && !voice_busy())
			break;
}

// ---- The microphone ------------------------------------------------------------------------------------------------
#define MIC_MAX (16000 * 40)
static int16_t mic[2 * MIC_MAX], said[MIC_MAX], pcm8[8000 * 70], back[8000 * 70];

// What the microphone hears: quiet seconds of room noise, then said (16 kHz) on input ch, the other input with only
// its own faint noise; a click where the key goes down
static void mic_hears(const int16_t *what, int n, int ch, int lead, int noise)
{
	memset(mic, 0, sizeof(mic));
	rng = 99;
	for (int i = 0; i < lead + n + 16000 && i < MIC_MAX; i++) {
		mic[2 * i] = (int16_t)((frand() - 0.5f) * 2.0f * (float)noise) + 40;	// with the converter's offset
		mic[2 * i + 1] = (int16_t)((frand() - 0.5f) * 2.0f * (float)noise) - 25;
	}
	for (int i = 0; i < 160; i++)
		mic[2 * i + ch] = (int16_t)(mic[2 * i + ch] + (i % 16 < 8 ? 9000 : -9000));
	for (int i = 0; i < n && lead + i < MIC_MAX; i++)
		mic[2 * (lead + i) + ch] = (int16_t)(mic[2 * (lead + i) + ch] + what[i]);
	sim_mic = mic;
	sim_mic_pairs = lead + n + 16000 < MIC_MAX ? lead + n + 16000 : MIC_MAX;
}

// Clicks on the microphone's line, as real T-Decks are reported to have: about three samples in a thousand, in ones,
// twos and threes, each either a bit of the sample misread (4096 and up) or a value thousands away. p: n samples,
// every step-th. Returns how many samples were hit; hit[i] says which (when it isn't NULL)
static int clicks_on(int16_t *p, int n, int step, uint32_t seed, uint8_t *hit)
{
	int count = 0;
	uint32_t keep = rng;
	rng = seed;
	if (hit)
		memset(hit, 0, (size_t)n);
	for (int i = 16; i < n - 16; i++) {
		if (frand() >= 0.002f)
			continue;
		int len = 1 + (frand() < 0.4f) + (frand() < 0.1f);
		for (int k = 0; k < len; k++, count++) {
			int16_t *v = &p[(i + k) * step];
			if (frand() < 0.5f)
				*v = (int16_t)(*v ^ (1 << (12 + (int)(frand() * 4.0f))));
			else
				*v = (int16_t)((frand() < 0.5f ? 1.0f : -1.0f) * (8000.0f + 20000.0f * frand()));
			if (hit)
				hit[i + k] = 1;
		}
		i += len + 8;
	}
	rng = keep;
	return count;
}

// Talks for ms (the key held) and lets go. talk_level: the highest level the screen was shown meanwhile;
// talk_clicks: the most clicks a second it was told of
static int talk_level, talk_clicks;
static void talk(const char *to, uint32_t ms, bool *started)
{
	char why[64] = "";
	voice_status_t st;
	talk_level = talk_clicks = 0;
	*started = voice_rec_start(to, why, sizeof(why));
	if (!*started)
		return;
	uint32_t t0 = sim_ms;
	while (sim_ms - t0 < ms && voice_busy()) {	// the microphone moves the clock; with it off there is nothing to wait for
		voice_step();
		voice_status(&st);
		talk_level = st.level[0] > talk_level ? st.level[0] : talk_level;
		talk_level = st.level[1] > talk_level ? st.level[1] : talk_level;
		talk_clicks = st.clicks > talk_clicks ? st.clicks : talk_clicks;
	}
	voice_rec_stop();
}

static int count_in(const char *folder)
{
	char path[300];
	snprintf(path, sizeof(path), "%s/%s", sim_sd, folder);
	DIR *d = opendir(path);
	int n = 0;
	struct dirent *e;
	while (d && (e = readdir(d)) != NULL)
		n += e->d_name[0] != '.';
	if (d)
		closedir(d);
	return n;
}

// A file message as another radio's computer would send it
static uint32_t file_msg(uint8_t *msg, const char *name, const uint8_t *content, uint32_t len)
{
	uint32_t h = inbox_file_begin(name, msg);
	memcpy(msg + h, content, len);
	inbox_file_end(msg, len);
	return h + len;
}

static bool last_note_has(const char *text)
{
	return msg_count() > 0 && strstr(msg_at(0)->text, text) != NULL;
}

// Codec2's own tools, if they are at hand
static bool tools(char *enc, char *dec, size_t n)
{
	const char *dir = getenv("CODEC2_TOOLS");
	if (!dir || !dir[0])
		return false;
	snprintf(enc, n, "%s/c2enc", dir);
	snprintf(dec, n, "%s/c2dec", dir);
	return access(enc, X_OK) == 0 && access(dec, X_OK) == 0;
}

// A link that carries so many bytes a second (ctx)
static uint32_t air(uint32_t bytes, void *ctx) { return bytes * 1000u / *(uint32_t *)ctx; }

int main(void)
{
	char root[] = "/tmp/tropo-voice-XXXXXX", path[400], why[64];
	static uint8_t file[VOICE_FILE_MAX + 64], file2[VOICE_FILE_MAX + 64], msg[VOICE_FILE_MAX + 200];
	static int16_t a16[16000 * 4], b8[8000 * 4 + 64], c16[16000 * 4 + 64];
	int mode;
	uint32_t frames;
	check(mkdtemp(root) != NULL, "a folder for the card");
	sim_sd = root;
	settings_load();
	S.radio_on = true;
	S.calling = TL_L_SHARED;
	S.top = TL_L_FSK15K;
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	S.ssid = 7;
	S.beep_msg = false;
	radio_start();
	aprs_start();
	voice_start();
	peer_init(&other, "ZL2BBB-7", TL_L_FSK15K);
	links[0] = &LINK;
	links[1] = &other.L;

	// ---- Settings ------------------------------------------------------------------------------------------------
	check(VOICE.quality == VOICE_Q_AUTO && VOICE.volume == 8 && VOICE.gain == 10 && VOICE.input == VOICE_IN_AUTO &&
	      VOICE.autoplay && VOICE.to[0] == 0, "the settings a new radio starts with");
	check(voice_gain_db10(0) == 0 && voice_gain_db10(8) == 240 && voice_gain_db10(10) == 300 && voice_gain_db10(11) == 330 &&
	      voice_gain_db10(12) == 345 && voice_gain_db10(14) == 375 && voice_gain_db10(99) == 375, "the amplifier's steps in dB");
	VOICE.volume = 3;
	VOICE.quality = VOICE_Q_700C;
	snprintf(VOICE.to, sizeof(VOICE.to), "ZL2BBB-7");
	voice_save();
	memset(&VOICE, 0, sizeof(VOICE));
	voice_start();
	check(VOICE.volume == 3 && VOICE.quality == VOICE_Q_700C && strcmp(VOICE.to, "ZL2BBB-7") == 0,
	      "settings come back as saved");
	VOICE.volume = 77;
	voice_save();
	voice_start();
	check(VOICE.volume == 8 && VOICE.quality == VOICE_Q_AUTO, "settings that make no sense are not taken");
	voice_save();

	// ---- Clicks on the microphone's line ---------------------------------------------------------------------------
	{
		static int16_t in[16000 * 8], hurt[16000 * 8], out[16000 * 8], out2[16000 * 8], two[2 * 4000];
		static uint8_t hit[16000 * 8];
		const int n = 16000 * 8;
		voice_dg_t dg;
		// speech as a quiet microphone gives it, and as a loud one does
		speech(in, n, 16000, 3000, 71);
		memset(&dg, 0, sizeof(dg));
		int w = voice_deglitch(&dg, in, n, 1, out);
		check(w == n - 6 && memcmp(out, in + 3, sizeof(int16_t) * (size_t)w) == 0 && dg.taken == 0,
		      "speech goes through the click remover as it came, three samples later");
		speech(in, n, 16000, 30000, 72);
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, in, n, 1, out);
		int changed = 0;
		for (int i = 0; i < w; i++)
			changed += out[i] != in[i + 3];
		check(w == n - 6 && changed <= n / 2000, "... and loud speech too, but for a sample in thousands");
		// in lots of any size it is the same stream
		speech(in, n, 16000, 3000, 71);
		int hits = clicks_on(in, n, 1, 5, NULL);
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, in, n, 1, out);
		uint32_t taken = dg.taken;
		memset(&dg, 0, sizeof(dg));
		int w2 = 0, at = 0;
		static const int lots[] = { 1, 7, 320, 3, 2, 319, 1000, 5, 6, 13 };
		for (int k = 0; at < n; k++) {
			int lot = lots[k % 10] < n - at ? lots[k % 10] : n - at;
			w2 += voice_deglitch(&dg, in + at, lot, 1, out2 + w2);
			at += lot;
		}
		check(w2 == w && memcmp(out, out2, sizeof(int16_t) * (size_t)w) == 0 && dg.taken == taken,
		      "given in lots of any size, the same comes out");
		// clicks: three samples in a thousand
		speech(in, n, 16000, 3000, 71);
		memcpy(hurt, in, sizeof(in));
		hits = clicks_on(hurt, n, 1, 5, hit);
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, hurt, n, 1, out);
		int left = 0, harmed = 0;
		double e0 = 0, e1 = 0;
		for (int i = 0; i < w; i++) {
			double d0 = (double)hurt[i + 3] - in[i + 3], d1 = (double)out[i] - in[i + 3];
			e0 += d0 * d0;
			e1 += d1 * d1;
			if (hit[i + 3] && abs(out[i] - in[i + 3]) > 600)
				left++;
			if (!hit[i + 3] && out[i] != in[i + 3])
				harmed++;
		}
		check(hits > n * 2 / 1000 && hits < n * 4 / 1000, "(the clicks the test makes: about three samples in a thousand)");
		check(left * 100 <= hits && harmed == 0,
		      "clicks on a quiet microphone's speech: 99 in 100 are taken out, and no other sample is touched");
		check(10.0 * log10(e0 / (e1 + 1e-9)) > 30.0, "... what they did to the sound is 30 dB less");
		check((int)dg.taken > hits * 97 / 100 && (int)dg.taken < hits * 103 / 100, "... and they are counted");
		// on louder speech the ones that still matter go, and most of the rest
		speech(in, n, 16000, 12000, 73);
		memcpy(hurt, in, sizeof(in));
		hits = clicks_on(hurt, n, 1, 6, hit);
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, hurt, n, 1, out);
		e0 = e1 = 0;
		for (int i = 0; i < w; i++) {
			double d0 = (double)hurt[i + 3] - in[i + 3], d1 = (double)out[i] - in[i + 3];
			e0 += d0 * d0;
			e1 += d1 * d1;
		}
		check(10.0 * log10(e0 / (e1 + 1e-9)) > 12.0, "on loud speech they do 12 dB less harm than they did");
		// hiss that starts at once at its full level, 25 ms of it and 25 ms of nothing, over and over: where a sound
		// starts, only how much the seven samples differ among themselves says it is sound
		rng = 7;
		for (int i = 0; i < n; i++)
			in[i] = i % 800 < 400 ? (int16_t)((frand() - 0.5f) * 2.0f * 12000.0f) : 0;
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, in, n, 1, out);
		changed = 0;
		for (int i = 0; i < w; i++)
			changed += out[i] != in[i + 3];
		snprintf(path, sizeof(path), "sounds that start at once at their full level: %d samples of %d changed, under 2 in a thousand",
			 changed, w);
		check(changed * 500 < w, path);
		// clicks on a microphone with a hiss of its own: how far the samples just before stood out must not hide them
		rng = 11;
		for (int i = 0; i < n; i++)
			in[i] = (int16_t)(1500.0f * sinf(6.28318f * 180.0f * (float)i / 16000.0f) * sinf(3.14159f * (float)(i % 4000) / 4000.0f) +
					  (frand() - 0.5f) * 2.0f * 450.0f);
		memcpy(hurt, in, sizeof(in));
		hits = clicks_on(hurt, n, 1, 5, hit);
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, hurt, n, 1, out);
		left = 0;
		for (int i = 0; i < w; i++)
			left += hit[i + 3] && abs(out[i] - in[i + 3]) > 1500;
		snprintf(path, sizeof(path), "clicks on a microphone that hisses: %d of %d left, under 3 in a hundred", left, hits);
		check(hits > 200 && left * 100 < hits * 3, path);
		// what isn't a click stays: tones up to 4 kHz at any level, a sound that starts at once, a small step out
		bool same = true;
		static const float hz[] = { 300, 1000, 2500, 3400, 3950 };
		for (int k = 0; k < 5; k++)
			for (int amp = 1000; amp <= 32000; amp *= 2) {
				tone(in, 8000, 16000, hz[k], (float)amp);
				memset(&dg, 0, sizeof(dg));
				w = voice_deglitch(&dg, in, 8000, 1, out);
				same = same && memcmp(out + 320, in + 323, sizeof(int16_t) * (size_t)(w - 320)) == 0;
			}
		check(same, "a steady tone below 4 kHz is never taken for clicks, however loud");
		memset(in, 0, sizeof(int16_t) * 4000);
		for (int i = 1000; i < 1160; i++)
			in[i] = i % 16 < 8 ? 9000 : -9000;	// a key's click: it lasts
		for (int i = 2000; i < 2004; i++)
			in[i] = 20000;				// four samples are a sound
		in[3000] = VOICE_CLICK_MIN;			// one sample, standing out by no more than the least
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, in, 4000, 1, out);
		check(memcmp(out, in + 3, sizeof(int16_t) * (size_t)w) == 0 && dg.taken == 0,
		      "what lasts four samples or more, and what stands out by little, is sound and stays");
		in[3000] = VOICE_CLICK_MIN + 1;
		in[3100] = -20000;
		in[3101] = 17000;
		in[3102] = -32768;
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, in, 4000, 1, out);
		check(out[2997] == 0 && out[3097] == 0 && out[3098] == 0 && out[3099] == 0 && dg.taken == 4 &&
		      memcmp(out, in + 3, sizeof(int16_t) * 2990) == 0,
		      "one sample further out than that, and three in a row, are clicks and go");
		// one input of the microphone's pairs
		speech(in, 4000, 16000, 3000, 74);
		for (int i = 0; i < 4000; i++) {
			two[2 * i] = 123;
			two[2 * i + 1] = in[i];
		}
		two[2 * 2000 + 1] = 30000;
		memset(&dg, 0, sizeof(dg));
		w = voice_deglitch(&dg, two + 1, 4000, 2, out);
		check(w == 3994 && dg.taken == 1 && abs(out[1997] - in[2000]) < 600 && memcmp(out, in + 3, sizeof(int16_t) * 1990) == 0,
		      "it takes one input out of the microphone's pairs");
	}

	// ---- 16 kHz to 8 kHz and back --------------------------------------------------------------------------------
	voice_rs_t rs;
	memset(&rs, 0, sizeof(rs));
	tone(a16, 16000, 16000, 1000, 10000);
	int n8 = voice_down(&rs, a16, 16000, 1, b8);
	check(n8 == 8000, "two samples in, one out");
	check(fabsf(db(rms(b8 + 200, 7000), 10000.0f / 1.41421f)) < 0.1f, "a 1 kHz tone comes down at its own level");
	memset(&rs, 0, sizeof(rs));
	tone(a16, 16000, 16000, 3300, 10000);
	voice_down(&rs, a16, 16000, 1, b8);
	check(fabsf(db(rms(b8 + 200, 7000), 10000.0f / 1.41421f)) < 0.2f, "... and so does one at 3.3 kHz");
	memset(&rs, 0, sizeof(rs));
	tone(a16, 16000, 16000, 5000, 10000);
	voice_down(&rs, a16, 16000, 1, b8);
	check(db(rms(b8 + 200, 7000), 10000.0f / 1.41421f) < -55.0f,
	      "5 kHz, which 8 kHz can't hold, is taken out first");
	memset(&rs, 0, sizeof(rs));
	tone(a16, 16000, 16000, 7000, 10000);
	voice_down(&rs, a16, 16000, 1, b8);
	check(db(rms(b8 + 200, 7000), 10000.0f / 1.41421f) < -55.0f, "... and 7 kHz");
	for (int i = 0; i < 2000; i++)
		a16[i] = i % 40 < 20 ? 32767 : -32768;
	memset(&rs, 0, sizeof(rs));
	voice_down(&rs, a16, 2000, 1, b8);
	// an output sample sits 22 inputs behind the newest one it was made from: in the middle of a half wave it has
	// that half wave's sign, and is at the top
	bool wrapped = false;
	int tops = 0;
	for (int i = 30; i < 990; i++) {
		int mid = 2 * i - 22;
		if (a16[mid - 7] != a16[mid + 7])
			continue;
		wrapped = wrapped || (a16[mid] > 0) != (b8[i] > 0);
		tops += abs(b8[i]) > 30000;
	}
	check(!wrapped && tops > 100, "the loudest square wave is clipped, not wrapped round");
	// in pieces as in one go, and every second sample of a pair
	speech(a16, 16000, 16000, 12000, 7);
	memset(&rs, 0, sizeof(rs));
	voice_down(&rs, a16, 16000, 1, b8);
	static int16_t piece[8000 + 64], pairs[32000];
	memset(&rs, 0, sizeof(rs));
	int got = 0;
	for (int at = 0; at < 16000;) {
		int k = 16000 - at < 37 ? 16000 - at : 37;
		got += voice_down(&rs, a16 + at, k, 1, piece + got);
		at += k;
	}
	check(got == 8000 && memcmp(piece, b8, 8000 * sizeof(int16_t)) == 0,
	      "in pieces of any size it is the same as in one go");
	for (int i = 0; i < 16000; i++) {
		pairs[2 * i] = -77;
		pairs[2 * i + 1] = a16[i];
	}
	memset(&rs, 0, sizeof(rs));
	got = voice_down(&rs, pairs + 1, 16000, 2, piece);
	check(got == 8000 && memcmp(piece, b8, 8000 * sizeof(int16_t)) == 0, "one input out of the microphone's pairs");
	// up
	memset(&rs, 0, sizeof(rs));
	tone(b8, 8000, 8000, 1000, 10000);
	int n16 = voice_up(&rs, b8, 8000, c16);
	check(n16 == 16000, "one sample in, two out");
	check(fabsf(db(rms(c16 + 400, 15000), 10000.0f / 1.41421f)) < 0.1f, "a 1 kHz tone goes up at its own level");
	// what is new above 4 kHz after going up is the tone's image at 7 kHz: it has to be gone
	{
		double re = 0, im = 0;
		for (int i = 400; i < 15400; i++) {
			re += c16[i] * cos(2.0 * M_PI * 7000.0 * i / 16000.0);
			im += c16[i] * sin(2.0 * M_PI * 7000.0 * i / 16000.0);
		}
		float image = (float)(2.0 * sqrt(re * re + im * im) / 15000.0);
		check(db(image, 10000.0f) < -55.0f, "... without its mirror image at 7 kHz");
	}
	memset(&rs, 0, sizeof(rs));
	for (int i = 0; i < 4000; i++)
		b8[i] = 1000;
	voice_up(&rs, b8, 4000, c16);
	check(abs(c16[3000] - 1000) <= 2 && abs(c16[3001] - 1000) <= 2, "a steady level stays what it is, both ways");
	speech(b8, 8000, 8000, 12000, 8);
	memset(&rs, 0, sizeof(rs));
	voice_up(&rs, b8, 8000, c16);
	static int16_t up2[16000 + 64];
	memset(&rs, 0, sizeof(rs));
	got = 0;
	for (int at = 0; at < 8000;) {
		int k = 8000 - at < 53 ? 8000 - at : 53;
		got += voice_up(&rs, b8 + at, k, up2 + got);
		at += k;
	}
	check(got == 16000 && memcmp(up2, c16, 16000 * sizeof(int16_t)) == 0, "up in pieces is the same as in one go");
	check(alike(b8, 8000, 8000, c16, 16000, 16000) > 0.99f, "speech up is the same speech");

	// ---- A recording made ready ----------------------------------------------------------------------------------
	static int16_t rec[8000 * 31];
	int n;
	memset(rec, 0, sizeof(rec));
	check(voice_condition(rec, 8000 * 5) == 0, "silence: nothing was heard");
	rng = 5;
	for (int i = 0; i < 8000 * 5; i++)
		rec[i] = (int16_t)((frand() - 0.5f) * 300.0f);
	check(voice_condition(rec, 8000 * 5) == 0, "the room's steady noise alone: nothing was heard");
	check(voice_condition(rec, 1000) == 0, "too short to be anything");
	// two seconds of talking in five, quiet, on an offset, with the key's click at each end
	speech(said, 16000, 8000, 900, 21);
	rng = 6;
	for (int i = 0; i < 8000 * 5; i++)
		rec[i] = (int16_t)((frand() - 0.5f) * 30.0f + 300.0f);
	for (int i = 0; i < 16000; i++)
		rec[12000 + i] = (int16_t)(rec[12000 + i] + said[i]);
	for (int i = 0; i < 300; i++) {
		rec[i] = (int16_t)(rec[i] + (i % 8 < 4 ? 12000 : -12000));
		rec[8000 * 5 - 1 - i] = (int16_t)(rec[8000 * 5 - 1 - i] + (i % 8 < 4 ? 12000 : -12000));
	}
	n = voice_condition(rec, 8000 * 5);
	check(n > 16000 && n < 16000 + 960 + 1600 + 800,
	      "the quiet before and after is cut off, with a little kept at each end");
	double mean = 0;
	int peak = 0;
	for (int i = 0; i < n; i++) {
		mean += rec[i];
		peak = abs(rec[i]) > peak ? abs(rec[i]) : peak;
	}
	check(fabs(mean / n) < 20.0, "the converter's offset is gone");
	check(peak <= 29000 && peak > 8000, "the level is set: loud, and inside the top");
	check(voice_loudness(rec, n) > 3000 && voice_loudness(rec, n) < 7000,
	      "... with its loud parts where speech for a codec belongs");
	check(alike(said, 16000, 8000, rec, n, 8000) > 0.95f, "what is left is what was said");
	check(abs(rec[0]) < 200 && abs(rec[n - 1]) < 200, "it starts and ends without a click");
	// loud to begin with, and far too quiet
	speech(rec + 4000, 24000, 8000, 30000, 22);
	n = voice_condition(rec, 8000 * 4);
	peak = 0;
	for (int i = 0; i < n; i++)
		peak = abs(rec[i]) > peak ? abs(rec[i]) : peak;
	check(n > 20000 && peak <= 29000, "a loud recording stays inside the top");
	// speech with a few bangs far above it (a knock on the case): the level is set by the speech, and the bangs
	// are held at the top
	memset(rec, 0, sizeof(rec));
	speech(rec + 4000, 24000, 8000, 3000, 25);
	for (int i = 8000; i < 24000; i += 4000)
		rec[i] = rec[i + 1] = 32000;
	n = voice_condition(rec, 8000 * 4);
	peak = 0;
	int at_top = 0;
	for (int i = 0; i < n; i++) {
		peak = abs(rec[i]) > peak ? abs(rec[i]) : peak;
		at_top += abs(rec[i]) >= 28999;
	}
	check(n > 20000 && peak == 29000 && at_top >= 3 && at_top < 40,
	      "a bang far above the speech is held at the top, and only the bang");
	check(voice_loudness(rec, n) > 3500 && voice_loudness(rec, n) < 6000,
	      "... and the speech is as loud as it would be without it");
	memset(rec, 0, sizeof(rec));
	speech(rec + 4000, 24000, 8000, 150, 23);
	n = voice_condition(rec, 8000 * 4);
	check(n > 20000 && voice_loudness(rec, n) > 3000,
	      "a very quiet one (the amplifier at 0 dB) is brought up to the same");
	memset(rec, 0, sizeof(rec));
	speech(rec + 4000, 24000, 8000, 12, 23);
	check(voice_condition(rec, 8000 * 4) == 0, "... but a few counts of something are not taken for speech");
	// the two inputs
	static int16_t in1[8000 * 3], in2[8000 * 3];
	speech(in1, 24000, 8000, 5000, 24);
	rng = 8;
	for (int i = 0; i < 24000; i++)
		in2[i] = (int16_t)((frand() - 0.5f) * 60.0f);
	check(voice_loudness(in1, 24000) > 5 * voice_loudness(in2, 24000),
	      "the input with the microphone on it is the louder");

	// ---- A memo as a file ----------------------------------------------------------------------------------------
	check(voice_modes[VOICE_M_3200].c2 == 0 && voice_modes[VOICE_M_1300].c2 == 4 && voice_modes[VOICE_M_700C].c2 == 8,
	      "Codec2's own numbers for the three modes");
	check(voice_file_bytes(VOICE_M_3200, 8000) == 7 + 400 && voice_file_bytes(VOICE_M_1300, 8000) == 7 + 175 &&
	      voice_file_bytes(VOICE_M_700C, 8000) == 7 + 100, "a second is 400, 175 or 100 bytes");
	check(voice_file_bytes(VOICE_M_1300, 8001) == 7 + 182 && voice_file_bytes(VOICE_M_1300, 1) == 14,
	      "a part of a frame is a frame");
	speech(pcm8, 8000 * 6, 8000, 20000, 31);
	static const float need[VOICE_M_N] = { 0.9f, 0.85f, 0.8f };
	char enc[300], dec[300];
	bool have_tools = tools(enc, dec, sizeof(enc));
	for (int m = 0; m < VOICE_M_N; m++) {
		char what[120];
		const voice_mode_t *vm = &voice_modes[m];
		uint32_t len = voice_encode(m, pcm8, 8000 * 6, file, sizeof(file));
		snprintf(what, sizeof(what), "%s: six seconds are %u bytes", vm->name, 7u + 6u * vm->bytes_s);
		check(len == 7u + 6u * vm->bytes_s, what);
		check(file[0] == 0xC0 && file[1] == 0xDE && file[2] == 0xC2 && file[5] == vm->c2 && file[6] == 0,
		      "... with Codec2's header");
		check(voice_c2_check(file, len, &mode, &frames) && mode == m && frames * vm->samples == 8000u * 6u,
		      "... which reads back");
		uint32_t back_n = voice_decode(file, len, back, 8000 * 70);
		check(back_n == 8000u * 6u, "... and unpacks to six seconds");
		float like = alike(pcm8, 8000 * 6, 8000, back, (int)back_n, 8000);
		snprintf(what, sizeof(what), "%s: what comes out is shaped like what went in (%.2f)", vm->name, (double)like);
		check(like > need[m], what);
		check(fabsf(db(rms(back, (int)back_n), rms(pcm8, 8000 * 6))) < 6.0f, "... and about as loud");
		check(voice_encode(m, pcm8, 8000 * 6, file2, len - 1) == 0, "a buffer too small is not written to");
		if (!have_tools)
			continue;
		// Codec2's own tools: they unpack this radio's memo to what this radio does, and pack to what it does
		char in[300], out[300], cmd[1300];
		snprintf(in, sizeof(in), "%s/t.raw", root);
		FILE *f = fopen(in, "wb");
		if (f != NULL) {
			fwrite(pcm8, 2, 8000 * 6, f);
			fclose(f);
		}
		snprintf(out, sizeof(out), "%s/t.c2", root);
		snprintf(cmd, sizeof(cmd), "%s %s %s %s 2>/dev/null", enc, vm->name, in, out);
		bool ran = system(cmd) == 0;
		f = fopen(out, "rb");
		uint32_t rl = f ? (uint32_t)fread(file2, 1, sizeof(file2), f) : 0;
		if (f)
			fclose(f);
		int same = 0;
		for (uint32_t i = 7; i < len && i < rl; i++)
			same += file[i] == file2[i];
		snprintf(what, sizeof(what), "%s: c2enc makes the same file (%d of %u bytes alike)", vm->name, same, (unsigned)(len - 7));
		check(ran && rl == len && memcmp(file, file2, 3) == 0 && file2[5] == vm->c2 && same * 100 >= (int)(len - 7) * 98, what);
		check(voice_c2_check(file2, rl, &mode, &frames) && mode == m,
		      "... and its file is one this radio plays");
		f = fopen(out, "wb");
		if (f != NULL) {
			fwrite(file, 1, len, f);
			fclose(f);
		}
		snprintf(cmd, sizeof(cmd), "%s %s %s %s/t.out 2>/dev/null", dec, vm->name, out, root);
		ran = system(cmd) == 0;
		snprintf(in, sizeof(in), "%s/t.out", root);
		f = fopen(in, "rb");
		static int16_t theirs[8000 * 7];
		uint32_t tn = f ? (uint32_t)fread(theirs, 2, 8000 * 7, f) : 0;
		if (f)
			fclose(f);
		// Codec2 gives the hiss in speech phases from one run of random numbers for the whole program, so two
		// programs make the same sound from a file but not the same samples: what is compared is its shape and level
		float same_shape = tn ? alike(theirs, (int)tn, 8000, back, (int)back_n, 8000) : 0;
		snprintf(what, sizeof(what), "%s: c2dec plays this radio's file as this radio does (shape %.3f, level %+.2f dB)", vm->name,
			 (double)same_shape, (double)db(rms(theirs, (int)tn), rms(back, (int)back_n)));
		check(ran && tn == back_n && same_shape > 0.98f && fabsf(db(rms(theirs, (int)tn), rms(back, (int)back_n))) < 0.5f, what);
	}
	if (!have_tools)
		printf("  not run: the files against Codec2's own c2enc and c2dec (CODEC2_TOOLS names their folder)\n");
	// a memo that ends inside a frame: the frame is filled out with silence, whatever was in memory
	for (int m = 0; m < VOICE_M_N; m++) {
		static int16_t padded[8000 * 2 + 320];
		memset(padded, 0, sizeof(padded));
		memcpy(padded, pcm8, sizeof(int16_t) * (8000 + 77));
		uint32_t la = voice_encode(m, pcm8, 8000 + 77, file, sizeof(file));
		uint32_t lb = voice_encode(m, padded, 8000 + voice_modes[m].samples, file2, sizeof(file2));
		check(la == voice_file_bytes(m, 8000 + 77) && la == lb && memcmp(file, file2, la) == 0,
		      "a memo that ends inside a frame is the same as one filled out with silence");
	}
	// what isn't a memo this radio plays
	uint32_t len = voice_encode(VOICE_M_1300, pcm8, 8000 * 2, file, sizeof(file));
	check(voice_c2_check(file, len, &mode, &frames), "a memo");
	file[3] = 1;
	file[4] = 2;
	check(voice_c2_check(file, len, &mode, &frames),
	      "... from another version of Codec2, as its own tools take it");
	check(!voice_c2_check(file, len - 1, &mode, &frames) && !voice_c2_check(file, len + 1, &mode, &frames),
	      "a part of a frame over");
	check(!voice_c2_check(file, 7, &mode, &frames) && !voice_c2_check(file, 3, &mode, &frames),
	      "a header and nothing else");
	file[5] = 1;
	check(!voice_c2_check(file, 7 + 6 * 56, &mode, &frames),
	      "Codec2's 2400 mode, which isn't built in, whatever the length");
	file[5] = 99;
	check(!voice_c2_check(file, len, &mode, &frames), "a mode there isn't");
	file[5] = 4;
	file[1] = 0xDF;
	check(!voice_c2_check(file, len, &mode, &frames), "some other file called .c2");
	file[1] = 0xDE;
	check(voice_decode(file, len, back, 100) == 0, "no room to unpack it: nothing is written");
	memset(file2, 0, sizeof(file2));
	memcpy(file2, file, 7);
	check(voice_c2_check(file2, 7 + 175 * VOICE_PLAY_S, &mode, &frames) && !voice_c2_check(file2, 7 + 175 * (VOICE_PLAY_S + 1), &mode, &frames),
	      "a minute is played, more is not");

	// ---- Which mode ---------------------------------------------------------------------------------------------
	uint32_t rate = 1500;	// bytes a second on the air
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 100000, air, &rate) == VOICE_M_3200, "a fast link: the best");
	rate = 150;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 100000, air, &rate) == VOICE_M_1300,
	      "150 bytes a second: 3200 would take 27 s for 10 s of talk, 1300 takes 12 s");
	rate = 90;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 100000, air, &rate) == VOICE_M_1300,
	      "90 bytes a second: 1300 is out in under 20 s, which a short memo may take");
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 30, 100000, air, &rate) == VOICE_M_1300,
	      "... and 30 s of talk in 58 s, inside two and a half times what it took to say");
	rate = 70;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 3, 100000, air, &rate) == VOICE_M_3200,
	      "70 bytes a second: three seconds go in the best, out in 17 s");
	rate = 60;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 30, 100000, air, &rate) == VOICE_M_700C,
	      "60 bytes a second: 30 s of talk goes in the smallest");
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 3, 100000, air, &rate) == VOICE_M_1300,
	      "... and three seconds at 1300: the best would take 20.1 s");
	rate = 20;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 100000, air, &rate) == VOICE_M_700C,
	      "a slow link: the smallest, however long it takes");
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 7 + 1000, air, &rate) == VOICE_M_700C, "... if it fits");
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 7 + 999, air, &rate) == -1, "... and nothing when it doesn't");
	rate = 1500;
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 7 + 1750, air, &rate) == VOICE_M_1300,
	      "the best that fits what the station may be sent");
	check(voice_pick_mode(VOICE_Q_700C, 8000 * 10, 100000, air, &rate) == VOICE_M_700C,
	      "a quality asked for by name");
	check(voice_pick_mode(VOICE_Q_1300, 8000 * 10, 100000, air, &rate) == VOICE_M_1300, "...");
	rate = 20;
	check(voice_pick_mode(VOICE_Q_3200, 8000 * 10, 100000, air, &rate) == VOICE_M_3200,
	      "... is used however slow the link");
	check(voice_pick_mode(VOICE_Q_3200, 8000 * 10, 7 + 1800, air, &rate) == VOICE_M_1300,
	      "... unless it doesn't fit: then the next that does");
	check(voice_pick_mode(VOICE_Q_AUTO, 8000 * 10, 100000, NULL, NULL) == VOICE_M_3200,
	      "nothing known of the air time: the best that fits");

	// ---- When the speaker may start ---------------------------------------------------------------------------------
	check(voice_play_lead(250, 40, 0, 0) == 3 && voice_play_lead(250, 40, 2, 10) == 3,
	      "first a few frames, to see how fast unpacking is");
	check(voice_play_lead(250, 40, 3, 30) == 3, "unpacking four times faster than talking: it starts at once");
	check(voice_play_lead(250, 40, 10, 340) == 3, "... and still when it is only a little faster");
	uint32_t slow = voice_play_lead(250, 40, 10, 800), slower = voice_play_lead(250, 40, 10, 1600);
	check(slow >= 125 && slow <= 150,
	      "unpacking at half the speed of talking: more than half has to be ready first");
	check(slower > slow && slower <= 250, "slower still: more still");
	check(voice_play_lead(250, 40, 10, 1000000) == 250, "hopelessly slow: all of it first");
	check(voice_play_lead(2, 40, 0, 0) == 2, "a memo of two frames");

	// ---- Talking: the key down, the key up, the memo on its way ------------------------------------------------------
	bool started;
	voice_status_t st;
	speech(said, 16000 * 4, 16000, 3000, 41);
	mic_hears(said, 16000 * 4, 0, 8000, 20);
	check(!voice_busy() && !voice_step(), "nothing to do until somebody talks");
	S.call[0] = 0;
	check(!voice_rec_start("ZL2BBB-7", why, sizeof(why)) && strstr(why, "callsign"), "no callsign set: no talking");
	snprintf(S.call, sizeof(S.call), "ZL1ABC");
	radio_reconfigure();
	S.radio_on = false;
	check(!voice_rec_start("ZL2BBB-7", why, sizeof(why)) && why[0], "the radio off");
	S.radio_on = true;
	check(!voice_rec_start("nobody", why, sizeof(why)) && why[0], "not a callsign");
	check(!voice_rec_start("ZL1ABC-7", why, sizeof(why)) && why[0], "this radio's own callsign");
	sim_mic_fitted = false;
	check(!voice_rec_start("ZL2BBB-7", why, sizeof(why)) && strstr(why, "microphone"), "no microphone");
	sim_mic_fitted = true;
	check(!voice_busy() && !sim_mic_on(), "none of that turned anything on");

	VOICE.gain = 6;
	talk("zl2bbb-7", 5600, &started);
	check(started, "the key goes down: recording");
	voice_status(&st);
	check(st.talking && st.state == VS_REC && st.rec_ms > 5000 && talk_level > 50 && talk_level < 90 && !st.clip,
	      "it was recording, and the level showed");
	voice_step();
	voice_status(&st);
	check(!st.talking && st.state == VS_PACK, "the key is up: it is packed");
	steps(100000);
	voice_status(&st);
	check(st.state == VS_IDLE && !sim_mic_on() && sim_mic_gain == 6,
	      "packed; the microphone is off again, and had the gain that is set");
	check(st.have_last && st.last_ms > 3700 && st.last_ms < 4700,
	      "four seconds were said: the quiet around them is not in the memo");
	check(st.last_mode == VOICE_M_3200 && st.last_bytes == voice_file_bytes(VOICE_M_3200, st.last_ms * 8u),
	      "to a station that may be fast: the best quality");
	check(strcmp(st.last_to, "ZL2BBB-7") == 0 && st.send_id > 0 && !st.warn, "it is on its way");
	check(strstr(st.note, "to ZL2BBB-7") != NULL, "... and the screen says so");
	uint8_t jstate;
	uint32_t jdone, jtotal;
	bool jstopped;
	check(companion_progress(st.send_id, &jstate, &jdone, &jtotal, &jstopped) && jstate == TL_ST_QUEUED &&
	      jtotal > st.last_bytes, "the link has it as a file");
	check(!companion_progress(0, &jstate, &jdone, &jtotal, &jstopped) &&
	      !companion_progress(999, &jstate, &jdone, &jtotal, &jstopped),
	      "a send there isn't");
	run_ms(20000);
	check(companion_progress(st.send_id, &jstate, &jdone, &jtotal, &jstopped) && jstate == TL_ST_DELIVERED,
	      "the other radio has it");
	const uint8_t *body = NULL;
	uint32_t size = 0;
	char name[INBOX_NAME + 1];
	check(other.files == 1 && inbox_file_parse(other.last, other.last_len, name, &body, &size),
	      "... as a file message");
	check(strcmp(name, "voice-00000.c2") == 0, "... called voice-00000.c2");
	check(size == st.last_bytes && voice_c2_check(body, size, &mode, &frames) && mode == VOICE_M_3200,
	      "... a Codec2 file");
	uint32_t back_n = voice_decode(body, size, back, 8000 * 70);
	float like = alike(said, 16000 * 4, 16000, back, (int)back_n, 8000);
	check(back_n == frames * 160u && like > 0.85f, "... which unpacks to what was said into the microphone");
	check(rms(back, (int)back_n) > 1500.0f, "... at a level to listen to, quiet as the microphone was");
	voice_ui_poll();
	memset(&VOICE, 0, sizeof(VOICE));
	voice_start();
	check(strcmp(VOICE.to, "ZL2BBB-7") == 0 && VOICE.count == 1,
	      "who it was for, and the count of memos, are kept");

	// the microphone on the other input; and an input named that has nothing on it
	mic_hears(said, 16000 * 4, 1, 8000, 20);
	talk("ZL2BBB-7", 5600, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.have_last && st.last_ms > 3700 && !st.warn,
	      "the microphone on the second input: found by itself");
	run_ms(20000);
	check(other.files == 2 && inbox_file_parse(other.last, other.last_len, name, &body, &size) &&
	      strcmp(name, "voice-00001.c2") == 0,
	      "the second memo has the next number");
	VOICE.input = VOICE_IN_1;
	talk("ZL2BBB-7", 5600, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.warn && strstr(st.note, "Nothing heard") && st.state == VS_IDLE,
	      "the first input named, nothing on it: nothing heard");
	run_ms(3000);
	check(other.files == 2, "... and nothing sent");
	VOICE.input = VOICE_IN_2;
	talk("ZL2BBB-7", 5600, &started);
	steps(100000);
	voice_status(&st);
	check(started && !st.warn && st.last_ms > 3700, "the second input named");
	run_ms(20000);
	check(other.files == 3, "... sent");
	VOICE.input = VOICE_IN_AUTO;

	// a slip of the finger, a change of mind, a key held too long
	mic_hears(said, 16000 * 4, 0, 800, 20);
	talk("ZL2BBB-7", 300, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.state == VS_IDLE && st.warn && strstr(st.note, "Too short") && !sim_mic_on(),
	      "a press of 0.3 s is not a memo");
	check(voice_rec_start("ZL2BBB-7", why, sizeof(why)), "talking");
	for (int i = 0; i < 100; i++)
		voice_step();
	len = voice_encode(VOICE_M_1300, pcm8, 8000, file, sizeof(file));
	check(len > 0 && !voice_play(file, len, "ZL2BBB-7") && !voice_play_last(),
	      "nothing is played over a recording");
	check(!voice_send_last("ZL2BBB-7", why, sizeof(why)) && why[0],
	      "... and the last memo isn't sent again in the middle of the next");
	check(!voice_rec_start("ZL2BBB-7", why, sizeof(why)) && why[0],
	      "... and a second recording doesn't start on top of it");
	voice_cancel();
	steps(100000);
	voice_status(&st);
	check(st.state == VS_IDLE && !st.warn && strstr(st.note, "Thrown away") && !sim_mic_on(), "... thrown away");
	run_ms(3000);
	check(other.files == 3 && VOICE.count == 3, "neither was sent or counted");
	speech(said, 16000 * 36, 16000, 3000, 42);
	mic_hears(said, 16000 * 36, 0, 0, 20);
	check(voice_rec_start("ZL2BBB-7", why, sizeof(why)), "talking on and on");
	voice_status(&st);
	check(st.max_ms == VOICE_MAX_S * 1000u, "thirty seconds at most");
	for (int i = 0; i < 3000 && voice_busy(); i++) {	// the key is never let go
		voice_step();
		voice_status(&st);
		if (st.state == VS_PACK)
			break;
	}
	check(st.state == VS_PACK && st.rec_ms == VOICE_MAX_S * 1000u, "at thirty seconds it ends by itself");
	voice_cancel();
	steps(100000);
	voice_status(&st);
	check(st.state == VS_IDLE && strstr(st.note, "Thrown away"),
	      "... and can still be thrown away while it is packed");
	// the microphone that doesn't start
	sim_mic_fails = true;
	check(voice_rec_start("ZL2BBB-7", why, sizeof(why)), "the key goes down");
	steps(100);
	voice_status(&st);
	check(st.state == VS_IDLE && !st.talking && st.warn && strstr(st.note, "microphone"),
	      "the microphone doesn't start: said, and nothing hangs");
	sim_mic_fails = false;

	// ---- What real T-Decks are reported to do ------------------------------------------------------------------------
	// Clicks on the microphone's line: the memo is the one that is made without them
	{
		static int16_t plain[8000 * 8], clicked[8000 * 8];
		char name[64];
		const uint8_t *body;
		uint32_t size;
		unsigned files = other.files;
		VOICE.gain = VOICE_GAIN_DEF;
		speech(said, 16000 * 4, 16000, 2500, 81);	// a quiet microphone's speech
		mic_hears(said, 16000 * 4, 0, 12000, 20);
		talk("zl2bbb-7", 5600, &started);
		int level_plain = talk_level;
		check(started && talk_clicks == 0, "no clicks on the line: none counted");
		steps(100000);
		voice_status(&st);
		uint32_t ms_plain = st.last_ms;
		run_ms(20000);
		check(other.files == files + 1 && inbox_file_parse(other.last, other.last_len, name, &body, &size),
		      "(a memo recorded without clicks)");
		int n_plain = (int)voice_decode(body, size, plain, 8000 * 8);
		mic_hears(said, 16000 * 4, 0, 12000, 20);
		clicks_on(mic, sim_mic_pairs, 2, 7, NULL);
		clicks_on(mic + 1, sim_mic_pairs, 2, 8, NULL);
		talk("zl2bbb-7", 5600, &started);
		voice_status(&st);
		check(started && talk_clicks > 30 && talk_clicks < 70, "clicks on the line are counted: about 48 a second");
		check(abs(talk_level - level_plain) <= 3 && !st.clip,
		      "the level the screen shows is the voice's, not the clicks': nothing is called too loud");
		steps(100000);
		voice_status(&st);
		run_ms(20000);
		check(other.files == files + 2 && inbox_file_parse(other.last, other.last_len, name, &body, &size),
		      "(the same, recorded with clicks)");
		int n_clicked = (int)voice_decode(body, size, clicked, 8000 * 8);
		check(st.last_ms + 100u > ms_plain && st.last_ms < ms_plain + 100u, "the memo is as long as it is without them");
		snprintf(path, sizeof(path), "... as loud, and of the same shape (shape %.3f, level %+.2f dB)",
			 (double)alike(plain, n_plain, 8000, clicked, n_clicked, 8000),
			 (double)db(rms(clicked, n_clicked), rms(plain, n_plain)));
		check(alike(plain, n_plain, 8000, clicked, n_clicked, 8000) > 0.95f &&
		      fabsf(db(rms(clicked, n_clicked), rms(plain, n_plain))) < 1.0f, path);
	}
	// A converter that sends nothing (one value, over and over): it is set up once more, and if that doesn't help
	// the screen says what is wrong
	{
		static int16_t still[2 * 16000 * 4];
		int starts = sim_mic_starts;
		uint16_t count = VOICE.count;
		mic_hears(said, 16000 * 4, 0, 12000, 20);
		sim_mic_dead = -1;
		talk("zl2bbb-7", 3000, &started);
		voice_status(&st);
		check(started && st.dead && st.rec_ms > 2000 && st.rec_ms < 2600,
		      "a converter that sends nothing: the screen is told, and the memo's time starts where it was set up again");
		steps(100000);
		voice_status(&st);
		check(st.state == VS_IDLE && st.warn && strstr(st.note, "No sound from the microphone") != NULL && !sim_mic_on() &&
		      !st.dead, "the key is up: no sound from the microphone, the screen says");
		check(sim_mic_starts == starts + 2 && VOICE.count == count, "it was set up a second time, once; there is no memo");
		sim_mic_dead = 1;
		starts = sim_mic_starts;
		talk("zl2bbb-7", 6600, &started);
		voice_status(&st);
		bool dead_then = st.dead;
		steps(100000);
		voice_status(&st);
		check(started && !dead_then && sim_mic_starts == starts + 2 && VOICE.count == count + 1 && !st.warn &&
		      st.last_ms > 3700 && st.last_ms < 4700, "one that starts at the second go: the memo is made, and is what was said");
		run_ms(20000);
		// a quiet room at a low gain reads as one value too, from a converter that works
		memset(still, 0, sizeof(still));
		sim_mic = still;
		sim_mic_pairs = 16000 * 4;
		VOICE.gain = VOICE_GAIN_LIVE - 1;
		starts = sim_mic_starts;
		talk("zl2bbb-7", 3000, &started);
		voice_status(&st);
		dead_then = st.dead;
		steps(100000);
		voice_status(&st);
		check(started && !dead_then && sim_mic_starts == starts + 1 && strstr(st.note, "Nothing heard") != NULL,
		      "a low gain in a room with no sound: nothing heard, and the converter isn't blamed or set up again");
		VOICE.gain = VOICE_GAIN_LIVE;
		starts = sim_mic_starts;
		talk("zl2bbb-7", 3000, &started);
		steps(100000);
		voice_status(&st);
		check(sim_mic_starts == starts + 2 && strstr(st.note, "No sound from the microphone") != NULL,
		      "at a gain where its own noise would show, that is a converter that sends nothing");
		// one that sends nothing and then doesn't even start the second time: the recording ends there and says so
		VOICE.gain = VOICE_GAIN_DEF;
		sim_mic_dead = -1;
		check(voice_rec_start("ZL2BBB-7", why, sizeof(why)), "(the key goes down)");
		uint32_t t0 = sim_ms;
		until(t0, 300);
		sim_mic_fails = true;
		until(t0, 2000);
		voice_status(&st);
		check(st.state == VS_IDLE && !st.talking && !voice_busy() && st.warn && strstr(st.note, "didn't start") != NULL &&
		      sim_ms - t0 < 1000 && !sim_mic_on(),
		      "a converter that doesn't start the second time: the recording ends at once, and the screen says why");
		voice_rec_stop();
		sim_mic_fails = false;
		sim_mic_dead = 0;
		VOICE.gain = 6;
	}

	// ---- A slow station ----------------------------------------------------------------------------------------------
	// One that is known to hear the shared level only: 1300 for a short memo, the smallest for a long one, and no
	// more seconds than its time on the air holds
	peer_t slowp;
	peer_init(&slowp, "ZL9XYZ-7", TL_L_SHARED);
	links[1] = &slowp.L;
	speech(said, 16000 * 36, 16000, 3000, 43);
	mic_hears(said, 16000 * 5, 0, 4000, 20);
	uint8_t hello[40];
	memset(hello, 'h', sizeof(hello));
	tl_link_send(&slowp.L, "ZL1ABC-7", TL_PT_TEXT, hello, sizeof(hello), true, sim_ms);	// so this radio has heard it
	run_ms(8000);
	uint32_t fits = companion_fits("ZL9XYZ-7");
	check(fits > 3000 && fits < 20000, "what a file to a radio on the shared level may hold: some kilobytes");
	talk("ZL9XYZ-7", 6000, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.have_last && st.last_mode != VOICE_M_3200, "five seconds for it: not at the best quality");
	uint32_t t_sent = sim_ms;
	run_ms(60000);
	check(slowp.files == 1 && companion_progress(st.send_id, &jstate, &jdone, &jtotal, &jstopped) &&
	      jstate == TL_ST_DELIVERED,
	      "... and it gets there");
	(void)t_sent;
	mic_hears(said, 16000 * 36, 0, 0, 20);
	check(voice_rec_start("ZL9XYZ-7", why, sizeof(why)), "a long one for it");
	voice_status(&st);
	uint32_t most = (fits - VOICE_HEAD) / 100u;
	check(st.max_ms == (most > VOICE_MAX_S ? VOICE_MAX_S : most) * 1000u,
	      "as many seconds as fit in its time on the air in the smallest mode");
	for (int i = 0; i < 3000; i++) {
		voice_step();
		voice_status(&st);
		if (st.state != VS_REC)
			break;
	}
	steps(100000);
	voice_status(&st);
	check(st.have_last && st.last_ms > 29000 && st.last_mode == VOICE_M_1300 && st.last_bytes <= fits && !st.warn,
	      "... thirty seconds: at 1300 it is out in about a minute, and it fits");
	run_ms(200000);
	check(slowp.files == 2 && companion_progress(st.send_id, &jstate, &jdone, &jtotal, &jstopped) &&
	      jstate == TL_ST_DELIVERED,
	      "... and it gets there too, inside the time on the air");
	VOICE.quality = VOICE_Q_700C;
	mic_hears(said, 16000 * 12, 0, 4000, 20);
	talk("ZL9XYZ-7", 13000, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.last_mode == VOICE_M_700C && st.last_ms > 11000 && st.last_bytes < 1400,
	      "the smallest asked for by name: twelve seconds in 1.2 KB");
	run_ms(100000);
	check(slowp.files == 3, "... delivered");
	VOICE.quality = VOICE_Q_3200;
	mic_hears(said, 16000 * 3, 0, 4000, 20);
	talk("ZL9XYZ-7", 4000, &started);
	steps(100000);
	voice_status(&st);
	check(started && st.last_mode == VOICE_M_3200 && st.last_ms < 3500,
	      "the best quality asked for by name: used, since it fits");
	run_ms(100000);
	VOICE.quality = VOICE_Q_AUTO;
	check(slowp.files == 4, "... and delivered");
	// A station at the edge of the deepest weak-signal level, which is all it can be sent at: what fits in the time
	// on the air there is a few seconds of the smallest mode, or nothing worth the name
	peer_t weakp;
	S.calling = TL_L_LORA12N;
	radio_reconfigure();
	peer_init(&weakp, "ZL8WWW", TL_L_FSK15K);
	tl_link_set_levels(&weakp.L, TL_L_LORA12N, TL_L_FSK15K);
	links[1] = &weakp.L;
	wire_rssi = -139;
	check(radio_send("ZL8WWW", TL_PT_TEXT, hello, sizeof(hello), true) >= 0,
	      "a few words to a station that is barely heard");
	run_ms(200000);
	fits = companion_fits("ZL8WWW");
	check(tl_link_level_for(&LINK, "ZL8WWW") == TL_L_LORA12N && fits > 0 && fits < 307,
	      "the deepest level: less than three seconds fit");
	check(!voice_rec_start("ZL8WWW", why, sizeof(why)) && strstr(why, "too slow") != NULL && !voice_busy(),
	      "... too slow for voice, and the screen says so");
	// the memo made for the station before, sent again to this one: it doesn't fit, and that is said in a line the
	// screen has room for
	voice_status(&st);
	char was_to[TL_CALL_LEN];
	memcpy(was_to, st.last_to, sizeof(was_to));
	check(st.have_last && fits < st.last_bytes && !voice_send_last("ZL8WWW", why, sizeof(why)) &&
	      strcmp(why, "The link to ZL8WWW is too slow for voice now") == 0 && strlen(why) <= 52,
	      "the last memo again, to a station it is too long for: not sent, and the reason fits the screen");
	voice_status(&st);
	check(strcmp(st.last_to, was_to) == 0 && weakp.files == 0, "... and it stays the memo it was, for the station it was for");
	wire_rssi = -90;
	S.calling = TL_L_SHARED;
	radio_reconfigure();
	links[1] = &other.L;

	// ---- Sending the last one again -------------------------------------------------------------------------------
	unsigned before = other.files;
	check(voice_send_last("ZL2BBB-7", why, sizeof(why)), "the last memo again, to another station");
	run_ms(30000);
	voice_status(&st);
	check(other.files == before + 1 && strcmp(st.last_to, "ZL2BBB-7") == 0, "... gets there");
	check(!voice_send_last("nobody", why, sizeof(why)) && why[0], "... but not to what isn't a callsign");

	// ---- Playing --------------------------------------------------------------------------------------------------
	speech(pcm8, 8000 * 5, 8000, 20000, 51);
	len = voice_encode(VOICE_M_1300, pcm8, 8000 * 5, file, sizeof(file));
	voice_decode(file, len, back, 8000 * 70);
	sim_spk_n = sim_spk_dry = sim_spk_begins = 0;
	VOICE.volume = VOICE_VOL_MAX;
	check(voice_play(file, len, "ZL2BBB-7"), "a memo to play");
	check(voice_busy(), "... is something going");
	voice_step();
	voice_step();
	voice_status(&st);
	check(st.state == VS_PLAY && strcmp(st.play_who, "ZL2BBB-7") == 0 && st.play_total_ms == 5000,
	      "playing, and whose it is");
	uint32_t t_play = sim_ms;
	steps(100000);
	check(sim_spk_begins == 1 && !sim_spk_on() && sim_spk_n == 16000 * 5,
	      "all of it went to the speaker, at 16 kHz, and the speaker is off again");
	check(sim_ms - t_play > 4700 && sim_ms - t_play < 5400, "... in the time it takes to say");
	check(sim_spk_dry == 0, "... with never a gap");
	check(alike(back, 8000 * 5, 8000, sim_spk, sim_spk_n, 16000) > 0.99f, "... and it is the memo");
	float full = rms(sim_spk, sim_spk_n);
	check(fabsf(db(full, rms(back, 8000 * 5))) < 0.5f, "at the top volume it is as loud as it was packed");
	sim_spk_n = 0;
	VOICE.volume = 4;
	voice_play(file, len, "ZL2BBB-7");
	steps(100000);
	check(fabsf(db(rms(sim_spk, sim_spk_n), full) + 18.0f) < 0.5f, "six steps down the volume is 18 dB quieter");
	VOICE.volume = 8;
	// a computer four times too slow to unpack as fast as talking: it waits, then plays without a gap
	sim_spk_n = sim_spk_dry = 0;
	sim_ms_step = 160;	// every look at the clock finds it 160 ms on: a frame (40 ms of talk) takes that long
	voice_play(file, len, "ZL2BBB-7");
	t_play = sim_ms;
	int waited = 0;
	for (int i = 0; i < 100000 && (voice_step() || voice_busy()); i++)
		waited += sim_spk_n == 0;
	sim_ms_step = 0;
	check(sim_spk_n == 16000 * 5 && sim_spk_dry == 0, "unpacking slower than talking: still never a gap");
	check(waited > 30, "... because it was unpacked far enough ahead first");
	// stopped; replaced by another; stopped by the talk key
	sim_spk_n = 0;
	voice_play(file, len, "ZL2BBB-7");
	for (int i = 0; i < 20; i++)
		voice_step();
	voice_cancel();
	steps(1000);
	check(!voice_busy() && !sim_spk_on() && sim_spk_n > 0 && sim_spk_n < 16000 * 3,
	      "a memo that is playing can be stopped");
	uint32_t len2 = voice_encode(VOICE_M_700C, pcm8 + 8000, 8000 * 2, file2, sizeof(file2));
	sim_spk_n = sim_spk_begins = 0;
	voice_play(file, len, "ZL2BBB-7");
	for (int i = 0; i < 20; i++)
		voice_step();
	check(voice_play(file2, len2, "ZL3CCC"), "another while one plays");
	steps(100000);
	check(sim_spk_begins == 2 && !sim_spk_on() && sim_spk_n > 16000 * 2 && sim_spk_n < 16000 * 4,
	      "... takes its place");
	mic_hears(said, 16000 * 3, 0, 4000, 20);
	sim_spk_n = 0;
	voice_play(file, len, "ZL2BBB-7");
	for (int i = 0; i < 20; i++)
		voice_step();
	int heard_before = sim_spk_n;
	talk("ZL2BBB-7", 4000, &started);
	check(started && !sim_spk_on() && sim_spk_n < heard_before + 16000,
	      "the talk key stops a memo that is playing, at once");
	steps(100000);
	voice_status(&st);
	check(st.have_last && st.last_ms > 2500 && !st.warn, "... and records");
	run_ms(20000);
	// what can't be played
	check(!voice_play(file, len - 1, "X") && !voice_play(file, 5, "X"), "what isn't a memo isn't played");
	sim_spk_busy = true;
	voice_play(file, len, "ZL2BBB-7");
	steps(1000);
	voice_status(&st);
	check(st.state == VS_IDLE && st.warn && strstr(st.note, "speaker"),
	      "the speaker busy with a beep that won't end: said");
	sim_spk_busy = false;
	sim_spk_n = 0;
	check(voice_play_last(), "the last memo recorded here");
	voice_step();
	voice_step();
	voice_status(&st);
	check(strcmp(st.play_who, "your own") == 0, "... is your own");
	steps(100000);
	check(sim_spk_n > 16000 * 2, "... and plays");

	// ---- The microphone test ---------------------------------------------------------------------------------------
	speech(said, 16000 * 10, 16000, 9000, 61);
	mic_hears(said, 16000 * 10, 1, 0, 20);
	voice_test(true);
	for (int i = 0; i < 100; i++)
		voice_step();
	voice_status(&st);
	check(st.state == VS_TEST && sim_mic_on(), "the microphone test: the microphone is on");
	check(st.level[1] > 60 && st.level[0] < 30 && !st.clip,
	      "the level of the input with the microphone is up, the other's is not");
	voice_test(false);
	steps(100);
	check(!voice_busy() && !sim_mic_on(), "... and off when the test ends");
	for (int i = 0; i < 16000; i++)
		mic[2 * i] = i % 2 ? 32767 : -32768;
	sim_mic = mic;
	sim_mic_pairs = 16000;
	voice_test(true);
	for (int i = 0; i < 20; i++)
		voice_step();
	voice_status(&st);
	check(st.clip && st.level[0] == 100, "an input at full scale is too loud, and the test says so");
	uint32_t t_test = sim_ms;
	for (int i = 0; i < 100000 && voice_busy(); i++)
		voice_step();
	check(!sim_mic_on() && sim_ms - t_test > 100000 && sim_ms - t_test < 130000,
	      "a test nobody ends turns itself off after two minutes");
	// a converter that sends nothing: the test says so and sets it up again every second until something comes
	VOICE.gain = VOICE_GAIN_DEF;
	mic_hears(said, 16000 * 10, 1, 0, 20);
	sim_mic_dead = 3;
	int starts = sim_mic_starts;
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 500);
	voice_status(&st);
	bool early = st.dead;
	until(t_test, 900);
	voice_status(&st);
	check(!early && st.dead && st.level[0] == 0 && st.level[1] == 0 && sim_mic_starts == starts + 1,
	      "the test: a converter that sends nothing is said to after 600 ms, not before");
	until(t_test, 2500);
	voice_status(&st);
	check(st.dead && sim_mic_starts == starts + 3, "... and is set up again every second, the screen still saying so");
	until(t_test, 4500);
	voice_status(&st);
	check(!st.dead && sim_mic_starts == starts + 4 && st.level[1] > 40 && st.level[0] < 30 && st.state == VS_TEST,
	      "when it comes it is left alone, and its level shows");
	voice_test(false);
	steps(100);
	// clicks on the line, in the test
	mic_hears(said, 16000 * 10, 1, 0, 20);
	clicks_on(mic, sim_mic_pairs, 2, 9, NULL);
	clicks_on(mic + 1, sim_mic_pairs, 2, 10, NULL);
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 3000);
	voice_status(&st);
	check(st.clicks > 30 && st.clicks < 70 && st.level[1] > 60 && st.level[0] < 30 && !st.clip && !st.dead,
	      "clicks on the line: counted, and kept out of the levels");
	voice_test(false);
	steps(100);
	voice_status(&st);
	check(st.clicks == 0 && !st.dead, "with the microphone off there is nothing to say of it");
	// the next test starts with nothing known: no clicks from the one before, counted or half counted
	mic_hears(said, 16000 * 10, 1, 0, 20);
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 500);
	voice_status(&st);
	int clicks_early = st.clicks;
	until(t_test, 1300);
	voice_status(&st);
	check(st.state == VS_TEST && clicks_early == 0 && st.clicks == 0, "a line without clicks, tested after one with: none are told of");
	voice_test(false);
	steps(100);
	// ... and nothing held against a converter that sent nothing the time before
	sim_mic_dead = -1;
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 900);
	voice_status(&st);
	bool dead_before = st.dead;
	voice_test(false);
	steps(100);
	sim_mic_dead = 0;
	voice_test(true);
	voice_step();
	voice_status(&st);
	check(dead_before && st.state == VS_TEST && !st.dead, "a test after one where the converter sent nothing starts with a clean slate");
	voice_test(false);
	steps(100);
	// one input with nothing on it at all, the other alive, whichever it is: that is a converter that works
	for (int live_in = 0; live_in < 2; live_in++) {
		mic_hears(said, 16000 * 10, live_in, 0, 20);
		for (int i = 0; i < sim_mic_pairs; i++)
			mic[2 * i + 1 - live_in] = 7;
		VOICE.gain = VOICE_GAIN_DEF;
		starts = sim_mic_starts;
		voice_test(true);
		t_test = sim_ms;
		until(t_test, 2500);
		voice_status(&st);
		check(!st.dead && sim_mic_starts == starts + 1 && st.level[live_in] > 25 && st.level[1 - live_in] == 0,
		      "an input that sends one value beside one that is alive: nothing is wrong with the converter");
		voice_test(false);
		steps(100);
	}
	// sound, and then not a bit moving for seconds: it has shown that it works, and is left alone
	mic_hears(said, 16000 * 1, 0, 0, 20);
	memset(mic + 2 * 16000, 0, sizeof(int16_t) * 2 * 16000 * 4);
	sim_mic_pairs = 16000 * 5;
	starts = sim_mic_starts;
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 4500);
	voice_status(&st);
	check(st.state == VS_TEST && !st.dead && sim_mic_starts == starts + 1,
	      "a converter that has sent sound and then sends one value isn't set up again, or called one that sends nothing");
	voice_test(false);
	steps(100);
	// one that sends nothing and then doesn't even start again: the test ends and says so
	sim_mic_dead = -1;
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 300);
	sim_mic_fails = true;
	until(t_test, 3000);
	voice_status(&st);
	check(st.state == VS_IDLE && !voice_busy() && !sim_mic_on() && st.warn && strstr(st.note, "didn't start") != NULL,
	      "the test, with a converter that doesn't start the second time: it ends, and the screen says why");
	sim_mic_fails = false;
	sim_mic_dead = 0;
	// a low gain and a room with no sound: nothing is said against the converter
	static int16_t hush[2 * 16000 * 3];
	memset(hush, 0, sizeof(hush));
	sim_mic = hush;
	sim_mic_pairs = 16000 * 3;
	VOICE.gain = VOICE_GAIN_LIVE - 1;
	starts = sim_mic_starts;
	voice_test(true);
	t_test = sim_ms;
	until(t_test, 2500);
	voice_status(&st);
	check(!st.dead && sim_mic_starts == starts + 1, "a low gain in a room with no sound isn't a converter that sends nothing");
	voice_test(false);
	steps(100);
	VOICE.gain = 6;

	// ---- Memos that come ---------------------------------------------------------------------------------------------
	static voice_memo_t list[VOICE_KEEP + 8];
	speech(pcm8, 8000 * 4, 8000, 20000, 71);
	len = voice_encode(VOICE_M_1300, pcm8, 8000 * 4, file, sizeof(file));
	voice_decode(file, len, back, 8000 * 70);
	uint32_t mlen = file_msg(msg, "voice-00042.c2", file, len);
	int msgs = msg_count();
	sim_spk_n = sim_spk_begins = 0;
	app_set_time(851295905u);	// 2026-12-22 23:05:05 UTC
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	steps(100000);
	check(msg_count() == msgs + 1 && last_note_has("Voice memo, 4.0 s") && strcmp(msg_at(0)->peer, "ZL2BBB-7") == 0,
	      "a memo that comes is noted in the messages, with its length");
	check(sim_spk_begins == 1 && sim_spk_n == 16000 * 4 && alike(back, 8000 * 4, 8000, sim_spk, sim_spk_n, 16000) > 0.99f,
	      "... and played at once");
	check(count_in("voice") == 1 && count_in("inbox") == 0, "... and kept in voice/, not with the files");
	int nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 1 && strncmp(list[0].name, "00001_20261222-2305", 19) == 0 && strstr(list[0].name, "_ZL2BBB-7.c2"),
	      "... named by its number, the time and who sent it");
	check(strcmp(list[0].from, "ZL2BBB-7") == 0 && list[0].seconds10 == 40 && list[0].mode == VOICE_M_1300 && !list[0].fresh,
	      "the list has who, how long, the mode; it was played, so it isn't new");
	check(list[0].time >= 851295905u && list[0].time < 851295905u + 60u, "... and when");
	check(voice_fresh() == 0, "nothing waits to be played");
	uint32_t ll = voice_load(list[0].name, file2, sizeof(file2));
	check(ll == len && memcmp(file2, file, len) == 0, "it reads back from the card as it was sent");
	// not played at once when that is turned off, or when something else is going
	VOICE.autoplay = false;
	sim_spk_n = sim_spk_begins = 0;
	uint32_t ch0 = voice_changes();
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	check(sim_spk_begins == 0 && last_note_has("Home > Voice plays it"),
	      "with that turned off it waits, and the note says where");
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 2 && voice_fresh() == 1 && list[0].fresh && !list[1].fresh && strncmp(list[0].name, "00002_", 6) == 0,
	      "the newest is first in the list, and marked as not played");
	check(voice_changes() != ch0, "the screens are told the list changed");
	ll = voice_load(list[0].name, file2, sizeof(file2));
	check(ll == len && voice_play(file2, ll, list[0].from), "picked from the list");
	voice_played(list[0].name);
	steps(100000);
	check(sim_spk_n == 16000 * 4 && voice_fresh() == 0, "... it plays, and is no longer new");
	VOICE.autoplay = true;
	mic_hears(said, 16000 * 10, 0, 0, 20);
	check(voice_rec_start("ZL2BBB-7", why, sizeof(why)), "talking");
	for (int i = 0; i < 20; i++)
		voice_step();
	sim_spk_n = sim_spk_begins = 0;
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	for (int i = 0; i < 4000; i++) {
		voice_step();
		pump();
	}
	voice_status(&st);
	check(count_in("voice") == 3 && voice_fresh() == 1 && sim_spk_begins == 0,
	      "a memo that comes while this radio is recording waits too");
	voice_cancel();
	steps(1000);
	// ... and so does one that comes while another is playing: the one playing is heard out
	uint32_t ll5 = voice_encode(VOICE_M_3200, pcm8, 8000 * 5, file2, sizeof(file2));
	sim_spk_n = sim_spk_begins = 0;
	check(voice_play(file2, ll5, "ZL3CCC"), "a five second memo is playing");
	for (int i = 0; i < 30; i++)
		voice_step();
	aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", TL_PT_FILE, msg, mlen, TL_L_SHARED, -90);
	steps(100000);
	check(sim_spk_begins == 1 && sim_spk_n == 16000 * 5 && count_in("voice") == 4 && voice_fresh() == 2,
	      "a memo that comes while another plays waits: the one playing is heard out");
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 4 && voice_delete(list[0].name) && voice_fresh() == 1, "(that one deleted again)");
	// without a clock
	app_set_time(0);
	VOICE.autoplay = false;
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 4 && strncmp(list[0].name, "00004_nodate_ZL2BBB-7.c2", 30) == 0 && list[0].time == 0,
	      "before the clock is set a memo is kept without a time, in its place by its number");
	app_set_time(851295905u + 3600u);
	// a .c2 file that isn't speech this radio plays, and a file that is something else: kept as any file is
	memcpy(file2, file, len);
	file2[5] = 1;
	mlen = file_msg(msg, "talk.c2", file2, 7 + 6 * 56);
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	check(count_in("voice") == 4 && count_in("inbox") == 1 && last_note_has("File talk.c2"),
	      "Codec2 in a mode that isn't built in: an ordinary file");
	mlen = file_msg(msg, "notes.txt", file, len);
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	check(count_in("voice") == 4 && count_in("inbox") == 2 && last_note_has("File notes.txt"),
	      "a memo's bytes under another name: an ordinary file");
	mlen = file_msg(msg, "VOICE.C2", file, len);
	tl_link_send(&other.L, "ZL1ABC-7", TL_PT_FILE, msg, mlen, true, sim_ms);
	run_ms(30000);
	check(count_in("voice") == 5 && count_in("inbox") == 2, "the name's ending in capitals is a memo all the same");
	// one that didn't arrive whole is the inbox's to tell of
	mlen = file_msg(msg, "voice-1.c2", file, len);
	msg[mlen - 1] ^= 0x55;
	msgs = msg_count();
	aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", TL_PT_FILE, msg, mlen, TL_L_SHARED, -90);
	check(count_in("voice") == 5 && msg_count() == msgs + 1 && last_note_has("didn't arrive whole"),
	      "a memo that isn't whole is not kept");
	// names that would reach outside the folder
	check(voice_load("../inbox/notes.txt", file2, sizeof(file2)) == 0 && voice_load("", file2, sizeof(file2)) == 0 &&
	      voice_load(".c2", file2, sizeof(file2)) == 0 && !voice_delete("../inbox/notes.txt") && count_in("inbox") == 2,
	      "a name can't reach outside the folder");
	check(!voice_delete("../inbox/talk.c2") && !voice_delete("..\\inbox\\talk.c2") && count_in("inbox") == 2 &&
	      voice_load("../inbox/talk.c2", file2, sizeof(file2)) == 0,
	      "... not even to a file that ends as a memo's name does");
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 5 && voice_load(list[0].name, file2, VOICE_HEAD + 175) == 0 && voice_load(list[0].name, file2, len) == len,
	      "a memo that doesn't fit where it is read to isn't read in part");
	snprintf(path, sizeof(path), "%s/voice/junk.c2", root);
	FILE *f = fopen(path, "wb");
	check(f != NULL, "(a stray file put in the folder)");
	if (f != NULL) {
		fwrite("not a memo", 1, 10, f);
		fclose(f);
	}
	check(voice_list(list, VOICE_KEEP + 8) == 5 && voice_load("junk.c2", file2, sizeof(file2)) == 0,
	      "a stray file in the folder isn't listed or played");
	remove(path);
	snprintf(path, sizeof(path), "%s/voice/00077_nodate_ZL2BBB-7.c2", root);
	f = fopen(path, "wb");
	check(f != NULL, "(and another)");
	if (f != NULL) {
		fwrite("XXXXX\x04\0 not Codec2, whatever its name and its sixth byte say", 1, 60, f);
		fclose(f);
	}
	check(voice_list(list, VOICE_KEEP + 8) == 5 && voice_load("00077_nodate_ZL2BBB-7.c2", file2, sizeof(file2)) == 0,
	      "... nor one with a memo's name and something else inside");
	remove(path);
	// deleting
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 5 && voice_fresh() == 3, "five kept, three of them not played yet");
	check(voice_delete(list[0].name) && voice_list(list, VOICE_KEEP + 8) == 4 && voice_fresh() == 2,
	      "one memo deleted");
	// more than are kept: the oldest go, the numbers go on
	VOICE.autoplay = false;
	mlen = file_msg(msg, "voice-00001.c2", file, VOICE_HEAD + 175);
	for (int i = 0; i < VOICE_KEEP + 3; i++)
		aprs_on_deliver(i % 2 ? "ZL2BBB-7" : "ZL3CCC", "ZL1ABC-7", TL_PT_FILE, msg, mlen, TL_L_SHARED, -90);
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == VOICE_KEEP && count_in("voice") == VOICE_KEEP, "thirty are kept");
	check(strncmp(list[0].name, "00037_", 6) == 0 && strncmp(list[nl - 1].name, "00008_", 6) == 0,
	      "... the newest thirty, numbered on");
	check(strcmp(list[0].from, "ZL3CCC") == 0 && list[0].seconds10 == 10, "... each with its sender");
	check(voice_fresh() == 16, "sixteen at most are counted as new");
	int gone = voice_delete_all();
	check(gone == VOICE_KEEP && count_in("voice") == 0 && voice_list(list, VOICE_KEEP + 8) == 0 && voice_fresh() == 0,
	      "all deleted");
	aprs_on_deliver("ZL2BBB-7", "ZL1ABC-7", TL_PT_FILE, msg, mlen, TL_L_SHARED, -90);
	nl = voice_list(list, VOICE_KEEP + 8);
	check(nl == 1 && strncmp(list[0].name, "00001_", 6) == 0, "an empty folder starts at one again");
	// no card: the radio's own flash
	check(count_in("voice") == 1, "on the card while there is one");

	printf("voice: %d checks, %d failed\n", checks, fails);
	snprintf(path, sizeof(path), "rm -rf %s", root);
	if (system(path) != 0)
		return 1;
	return fails ? 1 : 0;
}
