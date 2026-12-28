// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// An email as it goes over the radio between a field station and its home station: Tropo Pi's own format (its pi/README.md, "The mail
// format"; mail_format.py), so that a Pi at home and a P4 in the field read each other's. One block of bytes, numbers big endian:
//
//   "M1", u16 n, n bytes      the header's lines and the text, packed with DEFLATE and a dictionary that both ends have: "From: Name
//                             <address>", "To: address, address", "Subject: ..", "Date: <unix seconds>", "More: <letters still at
//                             home>", "Approve: 1", "Note: .." (something that didn't come with it), an empty line, the text
//   u8 count, then each:      what is attached: u8 kind ("P" a photo, WebP; "F" any other file, packed with DEFLATE), u8 n and its
//                             name, u16 n and its bytes
//
// Nothing is encrypted: anyone who hears it can read it with this
#ifndef MAILFMT_H
#define MAILFMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MF_PIECE	232		// bytes of an email in one frame of a check-in
#define MF_AX25		16		// ... and what goes before them: two callsigns, the control byte and the protocol's,
#define MF_HEAD		10		// the check-in's own head,
#define MF_NUMBER	4		// which piece of which email
#define MF_TEXT		1500		// letters of a text that go at once
#define MF_FILE		(5 * 1024)	// a file as it travels
#define MF_NAME		60		// bytes of a name
#define MF_EMAIL	(32 * 1024)	// one of more bytes than this isn't believed
#define MF_EMAIL_MS	60000u		// one email on the air, all told
#define MF_ATTS		8		// attached to one, that are kept
#define MF_TO		10		// addresses that one goes to
#define MF_ADDRESS	80
#define MF_SUBJECT	124
#define MF_UNIX		946684800u	// seconds from 1970 to 2000, where the P4's clock begins

typedef struct { bool photo; char name[MF_NAME + 1]; const uint8_t *b; uint32_t n; } mf_att_t;
typedef struct {
	char from[160], to[420], subject[2 * MF_SUBJECT];	// UTF-8, as they are written there; to: commas between
	uint32_t date;			// seconds since 1970, 0 not known
	uint32_t more;			// letters of the text that are still at home
	bool approve;
	char notes[400];		// a line each
	const char *text;
	mf_att_t att[MF_ATTS];
	int natt, left_out;		// left_out: attached as well, and there was no room for them here
} mf_t;

// From malloc, *n bytes. NULL: no memory, or something in it is too big
uint8_t *mf_pack(const mf_t *e, uint32_t *n);
// What is in one. NULL: it is right, and e->text is from malloc, whose bytes the attachments' are stays the caller's; or why it isn't
const char *mf_open(const uint8_t *b, uint32_t n, mf_t *e);

// A file as it travels, and back
uint8_t *mf_pack_file(const uint8_t *b, size_t n, uint32_t *out);
uint8_t *mf_open_file(const uint8_t *b, size_t n, size_t most, size_t *out);

// Time on the air as packets of 1200 baud: a frame's, by its bytes without the check sum; an email's, in its pieces; and about how many
// bytes of one go in a time
uint32_t mf_frame_ms(int bytes);
uint32_t mf_air_ms(uint32_t bytes);
uint32_t mf_room(uint32_t ms);
static inline int mf_pieces(uint32_t bytes) { return bytes <= MF_PIECE ? 1 : (int)((bytes + MF_PIECE - 1) / MF_PIECE); }

// One address by itself in small letters, from as it was typed or "Name <address>". False: it isn't one
bool mf_address(char out[MF_ADDRESS], const char *t);
// Those of a line of them, commas (or ; or spaces) between, each once, with ", " between. How many; 0: there is none, or bad has the
// first that isn't one, or there are more than MF_TO of them
int mf_addresses(char *out, size_t max, const char *t, char bad[MF_ADDRESS]);
// "Name <address>" into its two; without a name both are the address
void mf_who(const char *from, char *name, size_t nname, char *address, size_t naddress);

#endif
