// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Voice memos on the T-Deck (docs/voice.md): hold the trackball's press and talk, let go, and what was said goes to
// a station on the link as a small file of Codec2 speech; one that comes is kept and played. It is store and
// forward, not a live channel: the link carries a memo as it carries any file, acknowledged block by block, at
// whatever level the two radios have, and inside the owner's 2 min 30 s on the air.
//
// A memo is a Codec2 file as Codec2's own tools write and read it: seven bytes (C0 DE C2, the version's two
// numbers, the mode, a zero) and then the frames, one after the other. Its name ends in .c2. Three modes are used:
// 3200 bit/s where the link is fast, 1300 as a rule, 700C where every byte counts.
//
// This file knows nothing of the microphone's or the speaker's chips (hw.h has them) and nothing of the screens:
// the T-Deck's voice task calls voice_step over and over, the screens give the orders, and all of it runs in the
// host tests (host/test_voice.c).
#ifndef VOICE_H
#define VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tl_frame.h"
#include "inbox.h"

#define VOICE_RATE	8000u		// the codec's samples a second
#define VOICE_HW_RATE	16000u		// the microphone's and the speaker's (hw.h)
#define VOICE_MAX_S	30u		// a memo recorded here: its length at most
#define VOICE_PLAY_S	60u		// ... and one that comes from elsewhere and is played here
#define VOICE_MIN_MS	500u		// a press shorter than this isn't a memo
#define VOICE_HEAD	7u		// a Codec2 file's first bytes
#define VOICE_FILE_MAX	(VOICE_HEAD + 400u * VOICE_PLAY_S)	// the biggest: 3200 bit/s is 400 bytes a second
#define VOICE_KEEP	30		// memos kept; the oldest goes when another comes
// The voice task's stack. Codec2 keeps its working arrays on it: 18.8 KB at the most (unpacking 700C), measured on
// the ESP32-S3; the rest is for everything else the task does
#define VOICE_STACK	32768u

// ---- The three modes ------------------------------------------------------------------------------------------------
enum { VOICE_M_3200, VOICE_M_1300, VOICE_M_700C, VOICE_M_N };
typedef struct {
	uint8_t c2;			// Codec2's number for it, as a file's header has it
	const char *name;		// "1300"
	uint16_t samples;		// a frame's samples at 8 kHz
	uint8_t bytes;			// ... and its bytes
	uint16_t bytes_s;		// bytes a second
} voice_mode_t;
extern const voice_mode_t voice_modes[VOICE_M_N];

// ---- Settings (saved under their own key) ---------------------------------------------------------------------------
enum { VOICE_Q_AUTO, VOICE_Q_3200, VOICE_Q_1300, VOICE_Q_700C, VOICE_Q_N };	// the quality to send at
// The microphone's input: the converter sends two (hw.h), and the louder one is taken unless one is named
enum { VOICE_IN_AUTO, VOICE_IN_1, VOICE_IN_2, VOICE_IN_N };
#define VOICE_GAIN_MAX	14		// the microphone amplifier's steps: 0 dB, 3, .. 30, 33, 34.5, 36, 37.5 dB
#define VOICE_GAIN_DEF	10		// 30 dB: the T-Deck's microphones are quiet ones
// From this step up a converter that is working is never silent to the last bit: its own noise shows. Below it, a
// quiet room can read as one value over and over, and that is not taken for a converter that sends nothing
#define VOICE_GAIN_LIVE	4		// 12 dB
#define VOICE_VOL_MAX	10
typedef struct {
	uint16_t version;
	uint8_t quality;		// VOICE_Q_*
	uint8_t volume;			// 1 .. VOICE_VOL_MAX, 3 dB a step
	uint8_t gain;			// 0 .. VOICE_GAIN_MAX
	uint8_t input;			// VOICE_IN_*
	bool autoplay;			// a memo that comes is played at once
	uint16_t count;			// memos recorded: the next one's number in its name
	char to[TL_CALL_LEN];		// the station last talked to
} voice_cfg_t;
extern voice_cfg_t VOICE;
void voice_start(void);			// loads the settings
void voice_save(void);			// from the UI's task only (it writes flash)
int voice_gain_db10(uint8_t gain);	// a gain step in tenths of a dB: 300 for step 10

