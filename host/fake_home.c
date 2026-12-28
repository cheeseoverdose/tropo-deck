// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// A mail check-in's home station, made up for the tests (fake_home.h)
#include "fake_home.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static void call_out(uint8_t *p, const char *c, bool bit, bool last)	// a callsign as AX.25 has it
{
	int k = 0, ssid = 0;
	for (; c[k] && c[k] != '-'; k++)
		p[k] = (uint8_t)(c[k] << 1);
	if (c[k] == '-')
		ssid = atoi(c + k + 1);
	for (; k < 6; k++)
		p[k] = ' ' << 1;
	p[6] = (uint8_t)(0x60 | ssid << 1 | (bit ? 0x80 : 0) | last);
}
static void call_in(char *c, const uint8_t *p)
{
	int k = 0;
	for (; k < 6 && p[k] >> 1 != ' '; k++)
		c[k] = (char)(p[k] >> 1);
	const int ssid = p[6] >> 1 & 15;
	snprintf(c + k, (size_t)(10 - k), ssid ? "-%d" : "", ssid);
}

static size_t squeeze(const void *b, size_t n, uint8_t *o, size_t max)
{
	z_stream z = { 0 };
	deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY);
	z.next_in = (Bytef *)b;
	z.avail_in = (uInt)n;
	z.next_out = o;
	z.avail_out = (uInt)max;
	const bool ok = deflate(&z, Z_FINISH) == Z_STREAM_END;
	deflateEnd(&z);
	return ok ? z.total_out : 0;
}
static size_t swell(const uint8_t *b, size_t n, char *o, size_t max)
{
	z_stream z = { 0 };
	inflateInit2(&z, -15);
	z.next_in = (Bytef *)b;
	z.avail_in = (uInt)n;
	z.next_out = (Bytef *)o;
	z.avail_out = (uInt)max - 1;
	const bool ok = inflate(&z, Z_FINISH) == Z_STREAM_END;
	inflateEnd(&z);
	o[ok ? z.total_out : 0] = 0;
	return ok ? z.total_out : 0;
}

void fh_init(fh_t *h, const char *me, const char *field)
{
	memset(h, 0, sizeof(*h));
	snprintf(h->me, sizeof(h->me), "%s", me);
	snprintf(h->field, sizeof(h->field), "%s", field);
	h->most = 9;
}
void fh_put(fh_t *h, uint16_t num, const uint8_t *b, uint32_t n, const char *who, const char *subject)
{
	fh_mail_t *m = &h->wait[h->nwait++];
	memset(m, 0, sizeof(*m));
	m->num = num;
	m->n = n;
	m->b = malloc(n);
	memcpy(m->b, b, n);
	m->crc = (uint32_t)crc32(0, b, n);
	snprintf(m->who, sizeof(m->who), "%s", who);
	snprintf(m->subject, sizeof(m->subject), "%s", subject);
}
const fh_mail_t *fh_got(const fh_t *h, uint16_t num)
{
	for (int i = 0; i < h->ngot; i++)
		if (h->got[i].num == num)
			return &h->got[i];
	return NULL;
}
void fh_free(fh_t *h)
{
	for (int i = 0; i < h->nwait; i++)
		free(h->wait[i].b);
	for (int i = 0; i < h->ngot; i++)
		free(h->got[i].b);
	for (int i = 0; i < h->nin; i++)
		free(h->in[i].b);
	h->nwait = h->ngot = h->nin = 0;
}

static int pieces(const fh_mail_t *m) { return m->n ? (int)((m->n + 231) / 232) : 1; }
static void frame(fh_t *h, char kind, const void *body, int n)
{
	uint8_t *f = h->out[h->nout];
	int k = 14;
	call_out(f, h->field, true, false);
	call_out(f + 7, h->me, false, !h->relay[0]);
	if (h->relay[0]) {
		call_out(f + 14, h->relay, false, true);
		k += 7;
	}
	f[k++] = 0x03;
	f[k++] = 0xF0;
	memcpy(f + k, "MAIL\1", 5);
	f[k + 5] = (uint8_t)kind;
	f[k + 6] = (uint8_t)(h->id >> 8);
	f[k + 7] = (uint8_t)h->id;
	f[k + 8] = h->turn;
	memcpy(f + k + 10, body, (size_t)n);
	h->out_n[h->nout++] = k + 10 + n;
}

