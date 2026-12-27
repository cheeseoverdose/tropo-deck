// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The DM-32UV's debug link from the computer's side (dm32_link.h): frames, their check, a request and its answer
#include "dm32_link.h"
#include <string.h>

#define GAP_MS 60u			// a frame doesn't follow a line that wasn't one sooner than this

uint16_t dl_crc16(const uint8_t *p, size_t n)	// CRC-16/CCITT-FALSE: 0x29B1 for "123456789"
{
	uint16_t c = 0xFFFF;
	while (n--) {
		c ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
	}
	return c;
}

int dl_frame(uint8_t *out, uint8_t cmd, uint8_t seq, const uint8_t *payload, int n)
{
	out[0] = 0xA5;
	out[1] = 0x5A;
	out[2] = cmd;
	out[3] = seq;
	dl_p16(out + 4, (uint16_t)n);
	if (n)
		memcpy(out + 6, payload, (size_t)n);
	dl_p16(out + 6 + n, dl_crc16(out + 2, (size_t)n + 4));
	return n + 8;
}

const char *dl_status_text(int st)
{
	switch (st) {
	case DL_OK: return "ok";
	case DL_UNKNOWN: return "unknown command";
	case DL_BAD_ARG: return "bad argument";
	case DL_BUSY: return "busy";
	case DL_UNAVAILABLE: return "unavailable";
	case DL_BAD_CRC: return "bad check";
	case DL_TOO_LONG: return "too long";
	case DL_REFUSED: return "refused";
	case DL_NO_ANSWER: return "no answer";
	case DL_GONE: return "no cable";
	case DL_UNREADABLE: return "not understood";
	default: return "error";
	}
}

void dl_init(dl_t *d, const dl_port_t *port)
{
	memset(d, 0, sizeof(*d));
	d->port = *port;
}

static void rest(dl_t *d, uint32_t ms)
{
	if (d->port.sleep) {
		d->port.sleep(ms);
		return;
	}
	for (uint32_t t0 = d->port.ms(); d->port.ms() - t0 < ms;)	// (a test's clock goes on by being read)
		;
}

bool dl_line(dl_t *d, const char *line)
{
	if (!d->port.write(d->port.ctx, (const uint8_t *)line, (int)strlen(line)))
		return false;
	d->line_ms = d->port.ms();
	d->line_sent = true;
	return true;
}

// What has come, looked through for a whole frame with a good check. True: one is at the front of the buffer, n long.
// What can't be the start of one is thrown away on the way
static bool next_frame(dl_t *d, int *n)
{
	for (;;) {
		int i = 0;
		while (i + 1 < d->have && !(d->buf[i] == 0xA5 && d->buf[i + 1] == 0x5A))
			i++;
		if (i + 1 >= d->have) {		// no start in it: its last byte may be half of one
			if (d->have && d->buf[d->have - 1] == 0xA5) {
				d->buf[0] = 0xA5;
				d->have = 1;
			} else {
				d->have = 0;
			}
			return false;
		}
		if (i) {
			memmove(d->buf, d->buf + i, (size_t)(d->have - i));
			d->have -= i;
		}
		if (d->have < 6)
			return false;
		int len = dl_u16(d->buf + 4);
		if (len <= DL_REPLY_MAX) {
			if (d->have < 8 + len)
				return false;
			if (dl_crc16(d->buf + 2, (size_t)len + 4) == dl_u16(d->buf + 6 + len)) {
				*n = 8 + len;
				return true;
			}
		}
		d->garbled++;			// not a frame after all: on from just past this start
		memmove(d->buf, d->buf + 1, (size_t)(d->have - 1));
		d->have--;
	}
}

int dl_request(dl_t *d, uint8_t cmd, const uint8_t *req, int nreq, uint8_t *reply, int max, int *got, uint32_t wait_ms)
{
	if (got)
		*got = 0;
	if (nreq < 0 || nreq > DL_REQ_MAX)
		return DL_TOO_LONG;
	if (d->line_sent) {
		uint32_t since = d->port.ms() - d->line_ms;
		if (since < GAP_MS)
			rest(d, GAP_MS - since);
		d->line_sent = false;
	}
	uint8_t f[8 + DL_REQ_MAX];
	d->seq++;
	d->have = 0;
	if (d->port.drop)
		d->port.drop(d->port.ctx);	// an answer that came too late for its own request isn't this one's
	d->asked++;
	if (!d->port.write(d->port.ctx, f, dl_frame(f, cmd, d->seq, req, nreq)))
		return DL_GONE;
	for (uint32_t t0 = d->port.ms();;) {
		uint32_t gone = d->port.ms() - t0;
		if (gone >= wait_ms)
			return DL_NO_ANSWER;
		int room = (int)sizeof(d->buf) - d->have;
		int r = d->port.read(d->port.ctx, d->buf + d->have, room, wait_ms - gone < 50u ? wait_ms - gone : 50u);
		if (r < 0)
			return DL_GONE;
		d->have += r > room ? room : r;
		int n;
		while (next_frame(d, &n)) {
			uint8_t rcmd = d->buf[2], rseq = d->buf[3];
			int len = n - 8, st = len ? d->buf[6] : DL_UNREADABLE, extra = len > 1 ? len - 1 : 0;
			bool ours = rseq == d->seq && (rcmd == (uint8_t)(cmd | 0x80) || rcmd == 0xFF);
			if (ours && rcmd != 0xFF && len) {
				if (extra > max)
					extra = max;
				if (reply && extra > 0)
					memcpy(reply, d->buf + 7, (size_t)extra);
				if (got)
					*got = reply ? extra : 0;
			}
			memmove(d->buf, d->buf + n, (size_t)(d->have - n));
			d->have -= n;
			if (!ours) {
				d->late++;	// an answer to an earlier request, come late
				continue;
			}
			if (rcmd == 0xFF)	// the radio couldn't read ours: its payload says why (5, 6) and what it saw
				return st == DL_BAD_CRC || st == DL_TOO_LONG ? st : DL_UNREADABLE;
			if (!len)
				return DL_UNREADABLE;
			d->answered++;
			return st;
		}
	}
}
