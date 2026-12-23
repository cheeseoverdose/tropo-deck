// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "keyer.h"

enum { K_IDLE, K_MARK, K_GAP };

bool keyer_step(keyer_t *k, bool mode_b, bool dot, bool dash, uint32_t now, unsigned wpm)
{
	bool in[2] = { dot, dash };
	uint32_t unit = 1200u / (wpm ? wpm : 1u);
	if (k->st != K_IDLE)
		for (int i = 0; i < 2; i++) {
			// the other paddle: a new touch counts in both modes; in B, being held during the mark does too
			bool other = i != (k->dash ? 1 : 0);
			if ((in[i] && !k->was[i]) || (mode_b && other && in[i] && k->st == K_MARK))
				k->mem[i] = true;
		}
	k->was[0] = dot;
	k->was[1] = dash;
	if (k->st == K_MARK && (int32_t)(now - k->until) >= 0) {
		k->st = K_GAP;
		k->until += unit;
	}
	if (k->st == K_GAP && (int32_t)(now - k->until) < 0)
		return false;
	if (k->st == K_MARK)
		return true;
	// between marks: the other one first, if it is wanted
	int last = k->dash ? 1 : 0, next = -1;
	uint32_t from = k->st == K_GAP ? k->until : now;
	if (k->st == K_GAP && (in[!last] || k->mem[!last]))
		next = !last;
	else if (in[last] || k->mem[last])
		next = last;
	else if (in[!last])
		next = !last;
	if (next < 0) {
		k->st = K_IDLE;
		k->mem[0] = k->mem[1] = false;
		return false;
	}
	k->mem[next] = false;
	k->dash = next == 1;
	k->st = K_MARK;
	if (now - from > unit)		// called late: from now, not from when it should have been
		from = now;
	k->until = from + (next ? 3u : 1u) * unit;
	return true;
}