static void answer(fh_t *h)
{
	uint8_t b[300];
	int went = 0;
	h->nout = h->at = 0;
	h->turns++;
	if (h->turn == 0) {			// the list, and all of it again when it is asked again
		char j[4000];
		int k = snprintf(j, sizeof(j), "{\"send\":[");
		int sent = 0;
		for (int i = 0; i < h->nwait; i++) {
			fh_mail_t *m = &h->wait[i];
			m->next = 0;
			memset(m->want, 0, sizeof(m->want));
			if (!m->gone && sent < 6) {
				m->given = true;
				k += snprintf(j + k, sizeof(j) - (size_t)k, "%s[%u, %lu,%lu,\"%s\",\"%s\"]", sent++ ? "," : "", m->num, (unsigned long)m->n, (unsigned long)m->crc, m->who, m->subject);
			}
		}
		k += snprintf(j + k, sizeof(j) - (size_t)k, "],\"have\":[");
		int c = 0;
		for (int i = 0; i < h->nin; i++)
			if (h->in[i].gone)
				k += snprintf(j + k, sizeof(j) - (size_t)k, "%s%u", c++ ? "," : "", h->in[i].num);
		k += snprintf(j + k, sizeof(j) - (size_t)k, "],\"wait\":[");
		c = 0;
		for (int i = 0; i < h->nwait; i++)
			if (!h->wait[i].gone && !h->wait[i].given)
				k += snprintf(j + k, sizeof(j) - (size_t)k, "%s[%u,\"%s\",\"%s\",%lu,%u,1]", c++ ? "," : "", h->wait[i].num, h->wait[i].who, h->wait[i].subject,
					      (unsigned long)h->wait[i].n, (unsigned)(h->wait[i].n / 112));
		k += snprintf(j + k, sizeof(j) - (size_t)k, "],\"held\":%d,\"results\":[%s],\"budget\":150.0%s}", h->held, h->results, h->relay[0] ? h->heard_direct ? ",\"direct\":true" : ",\"direct\":false" : "");
		uint8_t z[4200] = "a home station made up for a test, answering";
		const size_t t = strlen((char *)z) + 1, all = t + squeeze(j, (size_t)k, z + t, sizeof(z) - t);
		const int of = (int)((all + 239) / 240);
		for (int i = 0; i < of; i++) {
			const size_t n = all - (size_t)i * 240 < 240 ? all - (size_t)i * 240 : 240;
			b[0] = (uint8_t)i;
			b[1] = (uint8_t)of;
			memcpy(b + 2, z + i * 240, n);
			frame(h, 'L', b, 2 + (int)n);
		}
	}
	bool left = false;
	for (int i = 0; i < h->nwait; i++) {
		fh_mail_t *m = &h->wait[i];
		for (int p = 0; p < pieces(m) && m->given && !m->gone; p++) {
			if (p < m->next && !m->want[p])
				continue;
			if (went == h->most) {
				left = true;
				break;
			}
			const uint32_t at = (uint32_t)p * 232, n = m->n - at < 232 ? m->n - at : 232;
			b[0] = (uint8_t)(m->num >> 8);
			b[1] = (uint8_t)m->num;
			b[2] = 0;
			b[3] = (uint8_t)p;
			memcpy(b + 4, m->b + at, n);
			frame(h, 'P', b, 4 + (int)n);
			m->want[p] = 0;
			if (p >= m->next)
				m->next = (uint8_t)(p + 1);
			went++;
		}
	}
	int k = 2;
	b[0] = left ? 0 : 1;
	b[1] = (uint8_t)h->nin;
	for (int i = 0; i < h->nin; i++) {
		const fh_mail_t *m = &h->in[i];
		int have = 0;
		for (int p = 0; p < pieces(m); p++)
			have += m->want[p];
		b[k++] = (uint8_t)(m->num >> 8);
		b[k++] = (uint8_t)m->num;
		b[k++] = m->gone ? 0 : have ? 1 : 2;
		uint8_t *c = &b[k++];
		*c = 0;
		for (int p = 0; p < pieces(m) && !m->gone && have; p++)
			if (!m->want[p]) {
				b[k++] = 0;
				b[k++] = (uint8_t)p;
				(*c)++;
			}
	}
	frame(h, 'O', b, k);
	for (int i = 0; i < h->nout; i++) {	// how many follow each
		const int at = h->relay[0] ? 23 : 16;
		h->out[i][at + 9] = (uint8_t)(h->nout - 1 - i);
	}
}

static void hello(fh_t *h)
{
	static uint8_t all[40 * 240];
	size_t n = 0;
	for (int i = 0; i < h->parts; i++) {
		memcpy(all + n, h->part[i], (size_t)h->part_n[i]);
		n += (size_t)h->part_n[i];
	}
	const uint8_t *z = memchr(all, 0, n);
	if (!z || !swell(z + 1, n - (size_t)(z + 1 - all), h->hello, sizeof(h->hello)))
		return;
	h->listed = true;
	const char *p = strstr(h->hello, "\"out\":[");
	unsigned num;
	unsigned long size, crc;
	for (p = p ? p + 7 : ""; sscanf(p, "[%u,%lu,%lu]", &num, &size, &crc) == 3; p += *p == ',') {
		fh_mail_t *m = &h->in[h->nin++];
		memset(m, 0, sizeof(*m));
		m->num = (uint16_t)num;
		m->n = (uint32_t)size;
		m->crc = (uint32_t)crc;
		m->b = calloc(1, size + 232);
		const fh_mail_t *had = fh_got(h, m->num);
		m->gone = had && had->crc == m->crc;
		p = strchr(p, ']') + 1;
	}
	p = strstr(h->hello, "\"got\":[");
	for (p = p ? p + 7 : ""; sscanf(p, "[%u,%lu]", &num, &crc) == 2; p += *p == ',') {	// ... it got last time
		for (int i = 0; i < h->nwait; i++)
			if (h->wait[i].num == num && h->wait[i].crc == crc)
				h->wait[i].gone = true;
		p = strchr(p, ']') + 1;
	}
}

