// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Bytes packed as DEFLATE has it (RFC 1951), with nothing round them: how files and mail go through a DM-32UV
#ifndef PACK_H
#define PACK_H

#include <stddef.h>
#include <stdint.h>

// dict, ndict: what both ends know the text may be like, or NULL. From malloc, *out bytes. NULL: no memory, or packed is no smaller
uint8_t *pack_bytes(const uint8_t *b, size_t n, const char *dict, size_t ndict, size_t *out);
// ... and back, most bytes at most. NULL: it is damaged, or more than that
uint8_t *pack_open(const uint8_t *b, size_t n, const char *dict, size_t ndict, size_t most, size_t *out);

#endif
