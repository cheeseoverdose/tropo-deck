// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's own store of satellites and the command it is reached by, from Tropo's source, behind its own frames on standard
// input and output: what test_dm32 gives satellites to, as Tropo's tests/host/sim/navSim.c is what it reads a track from. Its
// screens are made up: a start or a stop that is asked for is done at the next turn. With T a checkout of Tropo's source:
//
//   gcc -std=gnu99 -g -I$T/core -I$T/drivers -I$T/hal -I$T/tests/host '-D__attribute__(x)=' -DCONFIG_SATELLITE_TLE=1 \
//     -DCONFIG_SATELLITE_HOST_TRACK=1 -o satSim sat_sim.c $T/core/debuglink/debuglink_satellite.c $T/core/debuglink/dl_frame.c \
//     $T/core/satellite/store.c $T/core/satellite/orbit.c $T/core/satellite/frequency.c $T/core/storage/storage.c \
//     $T/tests/host/sim/sim_flash.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include "board.h"
#include "storage/storage.h"
#include "debuglink/debuglink.h"
#include "debuglink/debuglink_proto.h"
#include "debuglink/dl_frame.h"
#include "satellite/channels.h"
#include "satellite/frequency.h"
#include "satellite/store.h"
#include "satellite/host_track.h"
#include "sim/sim_flash.h"

void storage_lock(void) { }
void storage_unlock(void) { }
void storage_quick_lock(void) { }
void storage_quick_unlock(void) { }
static uint32_t now = 1000;
uint32_t hal_millis(void) { return now; }

static band_t bands[2] = { { .lo_hz = 136000000u, .hi_hz = 174000000u, .tx = true }, { .lo_hz = 400000000u, .hi_hz = 480000000u, .tx = true } };
static const hal_flash_map_t map = {
	.settings_addr = 0x01000u, .settings_size = 0x02000u, .journal_addr = 0x03000u,
	.openfw_eeprom = 0, .openfw_flash = 0x08000u, .openfw_end = 0x10000u,
	.satellite_addr = 0x10000u, .satellite_size = 0x03000u,
};
const board_t board = { .name = "sat-sim", .bands = bands, .band_count = 2u, .flash = &sim_flash };
bool satellite_channels_sync(void) { return true; }
bool satellite_channels_sync_schedule(void) { return true; }
satellite_channels_sync_status_t satellite_channels_sync_status(void) { return 0; }

static int asked = -1;			// -1 nothing; 0 a stop; 1 and up: a start of that one
static bool on;
static unsigned at;
void satellite_host_track(bool enabled, uint8_t record_index) { asked = enabled ? 1 + record_index : 0; }
static void say(void)
{
	fprintf(stderr, "satSim: %u in it:", satellite_store_count());
	for (uint8_t i = 0; i < satellite_store_count(); i++) {
		satellite_record_t r;
		satellite_frequency_profile_t f = { 0 };
		if (!satellite_store_get(i, &r))
			continue;
		(void)satellite_store_profile_get(r.catalog_id, &f);
		fprintf(stderr, " %s (%u, %u/%u, %u)", r.name, (unsigned)r.catalog_id, (unsigned)f.rx_hz, (unsigned)f.tx_hz, f.tx_tone_tenths);
	}
	fprintf(stderr, "\n");
}

static size_t handler(uint8_t cmd, const uint8_t *req, uint16_t len, uint8_t *out, size_t cap)
{
	out[0] = DL_ST_OK;
	switch (cmd) {
	case DL_CMD_PING:
		memcpy(out + 1, req, len);
		return 1u + len;
	case DL_CMD_VERSION:
		return 1u + (size_t)snprintf((char *)out + 1, cap - 1, "proto=1\nview=6\nboard=sat-sim\nfeatures=FM,SATELLITE_TLE,SATELLITE_HOST_TRACK\n");
	case DL_CMD_GET_VIEW:
		memset(out + 1, 0, 5);
		return 6u + (size_t)snprintf((char *)out + 6, cap - 6, "section=core\nview=6\nstate=idle\nmode=fm\nsatellite.tracking=%u\n"
					     "satellite.index=%u\nsatellite.status=%u\nrx_hz=145000000\ntx_hz=145000000\n", on, at, on ? 2u : 0u);
	case DL_CMD_SATELLITE: {
		const size_t n = debuglink_cmd_satellite(req, len, out, cap);
		if (len && req[0] == 4 && out[0] == DL_ST_OK)
			say();
		return n;
	}
	default:
		out[0] = DL_ST_UNKNOWN_CMD;
		return 1;
	}
}

static void put(const uint8_t *b, size_t n) { (void)!write(1, b, n); }

int main(void)
{
	sim_flash_create(0x13000u, &map);
	if (!storage_init())
		return 1;
	static dl_parser_t p;
	static uint8_t reply[DL_HDR + DL_REPLY_MAX + 2u];
	dl_parser_init(&p);
	uint8_t buf[256];
	fprintf(stderr, "satSim: ready, available %d\n", satellite_store_available());
	for (;;) {
		struct pollfd pf = { 0, POLLIN, 0 };
		if (poll(&pf, 1, 50) < 0)
			return 1;
		now += 50u;
		if (asked >= 0) {
			on = asked > 0;
			at = on ? (unsigned)asked - 1u : 0u;
			asked = -1;
		}
		if (!(pf.revents & (POLLIN | POLLHUP)))
			continue;
		const ssize_t n = read(0, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (size_t i = 0; i < (size_t)n;) {
			const size_t took = dl_parser_feed(&p, buf + i, (size_t)n - i, now, handler, put, reply);
			i += took ? took : 1;
		}
	}
	fprintf(stderr, "satSim: %u frames, %u bits programmed where they were not erased\n", (unsigned)p.frames, (unsigned)sim_flash_violations());
	return 0;
}
