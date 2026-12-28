// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// An email as it goes over the radio (mailfmt.h), byte for byte as in Tropo Pi's pi/mail_format.py
#include "mailfmt.h"
#include "dmrdata.h"
#include "pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What families write to each other, and what mail programs add: both ends have the same, and a short email is far smaller with it
static const char dict[] =
	"Forwarded message Original message Sent from my iPhone Sent from my phone Get Outlook "
	"tramp trip walk track hut river crossing bridge swing bridge car park road end summit ridge saddle bush "
	"weather forecast rain wind snow ice fine sunny cloud showers heavy gale warning flood high low "
	"degrees km hours minutes metres o'clock am pm "
	"Monday Tuesday Wednesday Thursday Friday Saturday Sunday tomorrow today tonight yesterday "
	"morning afternoon evening night week weekend "
	"please let me know if you have been would could should can't don't I'm it's that's there here "
	"how are you doing all good safe okay ok back out by when where what who why "
	"Hi Hello Dear Thanks thank you Cheers Love love you xx see you soon Mum Dad "
	"the and to of a in is that it for on with be at this are we your from was our just get got not have will ";
#define NDICT (sizeof(dict) - 1)
#define HEAD_MOST (64 * 1024)		// the lines and the text of one, unpacked

static uint8_t *put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
	return p + 2;
}
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

// Packed, or where that makes it no smaller as it is, in the form that DEFLATE has for that
static uint8_t *deflated(const uint8_t *b, size_t n, bool words, size_t *out)
{
	uint8_t *p = pack_bytes(b, n, words ? dict : NULL, words ? NDICT : 0, out);
	if (p || n > 0xFFFF)
		return p;
	p = malloc(n + 5);
	if (!p)
		return NULL;
	p[0] = 1;			// the last block, and it is stored
	p[1] = (uint8_t)n;
	p[2] = (uint8_t)(n >> 8);
	p[3] = (uint8_t)~n;
	p[4] = (uint8_t)(~n >> 8);
	if (n)
		memcpy(p + 5, b, n);
	*out = n + 5;
	return p;
}
uint8_t *mf_pack_file(const uint8_t *b, size_t n, uint32_t *out)
{
	size_t k = 0;
	uint8_t *p = deflated(b, n, false, &k);
	*out = (uint32_t)k;
	return p;
}
uint8_t *mf_open_file(const uint8_t *b, size_t n, size_t most, size_t *out) { return pack_open(b, n, NULL, 0, most, out); }

static char *line(char *p, const char *name, const char *v)	// (a line has no other line in it)
{
	const size_t k = strlen(name);
	memcpy(p, name, k);
	p += k;
	for (; *v; v++)
		*p++ = *v == '\r' || *v == '\n' ? ' ' : *v;
	*p++ = '\n';
	return p;
}

uint8_t *mf_pack(const mf_t *e, uint32_t *n)
{
	const char *text = e->text ? e->text : "";
	const size_t ntext = strlen(text), room = strlen(e->from) + strlen(e->to) + strlen(e->subject) + 8 * strlen(e->notes) + ntext + 256;
	char *h = malloc(room), *p = h, b[16];
	size_t nz = 0;
	*n = 0;
	if (!h)
		return NULL;
	if (e->from[0])
		p = line(p, "From: ", e->from);
	if (e->to[0])
		p = line(p, "To: ", e->to);
	p = line(p, "Subject: ", e->subject);
	if (e->date) {
		snprintf(b, sizeof(b), "%lu", (unsigned long)e->date);
		p = line(p, "Date: ", b);
	}
	if (e->more) {
		snprintf(b, sizeof(b), "%lu", (unsigned long)e->more);
		p = line(p, "More: ", b);
	}
	if (e->approve)
		p = line(p, "Approve: ", "1");
	for (const char *q = e->notes; *q;) {
		const size_t k = strcspn(q, "\n");
		p += snprintf(p, room - (size_t)(p - h), "Note: %.*s\n", (int)k, q);
		q += k + (q[k] == '\n');
	}
	*p++ = '\n';
	for (const char *q = text; *q; q++)
		if (*q != '\r')
			*p++ = *q;
	uint8_t *z = deflated((const uint8_t *)h, (size_t)(p - h), true, &nz), *out = NULL;
	free(h);
	size_t all = 5 + nz;
	bool ok = z && nz <= 0xFFFF && e->natt <= MF_ATTS;
	for (int i = 0; ok && i < e->natt; i++) {
		all += 4 + MF_NAME + e->att[i].n;
		ok = e->att[i].n <= 0xFFFF;
	}
	if (ok && (out = malloc(all)) != NULL) {
		uint8_t *o = out;
		*o++ = 'M';
		*o++ = '1';
		o = put16(o, (uint32_t)nz);
		memcpy(o, z, nz);
		o += nz;
		*o++ = (uint8_t)e->natt;
		for (int i = 0; i < e->natt; i++) {
			const mf_att_t *a = &e->att[i];
			char name[MF_NAME + 1];
			dg_clean_name(name, MF_NAME, a->name);
			const size_t k = strlen(name);
			*o++ = a->photo ? 'P' : 'F';
			*o++ = (uint8_t)k;
			memcpy(o, name, k);
			o = put16(o + k, a->n);
			if (a->n)
				memcpy(o, a->b, a->n);
			o += a->n;
		}
		*n = (uint32_t)(o - out);
	}
	free(z);
	return out;
}

