// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// HTTP/1.1 as one who asks speaks it (RFC 9110, 9112): what is sent, and what comes back taken apart as it arrives, in
// whatever bits it does. Nothing of a network is in it, so that it can be tried on a computer with answers made up, cut
// short and spoilt (host/test_http.c). webnet.c has the connections
#ifndef HTTPC_H
#define HTTPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- An address ----------------------------------------------------------------------------------------------------
typedef struct {
	bool https;
	char host[256];			// in small letters; without the brackets when it is an address of version 6
	uint16_t port;
	const char *path;		// from the first stroke or question mark on, in the text it was read from; "" when there is none
} httpc_url_t;
bool httpc_url(const char *s, httpc_url_t *u);	// false: it isn't one, or not http or https

// ---- What is asked -------------------------------------------------------------------------------------------------
typedef struct {
	const char *agent;
	const char *head;		// lines of its own, each ended by \r\n; those that are this file's to say are left out
	bool post;
	const char *type;		// what is posted is
	uint32_t body_n;
} httpc_ask_t;
char *httpc_request(const httpc_url_t *u, const httpc_ask_t *a, size_t *n);	// to be freed; what is posted comes after it

// ---- What comes back -----------------------------------------------------------------------------------------------
enum { HC_MORE, HC_HEAD, HC_BODY, HC_END, HC_BAD };
#define HC_OUT 32768			// (a power of two: what is unpacked refers back this far)
typedef struct {
	int status;
	char *head;			// its lines, each ended by a 0, the last by two
	const uint8_t *b;		// with HC_BODY
	size_t n;
	bool keep;			// after HC_END: the same connection can be asked again
	const char *why;		// after HC_BAD
	// its own
	uint8_t at;
	bool chunked, sized, packed, unpacked, zlib, more_in;
	uint64_t left;
	char *line;
	size_t line_n, line_room, head_n, head_room;
	int lines, early;
	uint8_t gz, gz_flags;		// where it is in what goes before what gzip packs
	uint16_t gz_n;
	void *unz;
	uint8_t *out;
	size_t out_at;
} httpc_t;
void httpc_begin(httpc_t *h);
// The next of what is in the n bytes at *b, which are moved on past it. HC_MORE: that was all of them
int httpc_next(httpc_t *h, const uint8_t **b, size_t *n);
int httpc_closed(httpc_t *h);		// the connection was closed: HC_END, if that is how it ends, or HC_BAD
void httpc_end(httpc_t *h);		// what it holds is given back
const char *httpc_header(const httpc_t *h, const char *name);	// what one of its lines says, or NULL

#endif
