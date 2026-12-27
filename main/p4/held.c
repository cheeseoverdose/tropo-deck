// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "held.h"
#include "draw.h"
#include <math.h>

#define FLAT	0.40f			// less of gravity than this along the screen: it lies within some 24 degrees of flat
#define SURE	33.0f			// degrees to either side of a way up that count as it: 12 past the diagonal between two
#define STAYS	330u			// ms

int held_feel(held_t *h, const float a[3], uint32_t ms)
{
	const float along = sqrtf(a[0] * a[0] + a[1] * a[1]), all = sqrtf(along * along + a[2] * a[2]);
	if (!(all > 0.6f && all < 1.5f))
		return h->way;			// knocked, or falling: this one says nothing
	int to = h->way;
	h->felt = 255;
	if (along > FLAT * all) {
		const float up = atan2f(a[1], a[0]) * 57.29578f;	// how far round to its left the screen's own up is from the real one
		if (fabsf(up) < SURE)
			to = h->felt = D_UP;
		else if (fabsf(up - 90) < SURE)
			to = h->felt = D_RIGHT;	// its left edge is the highest: its top points to your right
		else if (fabsf(up + 90) < SURE)
			to = h->felt = D_LEFT;
	}
	if (to == h->way) {
		h->next = 255;
	} else if (to != h->next) {
		h->next = (uint8_t)to;
		h->since = ms;
	} else if (ms - h->since >= STAYS) {
		h->way = (uint8_t)to;
		h->next = 255;
	}
	return h->way;
}

