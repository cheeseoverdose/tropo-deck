// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// New firmware from a tablet (renew.h). What is the chip's own in it is behind hw.h (hw_prog.c), so all of this runs in the host tests. cable.c calls it from
// whichever task the tablet's request came on, one at a time; the main loop has only renew_poll.
#include "renew.h"
#include "app.h"
#include "cable.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>

#define SECTOR 4096u
#define BLOCK 65536u			// the chip erases so much in the time that it takes over three sectors
#define TRIAL_MS 600000u		// a program that has run for so long is good, tablet or not
#define SEEN_MS 5000u			// ... and one that a tablet talks to, after this long

static struct {
	uint32_t size, got, clean;	// (clean: as far as its room has been emptied)
	uint8_t id[RENEW_ID];
} in;
static uint32_t room, layout, restart_ms;
static volatile bool restarts;
static bool trial;
static int said = -1;

void renew_init(void)
{
	room = hw_prog_room();
	layout = hw_prog_layout();
	trial = hw_prog_trial();
}

void renew_view(renew_t *v)
{
	memset(v, 0, sizeof(*v));
	v->room = room;
	v->layout = layout;
	v->size = in.size;
	v->got = in.got;
	memcpy(v->id, in.id, RENEW_ID);
	v->trial = trial;
}

void renew_drop(void)
{
	if (!restarts)
		memset(&in, 0, sizeof(in));
}

static void good(void)
{
	if (trial)
		hw_prog_good();
	trial = false;
}

const char *renew_begin(const uint8_t id[RENEW_ID], uint32_t size, uint32_t want, const char *board)
{
	if (!room)
		return "This radio has no room for a second firmware yet. Install once by the cable";
	if (strcmp(board, board_name()) != 0)
		return "That is firmware for another radio";
	if (want != layout)
		return "This firmware arranges the radio's memory in another way. Install it once by the cable";
	if (size < 1024u || size > room)
		return "This firmware is too large for the radio";
	if (restarts)
		return "The radio is restarting";
	good();				// (the one that runs answers: it is the one to go back to from now on)
	if (in.size != size || memcmp(in.id, id, RENEW_ID) != 0) {
		memset(&in, 0, sizeof(in));
		in.size = size;
		memcpy(in.id, id, RENEW_ID);
	}
	return NULL;
}

const char *renew_data(uint32_t at, const uint8_t *p, size_t n)
{
	if (!in.size || restarts)
		return "No firmware is on its way";
	if (at != in.got || n == 0 || n > in.size - in.got)
		return NULL;
	while (in.clean < at + n) {
		uint32_t k = in.clean & (BLOCK - 1u) ? SECTOR : BLOCK;
		const uint32_t end = (room + SECTOR - 1u) & ~(SECTOR - 1u);
		if (k > end - in.clean)
			k = SECTOR;
		if (!hw_prog_erase(in.clean, k))
			return "The radio's memory couldn't be written";
		in.clean += k;
	}
	if (!hw_prog_write(at, p, (uint32_t)n))
		return "The radio's memory couldn't be written";
	in.got += (uint32_t)n;
	return NULL;
}

const char *renew_end(void)
{
	if (restarts)
		return NULL;			// (asked twice: the answer got lost)
	if (!in.size || in.got != in.size)
		return "Not all of the firmware has come";
	if (!hw_prog_next()) {
		renew_drop();
		return "The firmware came damaged. Nothing was changed. Try again";
	}
	restart_ms = hw_ms();
	restarts = true;
	return NULL;
}

void renew_poll(void)
{
	const uint32_t now = hw_ms();
	if (trial && ((cable_there() && now > SEEN_MS) || now > TRIAL_MS))
		good();
	const int pct = restarts ? 101 : in.size ? (int)((uint64_t)in.got * 100u / in.size) / 10 * 10 : -1;
	if (pct != said) {
		said = pct;
		char b[48];
		snprintf(b, sizeof(b), restarts ? "New firmware: restarting" : "New firmware: %d %%", pct);
		if (pct >= 0)
			board_say(b);
	}
	if (restarts && now - restart_ms > 1500u)
		app_restart();
}
