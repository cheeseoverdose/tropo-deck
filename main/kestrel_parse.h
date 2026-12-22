// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// What a Kestrel DROP sends over Bluetooth, worked out with no Bluetooth stack (host tested): advertising data and
// the DROP's readings (as Kerchunk's kestrel_drop.py reads them). docs/bluetooth.md has the details.
#ifndef KESTREL_PARSE_H
#define KESTREL_PARSE_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// ---- UUIDs: 16 bytes in the air's order (least significant first), as NimBLE keeps them --------------------------
typedef struct {
	uint8_t b[16];
} bl_uuid_t;
// "12630000-cc25-497d-9854-9b6c02c77054", or 4 hex digits for a 16-bit UUID on the Bluetooth base
bool bl_uuid_parse(const char *s, bl_uuid_t *u);
void bl_uuid16(uint16_t v, bl_uuid_t *u);
bool bl_uuid_is16(const bl_uuid_t *u, uint16_t *v);
bool bl_uuid_eq(const bl_uuid_t *a, const bl_uuid_t *b);
// "fff1" for one on the base, else the whole UUID in lower case (n >= 37)
void bl_uuid_text(const bl_uuid_t *u, char *out, size_t n);

// ---- Advertising data (an advert and its scan response, parsed into one) -----------------------------------------
#define BL_ADV_SVCS 4
typedef struct {
	char name[32];
	uint8_t mfr[31];	// the first manufacturer data, its company first (2 bytes, little endian)
	uint8_t mfr_len;
	bl_uuid_t svc[BL_ADV_SVCS];	// service UUIDs (16-bit ones on the base)
	uint8_t nsvc;
} bl_adv_t;
void bl_adv_parse(const uint8_t *d, size_t n, bl_adv_t *a);	// adds to *a (zero it first)

// Does what a device advertises say it is a Kestrel DROP? Its measurement service, or its name ("D3 - ...")
bool bl_is_kestrel(const bl_adv_t *a);

// ---- Kestrel DROP D3 --------------------------------------------------------------------------------------------
// Its measurement service 12630000-cc25-497d-9854-9b6c02c77054: one characteristic per field, read (never written:
// 12630100.. are its settings, 85920000.. its command channel). A value is a flag byte (0x07 a reading, 0x00 none)
// then the number, little endian
enum { KD_TEMP, KD_RH, KD_HEAT, KD_DEW, KD_PRESS, KD_DA, KD_N };
typedef struct {
	uint16_t id;	// 0x0001: characteristic 12630001-...
	uint8_t nbytes;
	bool sign;
	const char *name;
} kd_field_t;
extern const kd_field_t kd_fields[KD_N];
// Units: temperature, heat index and dew point 0.01 C, humidity 0.01 %, station pressure 0.1 hPa, density altitude
// 0.1 m
typedef struct {
	bool have[KD_N];
	int32_t v[KD_N];
} bl_kestrel_t;
#define KD_NAME_HINT "D3 -"	// it advertises as "D3 - <serial>"
void bl_kestrel_uuid(int field, bl_uuid_t *u);	// field -1: the service
bool bl_kestrel_value(const uint8_t *d, size_t n, int field, int32_t *out);
// The NMEA MDA sentence for a reading, as Kerchunk's bridge sends the DM-32UV ("$WIMDA,...*hh\r\n"): its length
int bl_kestrel_mda(const bl_kestrel_t *k, char *out, size_t n);

#endif
