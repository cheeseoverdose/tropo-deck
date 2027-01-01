// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// The radio on a computer: the real link (tl_link) with nothing on the air; tests hand it frames directly
#include "app.h"
#include <string.h>
#include <stdio.h>

radio_state_t R;
tl_link_t LINK;

static void deliver_cb(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		       uint8_t level, int rssi)
{
	(void)ctx;
	aprs_on_deliver(src, dst, ptype, data, len, level, rssi);
}
static void status_cb(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)ctx;
	aprs_on_status(handle, state, done, total, level);
}
static uint32_t rand_cb(void *ctx) { (void)ctx; return hw_rand(); }

void radio_start(void)
{
	memset(&R, 0, sizeof(R));
	tl_cfg_t c = { .top = S.top, .calling = S.calling, .deliver = deliver_cb, .status = status_cb, .rand32 = rand_cb };
	app_mycall(c.mycall);
	tl_link_init(&LINK, &c);
	R.present = true;
	R.noise = -121;
	R.last_level = TL_L_SHARED;
}
void radio_reconfigure(void)
{
	char call[TL_CALL_LEN];
	app_mycall(call);
	tl_link_set_call(&LINK, call);
	tl_link_set_levels(&LINK, S.calling, S.top);
}
int radio_send(const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable)
{
	return tl_link_send(&LINK, dst, ptype, data, len, reliable, hw_ms());
}

// WSPR: the job is kept for a test to look at; nothing is sent
wspr_job_t sim_wspr_job;
int sim_wspr_jobs;
bool sim_wspr_refuse;
bool radio_wspr(const wspr_job_t *job)
{
	if (sim_wspr_refuse || R.wspr_sym)
		return false;
	sim_wspr_job = *job;
	sim_wspr_jobs++;
	return true;
}
void radio_wspr_cancel(void) {}

#if KD_TDP4
// Held off for the DM-32UV's app, and then off its antenna
static bool parked;
void radio_park(bool on)
{
	parked = on;
	R.state = on || !S.radio_on ? RADIO_OFF : RADIO_IDLE;
}
bool radio_parked(void) { return parked; }
static bool sleeping;
void radio_sleep(void)
{
	sleeping = true;
	radio_park(true);
}
bool radio_asleep(void) { return sleeping; }
bool radio_guarded(void) { return parked || !S.radio_on; }

// SSTV: the same
sstv_job_t sim_tv_job;
int sim_tv_jobs;
bool radio_sstv(const sstv_job_t *job)
{
	if (R.tv == TV_WAITING || R.tv == TV_SENDING || R.wspr_sym || !R.present)
		return false;
	sim_tv_job = *job;
	sim_tv_jobs++;
	R.tv = TV_WAITING;
	R.tv_line = 0;
	return true;
}
void radio_sstv_cancel(void)
{
	if (R.tv == TV_WAITING || R.tv == TV_SENDING)
		R.tv = TV_STOPPED;
}
#endif
