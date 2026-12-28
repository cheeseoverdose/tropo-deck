// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A mail check-in's home station, made up for the tests: it reads and writes the frames by itself, from what Tropo Pi's guide says of
// them (its pi/README.md, "The mail format"), with nothing of the P4's own engine in it
#ifndef FAKE_HOME_H
#define FAKE_HOME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FH_MAILS 16
typedef struct { uint16_t num; uint32_t n, crc; uint8_t *b; char who[40], subject[60]; bool gone, given; uint8_t want[150], next; } fh_mail_t;
typedef struct {
	char me[10], field[10], relay[10];	// relay: "" its answers go directly
	fh_mail_t wait[FH_MAILS];		// what waits for the field
	int nwait;
	fh_mail_t got[2 * FH_MAILS];		// what has come from it
	int ngot;
	char results[200];			// JSON, as it goes into its list
	int held, most;				// emails it holds back; pieces in a turn at the most
	bool deaf;				// it answers nobody
	// the check-in
	bool on, listed, bye, theirs_all;
	uint16_t id;
	uint8_t turn;
	int calls, turns, byes;
	uint8_t part[40][240];
	int part_n[40], parts;
	uint64_t part_have;
	fh_mail_t in[12];
	int nin;
	char hello[2048];			// the last one's JSON
	uint8_t out[64][300];			// its answer
	int out_n[64], nout, at;
	bool heard_direct;
} fh_t;
void fh_init(fh_t *h, const char *me, const char *field);
void fh_put(fh_t *h, uint16_t num, const uint8_t *b, uint32_t n, const char *who, const char *subject);	// one more that waits
void fh_hear(fh_t *h, const uint8_t *frame, int n);
void fh_quiet(fh_t *h);				// the field's turn is over, though its last frame wasn't heard
int fh_say(fh_t *h, uint8_t frame[300]);	// the next frame of its answer; 0: there is none
const fh_mail_t *fh_got(const fh_t *h, uint16_t num);
void fh_free(fh_t *h);

#endif
