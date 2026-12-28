// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The table of what goes and comes as data through the DM-32UV (ddbox.h)
#include "ddbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool dd_over(const dd_msg_t *m) { return m->state != DDS_QUEUED && m->state != DDS_SENDING && m->state != DDS_COMING; }
void dd_moved(dd_box_t *b) { b->serial++; }

static void drop(dd_box_t *b, int i)
{
	memmove(&b->m[i], &b->m[i + 1], sizeof(b->m[0]) * (size_t)(b->n - i - 1));
	b->n--;
	b->serial++;
}

dd_msg_t *dd_add(dd_box_t *b, int way, bool out, int kind, int state, uint32_t utc, uint32_t ms)
{
	for (int i = 0; i < b->n && b->n == DD_MAX; i++)
		if (dd_over(&b->m[i]))
			drop(b, i);
	if (b->n == DD_MAX)
		return NULL;
	dd_msg_t *m = &b->m[b->n++];
	memset(m, 0, sizeof(*m));
	m->id = ++b->last;
	m->way = (uint8_t)way;
	m->kind = (uint8_t)kind;
	m->state = (uint8_t)state;
	m->out = m->read = out;
	m->utc = utc;
	m->ms = ms ? ms : 1;
	b->serial++;
	return m;
}

static int find(const dd_box_t *b, uint32_t id)
{
	for (int i = b->n - 1; i >= 0 && id; i--)
		if (b->m[i].id == id)
			return i;
	return -1;
}
dd_msg_t *dd_get(dd_box_t *b, uint32_t id)
{
	const int i = find(b, id);
	return i < 0 ? NULL : &b->m[i];
}
void dd_delete(dd_box_t *b, uint32_t id)
{
	const int i = find(b, id);
	if (i >= 0)
		drop(b, i);
}
void dd_clear(dd_box_t *b, int way)
{
	for (int i = b->n - 1; i >= 0; i--)
		if (b->m[i].way == way && dd_over(&b->m[i]))
			drop(b, i);
}

dd_msg_t *dd_next(dd_box_t *b, int way)
{
	for (int i = 0; i < b->n; i++)
		if (b->m[i].way == way && b->m[i].out && b->m[i].state == DDS_QUEUED)
			return &b->m[i];
	return NULL;
}
int dd_waiting(const dd_box_t *b, int way)
{
	int n = 0;
	for (int i = 0; i < b->n; i++)
		n += b->m[i].way == way && b->m[i].out && !dd_over(&b->m[i]);
	return n;
}

static bool fresh(const dd_msg_t *m, int way) { return m->way == way && !m->out && !m->read && m->state == DDS_CAME; }
int dd_unread(const dd_box_t *b, int way)
{
	int n = 0;
	for (int i = 0; i < b->n; i++)
		n += fresh(&b->m[i], way);
	return n;
}
void dd_read(dd_box_t *b, int way)
{
	for (int i = 0; i < b->n; i++)
		if (fresh(&b->m[i], way)) {
			b->m[i].read = true;
			b->serial++;
		}
}

void dd_fail(dd_box_t *b, dd_msg_t *m, const char *why)
{
	m->state = DDS_FAILED;
	snprintf(m->why, sizeof(m->why), "%s", why);
	b->serial++;
}
void dd_stop(dd_box_t *b, int way, bool all, const char *why)
{
	for (int i = 0; i < b->n; i++)
		if (b->m[i].way == way && (b->m[i].state == DDS_QUEUED || (all && !dd_over(&b->m[i]))))
			dd_fail(b, &b->m[i], b->m[i].out ? why : "It stopped coming");
}
bool dd_named(const dd_box_t *b, const char *file)
{
	for (int i = 0; i < b->n; i++)
		if (b->m[i].out && !strcmp(b->m[i].file, file))
			return true;
	return false;
}