// ---- What it is doing -----------------------------------------------------------------------------------------------
enum { VS_IDLE, VS_REC, VS_PACK, VS_PLAY, VS_TEST };
typedef struct {
	uint8_t state;			// VS_*
	bool talking;			// a recording is going, or is about to
	uint32_t rec_ms, max_ms;	// recording: so far, and where it ends by itself
	uint8_t level[2];		// the two inputs now, 0 .. 100 (60 dB below full to full)
	bool clip;			// an input reached full scale in this recording or test
	bool dead;			// the microphone's converter is on and sends nothing: one value, over and over
	uint16_t clicks;		// clicks taken out of what it sent in the last second (voice_deglitch)
	uint8_t pct;			// packing: how far
	uint32_t play_ms, play_total_ms;
	char play_who[TL_CALL_LEN + 8];	// "ZL1ABC-7", or "your own"
	char note[56];			// the last thing that happened, in a line ("" when nothing has)
	bool warn;			// ... and whether it went wrong
	// the last memo recorded here, kept until the next or until the radio is turned off
	bool have_last;
	uint32_t last_ms, last_bytes;
	uint8_t last_mode;		// VOICE_M_*
	char last_to[TL_CALL_LEN];
	int send_id;			// its send, as companion.h numbers them (0: none)
} voice_status_t;
void voice_status(voice_status_t *st);
bool voice_busy(void);			// recording, packing, playing or testing

// ---- Orders (any task) ----------------------------------------------------------------------------------------------
// Start recording a memo for station to. False and why (a line for the screen) when it can't: no callsign, the radio
// off, the station too slow for even a short memo, something else going
bool voice_rec_start(const char *to, char *why, size_t n);
void voice_rec_stop(void);		// the talking is over: pack it and send it
// ... or record speech for something else: when the talking is over it isn't packed, but made ready as for the codec (its
// quiet ends cut off, its level set) and given to got, on the voice task: n samples at 8 kHz, which it only borrows
typedef void (*voice_raw_fn)(const int16_t *pcm, uint32_t n);
// (and most_s seconds at the most)
bool voice_rec_raw(voice_raw_fn got, int most_s, char *why, size_t n);
void voice_cancel(void);		// whatever is going stops; a recording is thrown away
// Play a memo: file is a whole Codec2 file (copied). False: not one this radio can play, or something else is going
bool voice_play(const uint8_t *file, uint32_t len, const char *who);
bool voice_play_last(void);		// the last one recorded here
bool voice_send_last(const char *to, char *why, size_t n);	// ... sent again, to to
void voice_test(bool on);		// the microphone test: the levels in voice_status, nothing kept

// ---- The voice task's loop ------------------------------------------------------------------------------------------
// One step of whatever is going: some microphone samples in, some frames packed or unpacked, some samples out.
// False: nothing to do (wait a little before the next call)
bool voice_step(void);
// From the UI's loop: what has to be done on its task (saving the settings)
void voice_ui_poll(void);

// ---- Memos that came ------------------------------------------------------------------------------------------------
// From the radio task, for a file off the link (TL_PT_FILE: data, len). True: it was a voice memo, and it is dealt
// with (kept in voice/ on the card or in the radio's own flash, a line noted, played if that is set). False: not a
// memo; the caller keeps it as any file
bool voice_on_file(const char *src, const uint8_t *data, uint32_t len, inbox_note_fn note, void *ctx);
typedef struct {
	char name[48];			// in voice/: "00012_20261222-231405_ZL1ABC-7.c2"
	char from[TL_CALL_LEN];
	uint32_t time;			// app_time() when it came, 0: not known
	uint16_t seconds10;		// its length, tenths of a second
	uint8_t mode;			// VOICE_M_*
	bool fresh;			// came since the radio was turned on and not played yet
} voice_memo_t;
int voice_list(voice_memo_t *out, int max);	// the newest first; reads the folder
uint32_t voice_changes(void);			// counts every memo that came or went: when to list them again
int voice_fresh(void);				// how many are not played yet
// Reads memo name whole into buf (VOICE_FILE_MAX is enough). Returns its bytes, 0: not there, or not a memo
uint32_t voice_load(const char *name, uint8_t *buf, uint32_t max);
void voice_played(const char *name);		// it is no longer fresh
bool voice_delete(const char *name);
int voice_delete_all(void);			// returns how many went