void fh_hear(fh_t *h, const uint8_t *f, int n)
{
	char to[10], from[10], via[10] = "";
	int at = 14;
	bool passed = true;
	if (n < 16 || h->deaf)
		return;
	call_in(to, f);
	call_in(from, f + 7);
	if (!(f[13] & 1)) {
		call_in(via, f + 14);
		passed = f[20] >> 7;
		at = 21;
	}
	const uint8_t *b = f + at + 2;
	n -= at + 2;
	if (strcmp(to, h->me) || strcmp(from, h->field) || n < 10 || memcmp(b, "MAIL\1", 5))
		return;
	const uint16_t id = (uint16_t)(b[6] << 8 | b[7]);
	if (!passed) {
		h->heard_direct = true;
		return;
	}
	if (b[5] == 'H' && (!h->on || id != h->id)) {
		for (int i = 0; i < h->nin; i++)
			free(h->in[i].b);
		h->on = true;
		h->id = id;
		h->nin = h->parts = h->nout = h->at = 0;
		h->part_have = 0;
		h->listed = h->bye = false;
		h->calls++;
		for (int i = 0; i < h->nwait; i++)
			h->wait[i].given = false;
		snprintf(h->relay, sizeof(h->relay), "%s", via);
	}
	if (!h->on || id != h->id)
		return;
	h->turn = b[8];
	const uint8_t *d = b + 10;
	n -= 10;
	switch (b[5]) {
	case 'H':
		if (h->listed || n < 3 || d[1] > 40)
			break;
		h->parts = d[1];
		h->part_n[d[0]] = n - 2;
		memcpy(h->part[d[0]], d + 2, (size_t)n - 2);
		h->part_have |= 1ull << d[0];
		if (h->part_have == (1ull << h->parts) - 1)
			hello(h);
		break;
	case 'P':
		for (int i = 0; i < h->nin; i++) {
			fh_mail_t *m = &h->in[i];
			const int p = d[2] << 8 | d[3];
			if (m->num != (d[0] << 8 | d[1]) || m->gone || p >= pieces(m))
				continue;
			memcpy(m->b + p * 232, d + 4, (size_t)n - 4);
			m->want[p] = 1;
			int have = 0;
			for (int k = 0; k < pieces(m); k++)
				have += m->want[k];
			if (have == pieces(m) && (uint32_t)crc32(0, m->b, m->n) == m->crc) {
				m->gone = true;
				h->got[h->ngot] = *m;
				h->got[h->ngot].b = malloc(m->n);
				memcpy(h->got[h->ngot++].b, m->b, m->n);
			}
		}
		break;
	case 'O': {
		int k = 2;
		for (int c = d[1]; c; c--) {
			const int num = d[k] << 8 | d[k + 1], state = d[k + 2], miss = d[k + 3];
			k += 4;
			for (int i = 0; i < h->nwait; i++) {
				fh_mail_t *m = &h->wait[i];
				if (m->num != num || !m->given)
					continue;
				if (state == 0)
					m->gone = true;
				for (int q = 0; q < miss && state == 1; q++)
					m->want[d[k + 2 * q] << 8 | d[k + 2 * q + 1]] = 1;
				for (int q = 0; q < m->next && state == 2; q++)
					m->want[q] = 1;
			}
			k += 2 * miss;
		}
		if (h->listed)
			answer(h);
		break;
	}
	case 'B': {
		char j[300];
		h->bye = true;
		h->on = false;
		h->byes++;
		if (swell(d, (size_t)n, j, sizeof(j)))
			for (int i = 0; i < h->nwait; i++) {
				char t[12];
				snprintf(t, sizeof(t), "%u", h->wait[i].num);
				const char *p = strstr(j, t);
				if (p && (p[-1] == '[' || p[-1] == ',') && (p[strlen(t)] == ',' || p[strlen(t)] == ']'))
					h->wait[i].gone = true;
			}
		break;
	}
	default: break;
	}
}

void fh_quiet(fh_t *h)
{
	if (h->on && h->listed && h->at == h->nout)
		answer(h);
}
int fh_say(fh_t *h, uint8_t f[300])
{
	if (h->at >= h->nout)
		return 0;
	memcpy(f, h->out[h->at], (size_t)h->out_n[h->at]);
	return h->out_n[h->at++];
}
