// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// What a Kestrel DROP sends (kestrel_parse.h)
#include "kestrel_parse.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>


// ---- UUIDs ---------------------------------------------------------------------------------------------------------
// The Bluetooth base, 00000000-0000-1000-8000-00805f9b34fb, in the air's order
static const uint8_t base[16] = { 0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00,
				  0x00, 0x00, 0x00, 0x00 };

static int hexv(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = (char)(c | 0x20);
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

bool bl_uuid_parse(const char *s, bl_uuid_t *u)
{
	uint8_t big[16];
	int n = 0;
	size_t len = strlen(s);
	if (len == 4) {
		int v = 0;
		for (int i = 0; i < 4; i++) {
			int h = hexv(s[i]);
			if (h < 0)
				return false;
			v = v << 4 | h;
		}
		bl_uuid16((uint16_t)v, u);
		return true;
	}
	for (size_t i = 0; i < len; i++) {
		if (s[i] == '-')
			continue;
		int h = hexv(s[i]), l = i + 1 < len ? hexv(s[i + 1]) : -1;
		if (h < 0 || l < 0 || n >= 16)
			return false;
		big[n++] = (uint8_t)(h << 4 | l);
		i++;
	}
	if (n != 16)
		return false;
	for (int i = 0; i < 16; i++)
		u->b[i] = big[15 - i];
	return true;
}

void bl_uuid16(uint16_t v, bl_uuid_t *u)
{
	memcpy(u->b, base, 16);
	u->b[12] = (uint8_t)v;
	u->b[13] = (uint8_t)(v >> 8);
}

bool bl_uuid_is16(const bl_uuid_t *u, uint16_t *v)
{
	if (memcmp(u->b, base, 12) != 0 || u->b[14] || u->b[15])
		return false;
	if (v)
		*v = (uint16_t)(u->b[12] | u->b[13] << 8);
	return true;
}

bool bl_uuid_eq(const bl_uuid_t *a, const bl_uuid_t *b)
{
	return memcmp(a->b, b->b, 16) == 0;
}

void bl_uuid_text(const bl_uuid_t *u, char *out, size_t n)
{
	uint16_t v;
	if (bl_uuid_is16(u, &v)) {
		snprintf(out, n, "%04x", v);
		return;
	}
	char t[40];
	int p = 0;
	for (int i = 15; i >= 0; i--) {
		p += snprintf(t + p, sizeof(t) - (size_t)p, "%02x", u->b[i]);
		if (i == 12 || i == 10 || i == 8 || i == 6)
			t[p++] = '-';
	}
	t[p] = 0;
	snprintf(out, n, "%s", t);
}

// ---- Advertising data ----------------------------------------------------------------------------------------------
static void add_svc(bl_adv_t *a, const bl_uuid_t *u)
{
	for (int i = 0; i < a->nsvc; i++)
		if (bl_uuid_eq(&a->svc[i], u))
			return;
	if (a->nsvc < BL_ADV_SVCS)
		a->svc[a->nsvc++] = *u;
}

void bl_adv_parse(const uint8_t *d, size_t n, bl_adv_t *a)
{
	size_t i = 0;
	while (i + 1 < n) {
		uint8_t len = d[i];
		if (len == 0 || i + 1 + len > n)
			break;
		uint8_t type = d[i + 1];
		const uint8_t *v = d + i + 2;
		size_t vn = (size_t)len - 1;
		switch (type) {
		case 0x08:	// shortened name: a complete one wins
		case 0x09:
			if (type == 0x09 || !a->name[0]) {
				size_t m = vn < sizeof(a->name) - 1 ? vn : sizeof(a->name) - 1;
				for (size_t k = 0; k < m; k++)
					a->name[k] = (char)(v[k] >= 32 && v[k] < 127 ? v[k] : '?');
				a->name[m] = 0;
			}
			break;
		case 0x02:	// 16-bit service UUIDs
		case 0x03:
			for (size_t k = 0; k + 1 < vn; k += 2) {
				bl_uuid_t u;
				bl_uuid16((uint16_t)(v[k] | v[k + 1] << 8), &u);
				add_svc(a, &u);
			}
			break;
		case 0x06:	// 128-bit service UUIDs
		case 0x07:
			for (size_t k = 0; k + 15 < vn; k += 16) {
				bl_uuid_t u;
				memcpy(u.b, v + k, 16);
				add_svc(a, &u);
			}
			break;
		case 0xFF:
			if (!a->mfr_len && vn >= 2) {
				a->mfr_len = (uint8_t)(vn < sizeof(a->mfr) ? vn : sizeof(a->mfr));
				memcpy(a->mfr, v, a->mfr_len);
			}
			break;
		default:
			break;
		}
		i += 1 + (size_t)len;
	}
}

bool bl_is_kestrel(const bl_adv_t *a)
{
	bl_uuid_t k;
	bl_kestrel_uuid(-1, &k);
	for (int i = 0; i < a->nsvc; i++)
		if (bl_uuid_eq(&a->svc[i], &k))
			return true;
	return strncmp(a->name, KD_NAME_HINT, strlen(KD_NAME_HINT)) == 0;
}

// ---- Kestrel DROP --------------------------------------------------------------------------------------------------
const kd_field_t kd_fields[KD_N] = {
	{ 0x0001, 2, true, "Temperature" },
	{ 0x0002, 2, false, "Humidity" },
	{ 0x0003, 3, true, "Heat index" },
	{ 0x0004, 2, true, "Dew point" },
	{ 0x0007, 2, false, "Station pressure" },
	{ 0x000A, 3, true, "Density altitude" },
};

void bl_kestrel_uuid(int field, bl_uuid_t *u)
{
	bl_uuid_parse("12630000-cc25-497d-9854-9b6c02c77054", u);
	uint16_t id = field >= 0 && field < KD_N ? kd_fields[field].id : 0;
	u->b[12] = (uint8_t)id;	// 1263xxxx: the low half of the first group
	u->b[13] = (uint8_t)(id >> 8);
}

bool bl_kestrel_value(const uint8_t *d, size_t n, int field, int32_t *out)
{
	if (field < 0 || field >= KD_N)
		return false;
	const kd_field_t *f = &kd_fields[field];
	if (n < 1u + f->nbytes || d[0] == 0)
		return false;
	uint32_t v = 0;
	for (int i = f->nbytes - 1; i >= 0; i--)
		v = v << 8 | d[1 + i];
	int32_t s = (int32_t)v;
	if (f->sign && (v & (1u << (8 * f->nbytes - 1))))
		s = (int32_t)(v | ~((1u << (8 * f->nbytes)) - 1u));
	*out = s;
	return true;
}

// v in 10^-places units, exactly: fixed(-345, 2) "-3.45"; nothing when unknown
static void fixed(char *out, size_t n, bool have, int32_t v, int places)
{
	if (!have) {
		out[0] = 0;
		return;
	}
	int32_t d = 1;
	for (int i = 0; i < places; i++)
		d *= 10;
	uint32_t a = (uint32_t)(v < 0 ? -(int64_t)v : v);
	snprintf(out, n, "%s%lu.%0*lu", v < 0 ? "-" : "", (unsigned long)(a / (uint32_t)d), places,
		 (unsigned long)(a % (uint32_t)d));
}

int bl_kestrel_mda(const bl_kestrel_t *k, char *out, size_t n)
{
	char f[20][16];
	memset(f, 0, sizeof(f));
	if (k->have[KD_PRESS]) {
		int32_t p = k->v[KD_PRESS];	// 0.1 hPa
		fixed(f[0], sizeof(f[0]), true, (p * 2953 + 500) / 1000, 3);	// inHg x 1000
		fixed(f[2], sizeof(f[2]), true, p, 4);	// bar: 0.1 hPa is 0.0001 bar
	}
	strcpy(f[1], "I");
	strcpy(f[3], "B");
	fixed(f[4], sizeof(f[4]), k->have[KD_TEMP], k->v[KD_TEMP], 2);
	strcpy(f[5], "C");
	strcpy(f[7], "C");	// water temperature: none
	fixed(f[8], sizeof(f[8]), k->have[KD_RH], k->v[KD_RH], 2);
	fixed(f[10], sizeof(f[10]), k->have[KD_DEW], k->v[KD_DEW], 2);
	strcpy(f[11], "C");
	strcpy(f[13], "T");
	strcpy(f[15], "M");
	strcpy(f[17], "N");
	strcpy(f[19], "M");	// no wind on a D3
	char body[200];
	int p = snprintf(body, sizeof(body), "WIMDA");
	for (int i = 0; i < 20; i++)
		p += snprintf(body + p, sizeof(body) - (size_t)p, ",%s", f[i]);
	uint8_t cs = 0;
	for (int i = 0; body[i]; i++)
		cs ^= (uint8_t)body[i];
	return snprintf(out, n, "$%s*%02X\r\n", body, cs);
}
