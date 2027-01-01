// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// u-blox's own protocol (UBX), as much of it as the T-Beam Supreme's MAX-M10S needs: messages made and taken out of
// what the receiver sends between its NMEA sentences, and the settings it is given. There is no UART in here, so all
// of it runs in the host tests (host/test_ublox.c).
#ifndef TB_UBLOX_H
#define TB_UBLOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UBX_KEEP 360		// of a message's payload, what is kept (a version message is 40 bytes and 30 a line)

enum { UBX_NAV = 0x01, UBX_ACK = 0x05, UBX_CFG = 0x06, UBX_MON = 0x0A };	// classes
enum { UBX_NAV_PVT = 0x07, UBX_ACK_NAK = 0x00, UBX_ACK_ACK = 0x01, UBX_CFG_VALSET = 0x8A, UBX_MON_VER = 0x04 };

// A setting by its key (u-blox's interface description, "Configuration interface"): the key's top digits say how many
// bytes its value has
typedef struct {
	uint32_t key;
	uint64_t val;
} ubx_kv_t;

// A whole message into out (8 bytes more than its payload). 0: it doesn't fit
size_t ubx_frame(uint8_t *out, size_t max, uint8_t cls, uint8_t id, const uint8_t *p, size_t n);
// Settings for the receiver's memory and, as long as its backup supply lasts, over a power-off (RAM and BBR)
size_t ubx_valset(uint8_t *out, size_t max, const ubx_kv_t *kv, size_t n);

// The receiver's bytes, one at a time. True: a whole message with a good sum has just ended: cls, id, len (its
// payload's bytes) and the first UBX_KEEP of them
typedef struct {
	uint8_t state, cls, id, a, b;
	uint16_t len, got;
	uint8_t buf[UBX_KEEP];
} ubx_rx_t;
bool ubx_feed(ubx_rx_t *r, uint8_t c);
// What a version message (UBX-MON-VER) says it is: "u-blox M10 SPG 5.10". False: it isn't one
bool ubx_version(const ubx_rx_t *r, char *out, size_t max);
// What it says of its fix and its sentences don't (UBX-NAV-PVT): how far off its place may be (two times of three it is less),
// its speed from the satellites' Doppler, and how far off that may be. False: not that message, or no fix that it stands by
typedef struct {
	uint32_t acc_mm;
	int32_t vn, ve;		// north and east, mm/s
	uint32_t v_acc;		// mm/s
} ubx_pvt_t;
bool ubx_pvt(const ubx_rx_t *r, ubx_pvt_t *out);

// What it is told, a group at a time, as one setting it doesn't know refuses all those sent with it:
extern const ubx_kv_t ubx_say[];	// RMC and GGA once a second and no other sentence yet: what gps.c goes by
extern const size_t ubx_say_n;
extern const ubx_kv_t ubx_sure[];	// UBX-NAV-PVT with them, for still.c
extern const size_t ubx_sure_n;
// SouthPAN, New Zealand's and Australia's own corrections, off its satellite (SBAS PRN 122): the settings are LINZ's
// for u-blox's generation 10 (linz.govt.nz, SouthPAN receiver configuration, u-blox)
extern const ubx_kv_t ubx_southpan[];
extern const size_t ubx_southpan_n;
extern const ubx_kv_t ubx_orbits[];	// it works the satellites' orbits out ahead by itself: a quicker fix next time
extern const size_t ubx_orbits_n;
#define UBX_KEY_BAUD 0x40520001u	// its UART's speed
#define UBX_KEY_GSA 0x209100C0u		// which satellites it has the fix from, and
#define UBX_KEY_GSV 0x209100C5u		// .. which it hears, for the GPS page: with every so many fixes

#endif
