// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// One connection to a web site: found by its name, called, and made private with TLS (mbedTLS, which ESP-IDF comes with).
// webnet.c says who may be called and what is said. All of these wait, for as long as they are told to at the most: they
// are for the tasks that have nothing else to do
#ifndef WEBWIRE_H
#define WEBWIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WIRE_OK, WIRE_STOPPED, WIRE_NO_HOST, WIRE_NO_ANSWER, WIRE_REFUSED, WIRE_LOST, WIRE_QUIET, WIRE_TLS, WIRE_NO_MEMORY };
// What can be the matter with the certificate a site shows
enum { WRONG_OLD = 1, WRONG_EARLY = 2, WRONG_NAME = 4, WRONG_UNKNOWN = 8, WRONG_WEAK = 16, WRONG_OTHER = 32 };

typedef struct wire {
	int s;				// the socket; below 0: none
	void *tls;			// what mbedTLS keeps, on a private one
	uint32_t wrong;			// WRONG_*, 0: nothing
	uint8_t print[32];		// the certificate's own mark (SHA-256)
	char by[64];			// who vouches for it,
	char owner[64];			// ... whose it is,
	int64_t until;			// ... and how long, seconds since 1970
	bool (*stop)(void *arg);	// asked all the while: it isn't wanted any more
	void *arg;
	uint32_t above;			// (while a certificate is looked at)
} wire_t;

bool wire_ready(void);			// once, before the first of them. False: there is no memory for it
int wire_find(const char *host, uint32_t *ip, int max);	// its addresses (IPv4, the first figure highest). How many there are
int wire_dial(wire_t *w, uint32_t ip, uint16_t port, uint32_t ms);
int wire_secure(wire_t *w, const char *host, uint32_t ms);	// WIRE_OK: private, but look at wrong before anything is said
int wire_send(wire_t *w, const void *b, size_t n, uint32_t ms);
int wire_take(wire_t *w, void *b, size_t n, uint32_t ms, int *got);	// got 0 with WIRE_OK: it was closed from there
void wire_close(wire_t *w);

#ifndef ESP_PLATFORM			// for the tests
extern const char *wire_roots;		// the file with those who are trusted
extern int (*wire_try_find)(const char *host, uint32_t *ip, int max);	// where the sites are said to be,
extern void (*wire_try_dial)(uint32_t *ip, uint16_t *port);		// ... and where they are
#endif

#endif
