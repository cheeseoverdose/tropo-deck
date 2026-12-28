// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "webfix.h"
#include <string.h>

#define TEXT_WAS 0x48000000u		// where it was linked to be (browser/p4/web.ld)
#define DATA_WAS 0x4C000000u

bool web_whole(const web_head_t *h, size_t n)
{
	if (n < sizeof(*h) || memcmp(h->magic, "TWEB", 4) || h->form != 2)
		return false;
	const uint64_t all = (uint64_t)sizeof(*h) + h->text + h->data + h->fixes + h->fonts;
	return all <= n && h->text > 0 && h->entry < h->text && !(h->text & 3) && !(h->data & 3) && !(h->fixes & 3) && h->zeros < 64u << 20;
}

bool web_fix(const web_head_t *h, uint8_t *text, uint32_t text_at, uint8_t *data, uint32_t data_at)
{
	if ((text_at | data_at) & (WEB_PAGE - 1))
		return false;
	const uint32_t dt = text_at - TEXT_WAS, dd = data_at - DATA_WAS;
	// by how much each list's go up: an upper half in the code of an address in the code, or of one in the data; the same as a
	// distance from where it stands; and whole addresses, in the constants, and in what is written
	const uint32_t by[7] = { dt, dd, dd - dt, dt, dd, dt, dd };
	const uint8_t *p = (const uint8_t *)(h + 1) + h->text + h->data, *const end = p + h->fixes;
	for (int k = 0; k < 7; k++) {
		uint32_t n, len;
		if (end - p < 8)
			return false;
		memcpy(&n, p, 4);
		memcpy(&len, p + 4, 4);
		p += 8;
		if (len > (size_t)(end - p))
			return false;
		const uint8_t *const stop = p + len;
		uint8_t *const part = k < 5 ? text : data;
		const uint32_t room = k < 5 ? h->text : h->data;
		uint32_t at = 0;
		for (; n; n--) {	// each is so many half words after the one before: seven bits at a time, the least first
			uint32_t d = 0;
			int s = 0;
			do {
				if (p >= stop || s > 28)
					return false;
				d |= (uint32_t)(*p & 127) << s;
				s += 7;
			} while (*p++ & 128);
			at += d * 2;
			if (at > room - 4 || at < d)
				return false;
			uint32_t w;
			memcpy(&w, part + at, 4);
			w += by[k];
			memcpy(part + at, &w, 4);
		}
		p = stop + (4 - len % 4) % 4;
	}
	return true;
}
