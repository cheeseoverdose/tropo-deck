// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Bytes packed with DEFLATE (pack.h), by zlib
#include "pack.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

uint8_t *pack_bytes(const uint8_t *b, size_t n, const char *dict, size_t ndict, size_t *out)
{
	z_stream *z = calloc(1, sizeof(*z));
	uint8_t *o = n ? malloc(n) : NULL;
	bool ok = false;
	*out = 0;
	if (z && o && deflateInit2(z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
		ok = !ndict || deflateSetDictionary(z, (const Bytef *)dict, (uInt)ndict) == Z_OK;
		z->next_in = (z_const Bytef *)b;
		z->avail_in = (uInt)n;
		z->next_out = o;
		z->avail_out = (uInt)(n - 1);		// (it isn't worth it unless it is smaller)
		ok = ok && deflate(z, Z_FINISH) == Z_STREAM_END;
		*out = z->total_out;
		(void)deflateEnd(z);
	}
	free(z);
	if (!ok) {
		free(o);
		o = NULL;
	}
	return o;
}

uint8_t *pack_open(const uint8_t *b, size_t n, const char *dict, size_t ndict, size_t most, size_t *out)
{
	z_stream *z = calloc(1, sizeof(*z));
	size_t room = n * 4 + 256 < most ? n * 4 + 256 : most;
	uint8_t *o = malloc(room + 1);
	bool ok = false;
	*out = 0;
	if (z && o && inflateInit2(z, -15) == Z_OK) {
		ok = !ndict || inflateSetDictionary(z, (const Bytef *)dict, (uInt)ndict) == Z_OK;
		z->next_in = (z_const Bytef *)b;
		z->avail_in = (uInt)n;
		while (ok) {
			z->next_out = o + z->total_out;
			z->avail_out = (uInt)(room - z->total_out);
			const int r = inflate(z, Z_NO_FLUSH);
			if (r == Z_STREAM_END)
				break;
			ok = r == Z_OK && z->avail_in + (z->avail_out == 0) && (z->avail_out || room < most);
			if (ok && !z->avail_out) {	// more room
				const size_t more = room * 2 < most ? room * 2 : most;
				uint8_t *g = realloc(o, more + 1);
				ok = g != NULL;
				o = g ? g : o;
				room = g ? more : room;
			}
		}
		*out = z->total_out;
		(void)inflateEnd(z);
	}
	free(z);
	if (!ok) {
		free(o);
		return NULL;
	}
	o[*out] = 0;		// (a text ends there)
	return o;
}