// So many bytes of a text, cut at the end of a letter; a new line in it is a space
static void copy(char *out, size_t max, const char *t, size_t n)
{
	if (n >= max) {
		n = max - 1;
		while (n && ((uint8_t)t[n] & 0xC0) == 0x80)
			n--;
	}
	for (size_t i = 0; i < n; i++)
		out[i] = (uint8_t)t[i] < 0x20 ? ' ' : t[i];
	out[n] = 0;
}
static uint32_t figures(const char *t, size_t n)
{
	uint64_t v = 0;
	if (!n || n > 10)
		return 0;
	for (size_t i = 0; i < n; i++) {
		if (t[i] < '0' || t[i] > '9')
			return 0;
		v = v * 10 + (unsigned)(t[i] - '0');
	}
	return v > 0xFFFFFFFFu ? 0 : (uint32_t)v;
}

const char *mf_open(const uint8_t *b, uint32_t n, mf_t *e)
{
	static const char cut[] = "it is cut short";
	size_t nh = 0;
	memset(e, 0, sizeof(*e));
	if (n < 5 || b[0] != 'M' || b[1] != '1')
		return "it isn't an email in this form";
	uint32_t at = 4 + get16(b + 2);
	if (at + 1 > n)
		return cut;
	char *h = (char *)pack_open(b + 4, at - 4, dict, NDICT, HEAD_MOST, &nh);
	if (!h)
		return "it is damaged";
	const int count = b[at++];
	for (int i = 0; i < count; i++) {
		if (at + 2 > n)
			goto shorter;
		const uint8_t kind = b[at], k = b[at + 1];
		const uint8_t *name = b + at + 2;
		at += 2u + k;
		if (at + 2 > n)
			goto shorter;
		const uint32_t size = get16(b + at);
		at += 2;
		if (at + size > n)
			goto shorter;
		if (e->natt < MF_ATTS) {
			mf_att_t *a = &e->att[e->natt++];
			char t[256];
			memcpy(t, name, k);
			t[k] = 0;
			dg_clean_name(a->name, MF_NAME, t);
			a->photo = kind == 'P';
			a->b = b + at;
			a->n = size;
		} else {
			e->left_out++;
		}
		at += size;
	}
	for (size_t i = 0; i < nh; i++)		// (a zero would end it)
		if (!h[i])
			h[i] = ' ';
	const char *p = h;
	size_t notes = 0;
	while (*p && *p != '\n') {
		const size_t k = strcspn(p, "\n");
		const char *v = memchr(p, ':', k);
		if (v && v[1] == ' ') {
			const size_t kn = (size_t)(v - p), kv = k - kn - 2;
			v += 2;
#define IS(name) (kn == sizeof(name) - 1 && !memcmp(p, name, kn))
			if (IS("From"))
				copy(e->from, sizeof(e->from), v, kv);
			else if (IS("To"))
				copy(e->to, sizeof(e->to), v, kv);
			else if (IS("Subject"))
				copy(e->subject, sizeof(e->subject), v, kv);
			else if (IS("Date"))
				e->date = figures(v, kv);
			else if (IS("More"))
				e->more = figures(v, kv);
			else if (IS("Approve"))
				e->approve = kv == 1 && *v == '1';
			else if (IS("Note") && notes + 2 < sizeof(e->notes)) {
				copy(e->notes + notes, sizeof(e->notes) - notes - 1, v, kv);
				notes += strlen(e->notes + notes);
				e->notes[notes++] = '\n';
				e->notes[notes] = 0;
			}
		}
		p += k + (p[k] == '\n');
	}
	p += *p == '\n';
	memmove(h, p, strlen(p) + 1);
	e->text = h;
	return NULL;
shorter:
	free(h);
	e->natt = 0;
	return cut;
}

