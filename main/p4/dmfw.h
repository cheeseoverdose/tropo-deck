// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32's app: Tropo for the radio. Builds of it are fetched from where they are released, or taken out of inbox/, looked over, and
// kept here; and one of them is put on the radio down its cable (dm32_fw.c), once its codeplug has been kept. dmfw.c has the builds and
// what is done with them, dmfwscr.c the page. Everything here is for the screens' task
#ifndef DMFW_H
#define DMFW_H

#include "dmapp.h"

// ---- Builds that are here, the newest first ----------------------------------------------------------------------------------
#define FB_KEEP		3
typedef struct {
	char git[9];			// the commit it is made from: what the radio says when it runs
	bool file;			// it came out of inbox/
	uint32_t utc;			// when that commit was made: seconds since 2000; 0 not known
	uint32_t bytes;
	uint8_t sum[32];		// its SHA-256
	char subject[96];		// what that commit says it is
} fb_t;
int fb_count(void);
bool fb_at(int i, fb_t *b);
bool fb_get(const char *git, fb_t *b);
void fb_delete(const char *git);
bool fb_same(const char *a, const char *b);	// two commits, one of them perhaps cut shorter

// ---- What is being done, or how the last ended ----------------------------------------------------------------------------------
enum { FJ_NONE, FJ_FETCH, FJ_TAKE, FJ_INSTALL, FJ_RESTART, FJ_CODEC, FJ_UPDATE };
typedef struct {
	uint8_t what;			// FJ_*
	bool going, ok, warn;		// warn: it is done, and there is something to be seen to
	bool can_stop, quiet;		// quiet: the radio doesn't answer at the moment
	int done, of;
	const char *unit;		// what those are
	const char *step;
	char git[9];			// the build that goes in
	char say[260];
} fw_job_t;
const fw_job_t *fw_job(void);
void fw_said(void);			// it has been read
// NULL: it has begun; or why not
const char *fw_fetch(void);		// the newest there is, if it isn't here
const char *fw_take(const char *name);	// one out of inbox/, by its .bin's name
const char *fw_install(const char *git);
const char *fw_restart(void);		// a radio that waits is started as it is
void fw_stop(void);

const char *fw_can(void);		// NULL: the radio on the cable can be given one; or why not
bool fw_waits(void);			// ... it waits in the middle of one,
bool fw_half(char git[9]);		// and this is the one that was going on to it, as far as is known
// In its update mode, for a radio that doesn't start: with its codec, as that is wiped too (hrcodec.h). A copy of it is kept here when Tropo
// is put on a radio that has one; or it is taken out of its maker's firmware file
typedef struct { uint32_t n, check; unsigned tag; bool radio; char name[40]; } fw_codec_t;	// radio: a radio had it; else it was in that file
bool fw_codec(fw_codec_t *c);		// there is one here
const char *fw_codec_take(const char *name);	// out of that file, in inbox/
const char *fw_update(const char *git);
const char *fw_update_can(void);
int fw_keys(void);			// the radio is waited for, to be switched on so: how often it had to be begun with again. Below 0: it isn't
bool fw_empty(void);			// a radio was left without a whole program
uint32_t fw_looked(bool *newest);	// when it was last looked for a newer one (app_time), 0 never; the newest there is was here then
bool fw_holds(void);			// the port has to stay on

#endif