// ---- The parts, for the tests ---------------------------------------------------------------------------------------
// A Codec2 file this radio can play: its header, a mode that is built in, whole frames, no longer than a memo may be.
// *mode: VOICE_M_*; *frames: how many
bool voice_c2_check(const uint8_t *file, uint32_t len, int *mode, uint32_t *frames);
void voice_c2_head(uint8_t *file, int mode);	// a file's first VOICE_HEAD bytes
// The mode for n samples (8 kHz) to a station: quality is VOICE_Q_*; fits the most bytes a file to it may hold now;
// air(bytes, ctx) the least time that many bytes are on the air to it. The best that goes out in two and a half
// times the time it took to say (or in 20 s, if that is more), the smallest when none does; a mode asked for by
// name is used when it fits, and the next smaller one that does when it doesn't. -1: even the smallest doesn't fit
int voice_pick_mode(uint8_t quality, uint32_t n, uint32_t fits, uint32_t (*air)(uint32_t bytes, void *ctx), void *ctx);
uint32_t voice_file_bytes(int mode, uint32_t n);	// a memo's bytes for n samples in a mode
// Clicks taken out of what the microphone sent, before anything else is done with it. Real T-Decks are reported to
// misread a sample now and then (about three in a thousand, in ones, twos and threes, thousands away from the sound
// around them). A sample that stands that far out from the three before it and the three after is given their
// middle value. How far is too far goes by how much those seven differ among themselves and by how far the samples
// let through just before stood out, and is never less than VOICE_CLICK_MIN: speech, and any tone below 4 kHz, comes
// through as it went in. The samples come out three later than they went in, so the first three and the last three
// of a recording don't come out at all
#define VOICE_CLICK_MIN	3000
typedef struct {
	int16_t w[7];		// the last seven in, the oldest first: the one in the middle is the one judged
	uint8_t have;
	uint32_t resid;		// how far the samples let through lately stood out: 64 times their mean
	uint32_t taken;		// clicks taken out since it was zeroed
} voice_dg_t;
// in: n samples, every step-th taken (2 for one input of the microphone's pairs). Returns the samples written
int voice_deglitch(voice_dg_t *st, const int16_t *in, int n, int step, int16_t *out);
// Two to one and one to two between the hardware's 16 kHz and the codec's 8 kHz, through one 47-tap half-band filter
#define VOICE_FIR	47
typedef struct {
	int16_t h[VOICE_FIR];
	uint8_t pos, phase;
} voice_rs_t;
// in: n samples, every step-th taken. Returns the samples written
int voice_down(voice_rs_t *st, const int16_t *in, int n, int step, int16_t *out);
int voice_up(voice_rs_t *st, const int16_t *in, int n, int16_t *out);	// writes 2 n
// A recording made ready for the codec, in place: rumble filtered out, the key's clicks and the quiet ends cut off,
// the level set. Returns the samples left; 0: nothing was heard in it
int voice_condition(int16_t *pcm, int n);
// How loud the loud parts of pcm are (what the two inputs are compared by)
uint32_t voice_loudness(const int16_t *pcm, int n);
// How many frames to unpack before the speaker starts, so it never runs dry: frames in all, a frame's length,
// and how long those unpacked so far took
uint32_t voice_play_lead(uint32_t frames, uint32_t frame_ms, uint32_t done, uint32_t done_ms);
// Whole memos, straight through (the tests' own): pcm to a file, a file to pcm. Return the bytes or samples written
uint32_t voice_encode(int mode, const int16_t *pcm, uint32_t n, uint8_t *file, uint32_t max);
uint32_t voice_decode(const uint8_t *file, uint32_t len, int16_t *pcm, uint32_t max);

#endif