// ---- On the air ---------------------------------------------------------------------------------------------------
// A frame's bytes with its check sum and flags, stuffed, at 1200 a second; and its share of the transmitter's coming on
uint32_t mf_frame_ms(int bytes) { return ((uint32_t)(bytes + 4) * 8240u + 1199u) / 1200u + 250u; }
uint32_t mf_air_ms(uint32_t bytes)
{
	const uint32_t n = (uint32_t)mf_pieces(bytes);
	return (n - 1) * mf_frame_ms(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) + mf_frame_ms(MF_AX25 + MF_HEAD + MF_NUMBER + (int)(bytes - (n - 1) * MF_PIECE));
}
uint32_t mf_room(uint32_t ms) { return ms / mf_frame_ms(MF_AX25 + MF_HEAD + MF_NUMBER + MF_PIECE) * MF_PIECE; }

// ---- Addresses ----------------------------------------------------------------------------------------------------
static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
bool mf_address(char out[MF_ADDRESS], const char *t)
{
	const char *a = strrchr(t, '<'), *e = a ? strchr(a, '>') : NULL;
	size_t n = 0, at = 0;
	out[0] = 0;
	if (a && e) {
		t = a + 1;
	} else {
		e = t + strlen(t);
	}
	while (t < e && *t == ' ')
		t++;
	while (e > t && (e[-1] == ' ' || e[-1] == '\n' || e[-1] == '\r'))
		e--;
	if (e - t >= MF_ADDRESS)
		return false;
	for (; t < e; t++) {
		const char c = *t >= 'A' && *t <= 'Z' ? (char)(*t + 32) : *t;
		if (c == '@') {
			if (at || !n)
				goto no;
			at = n + 1;
		} else if (!letter(c) && !(at ? c == '-' || c == '.' : c != 0 && strchr("._%+'-", c))) {
			goto no;
		} else if (at && c == '.' && (n == at || out[n - 1] == '.')) {
			goto no;
		}
		out[n++] = c;
	}
	out[n] = 0;
	if (at && n > at && out[n - 1] != '.' && strchr(out + at, '.'))
		return true;
no:
	out[0] = 0;
	return false;
}

int mf_addresses(char *out, size_t max, const char *t, char bad[MF_ADDRESS])
{
	int n = 0;
	size_t k = 0;
	out[0] = bad[0] = 0;
	while (*t) {
		const size_t len = strcspn(t, ",; \n\r\t");
		char one[2 * MF_ADDRESS], a[MF_ADDRESS];
		snprintf(one, sizeof(one), "%.*s", (int)(len < sizeof(one) - 1 ? len : sizeof(one) - 1), t);
		t += len + (t[len] != 0);
		if (!one[0])
			continue;
		if (!mf_address(a, one)) {
			snprintf(bad, MF_ADDRESS, "%.*s", MF_ADDRESS - 1, one);
			return 0;
		}
		const size_t la = strlen(a);
		bool had = false;
		for (const char *q = out; (q = strstr(q, a)) != NULL && !had; q++)
			had = (q == out || q[-1] == ' ') && (q[la] == 0 || q[la] == ',');
		if (had)
			continue;
		if (n == MF_TO || k + la + 3 > max)
			return 0;
		k += (size_t)snprintf(out + k, max - k, "%s%s", n ? ", " : "", a);
		n++;
	}
	return n;
}

void mf_who(const char *from, char *name, size_t nname, char *address, size_t naddress)
{
	const char *a = strrchr(from, '<'), *e = a ? strchr(a, '>') : NULL;
	if (a && e && a > from) {
		copy(address, naddress, a + 1, (size_t)(e - a - 1));
		while (a > from && a[-1] == ' ')
			a--;
		copy(name, nname, from, (size_t)(a - from));
		return;
	}
	copy(address, naddress, from, strlen(from));
	copy(name, nname, from, strlen(from));
}
