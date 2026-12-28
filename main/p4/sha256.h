// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// SHA-256 (FIPS 180-4), a piece at a time
#ifndef SHA256_H
#define SHA256_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t h[8];
	uint64_t n;		// bytes so far
	uint8_t b[64];		// ... of them those that aren't in h yet
} sha256_t;
void sha256_begin(sha256_t *s);
void sha256_add(sha256_t *s, const void *p, size_t n);
void sha256_end(sha256_t *s, uint8_t sum[32]);
bool sha256_hex(const char *t, uint8_t sum[32]);	// 64 figures of it as text. False: that isn't one

#endif
