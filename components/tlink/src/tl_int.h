// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What tl_link.c and tl_relay.c share and nobody else needs
#ifndef TL_INT_H
#define TL_INT_H

#include <stdbool.h>
#include <stdint.h>
#include "tl_link.h"
#include "tl_rs.h"

// (nothing is ever waited for as long as an hour: a moment farther off was weeks ago, on a clock that turns over, or never)
static inline bool at_or_after(uint32_t a, uint32_t b) { return b - a - 1u >= 3600000u; }
static inline uint32_t ms_of_us(uint32_t us) { return (us + 999u) / 1000u; }
static inline uint32_t later_of(uint32_t a, uint32_t b) { return at_or_after(a, b) ? a : b; }

static inline void cpy(char *d, const char *s)
{
	unsigned n = 0;
	while (n < TL_CALL_LEN - 1 && s[n]) {
		d[n] = s[n];
		n++;
	}
	d[n] = 0;
}

static inline uint32_t rnd(const tl_link_t *L, uint32_t lo, uint32_t hi)
{
	uint32_t r = L->cfg.rand32 ? L->cfg.rand32(L->cfg.ctx) : 12345u;
	return lo + (hi > lo ? r % (hi - lo) : 0);
}

// Byte 15 of a DATA burst's header: 1 and how many KB of its message are still to come after it (0: its sender doesn't say). It is put
// in here, so that tl_frame.c stays the DM-32UV's too: that sends 0, and reads past it
#define HDR_REST 15
static inline uint8_t rest_of(uint32_t bytes) { return (uint8_t)(1u + (bytes < 253u * 1024u ? (bytes + 1023u) / 1024u : 254u)); }
static inline void put_rest(uint8_t hdr[TL_HDR_LEN], uint8_t rest)
{
	hdr[HDR_REST] = rest;
	tl_rs_encode(hdr, TL_HDR_INFO, hdr + TL_HDR_INFO, TL_HDR_PAR);
}
// Whether there is more of it. (By one that doesn't say: perhaps, when its blocks are as long as they can be. A last one by itself is only as
// long as it has to be)
static inline bool goes_on(uint8_t rest, const tl_hdr_t *h) { return rest ? rest > 1u : h->blen == tl_levels[h->level].max_blen; }
// Whether all of a burst's n blocks are in an ACK's bitmap
static inline bool all_of(uint16_t bitmap, unsigned n) { return !(((1u << n) - 1u) & ~(uint32_t)bitmap); }

static inline uint32_t hdr_ms(const tl_link_t *L) { return ms_of_us(tl_hdr_airtime_us(L->cfg.calling)); }

#endif