// ---- As bytes -----------------------------------------------------------------------------------------------------
#define MAGIC "DDB1"
static uint32_t sum(const uint8_t *b, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}
static uint8_t *p16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	return p + 2;
}
static uint8_t *p32(uint8_t *p, uint32_t v) { return p16(p16(p, v), v >> 16); }
static uint32_t g16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t g32(const uint8_t *p) { return g16(p) | g16(p + 2) << 16; }
static uint8_t *put(uint8_t *p, const char *t)
{
	const size_t n = strlen(t);
	p = p16(p, (uint32_t)n);
	memcpy(p, t, n);
	return p + n;
}
static const uint8_t *get(const uint8_t *p, const uint8_t *end, char *t, size_t max)
{
	if (!p || end - p < 2)
		return NULL;
	const size_t n = g16(p);
	p += 2;
	if (n >= max || (size_t)(end - p) < n || memchr(p, 0, n))
		return NULL;
	memcpy(t, p, n);
	t[n] = 0;
	return p + n;
}

#define FIXED 50			// bytes of one before its texts
int dd_pack(const dd_box_t *b, uint8_t *out, int max)
{
	int need = 16;
	for (int i = 0; i < b->n; i++)
		need += FIXED + 8 + (int)(strlen(b->m[i].call) + strlen(b->m[i].text) + strlen(b->m[i].file) + strlen(b->m[i].why));
	if (need > max)
		return 0;
	memcpy(out, MAGIC, 4);
	uint8_t *p = p32(p32(out + 4, b->last), (uint32_t)b->n);
	for (int i = 0; i < b->n; i++) {
		const dd_msg_t *m = &b->m[i];
		p = p32(p32(p, m->id), m->utc);
		*p++ = m->way;
		*p++ = m->kind;
		*p++ = m->state;
		*p++ = m->rcpt;
		*p++ = m->out;
		*p++ = m->read;
		p = p16(p16(p16(p, m->num), m->w), m->h);
		p = p32(p32(p32(p32(p32(p32(p32(p, m->done), m->total), m->bytes), m->orig), m->crc), m->air_ms), m->peer);
		p = p16(p, m->most);
		p = put(put(put(put(p, m->call), m->text), m->file), m->why);
	}
	p = p32(p, sum(out, (int)(p - out)));
	return (int)(p - out);
}

bool dd_unpack(dd_box_t *b, const uint8_t *in, int n, const char *why)
{
	if (n < 16 || memcmp(in, MAGIC, 4) || g32(in + n - 4) != sum(in, n - 4) || g32(in + 8) > DD_MAX)
		return false;
	dd_box_t *got = calloc(1, sizeof(*got));
	if (!got)
		return false;
	const uint8_t *p = in + 12, *end = in + n - 4;
	const int all = (int)g32(in + 8);
	bool ok = true;
	got->last = g32(in + 4);
	for (int i = 0; i < all && ok; i++) {
		dd_msg_t *m = &got->m[i];
		ok = end - p >= FIXED;
		if (!ok)
			break;
		m->id = g32(p);
		m->utc = g32(p + 4);
		m->way = p[8];
		m->kind = p[9];
		m->state = p[10];
		m->rcpt = p[11];
		m->out = p[12] != 0;
		m->read = p[13] != 0;
		m->num = (uint16_t)g16(p + 14);
		m->w = (uint16_t)g16(p + 16);
		m->h = (uint16_t)g16(p + 18);
		m->done = g32(p + 20);
		m->total = g32(p + 24);
		m->bytes = g32(p + 28);
		m->orig = g32(p + 32);
		m->crc = g32(p + 36);
		m->air_ms = g32(p + 40);
		m->peer = g32(p + 44);
		m->most = (uint16_t)g16(p + 48);
		m->told = true;
		p = get(get(get(get(p + FIXED, end, m->call, sizeof(m->call)), end, m->text, sizeof(m->text)), end, m->file, sizeof(m->file)), end,
			m->why, sizeof(m->why));
		ok = p && m->id && m->id <= got->last && m->way < DDW_N && m->kind <= DDK_PHOTO && m->state <= DDS_CAME && m->rcpt <= DDR_NONE;
		if (!ok)
			break;
		got->n++;
		if (!dd_over(m))
			dd_fail(got, m, m->out ? why : "It stopped coming");
		else if (m->state == DDS_THERE && m->rcpt == DDR_WAIT)
			m->rcpt = DDR_NONE;
	}
	ok = ok && p == end;
	if (ok) {
		got->serial = b->serial + 1;
		*b = *got;
	}
	free(got);
	return ok;
}
