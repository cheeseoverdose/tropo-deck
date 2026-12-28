// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Other devices with Tropo Chat (main/chat.h) on the same Wi-Fi, for the tests of the screens: what they send, given to this one's
// board as the network would. Each kind of them is one device
#ifndef CHAT_OTHERS_H
#define CHAT_OTHERS_H

#include "app.h"
#include "chat.h"
#include "inbox.h"
#include <string.h>

static inline uint8_t *co_le(uint8_t *o, uint64_t v, int n)
{
	for (int i = 0; i < n; i++)
		*o++ = (uint8_t)(v >> 8 * i);
	return o;
}
static inline uint8_t *co_named(uint8_t *o, const char *s)
{
	*o++ = (uint8_t)strlen(s);
	memcpy(o, s, strlen(s));
	return o + strlen(s);
}
static inline uint8_t *co_from(uint8_t *b, int what, int kind)
{
	memcpy(b, "TCh1", 4);
	b[4] = (uint8_t)what;
	b[5] = (uint8_t)kind;
	memset(b + 6, 0x40 + kind, 6);
	return b + 12;
}
static inline uint32_t co_ip(int kind) { return 0x0001A8C0u | (uint32_t)(20 + kind) << 24; }
static inline uint32_t co_now(void) { return app_time() + 946684800u; }

// One says that it is there, with a board like this one's
static inline void co_hello(int kind, const char *name)
{
	uint8_t b[CHAT_PACKET], *o = co_from(b, 1, kind);
	o = co_le(co_le(co_le(co_le(o, (uint64_t)chat_count(), 1), 1, 1), co_now(), 4), chat_digest(), 8);
	chat_heard(b, (size_t)(co_named(o, name) - b), co_ip(kind), CHAT_PORT);
}
// ... posts, so many seconds ago, with a photo or without; flags: CHAT_GONE, one that it takes down
static inline void co_post(int kind, uint64_t id, int flags, uint32_t ago, const char *who, const char *text, const uint8_t *jpg, size_t n, int w, int h)
{
	uint8_t b[CHAT_PACKET], *o = co_from(b, 4, kind);
	o = co_named(co_named(co_le(co_le(co_le(co_le(o, id, 8), (uint64_t)flags, 1), (uint64_t)kind, 1), co_now() - ago, 4), who), "");
	o = co_le(o, strlen(text), 2);
	memcpy(o, text, strlen(text));
	o = co_le(co_le(co_le(co_le(o + strlen(text), n, 4), n ? (uint64_t)w : 0, 2), n ? (uint64_t)h : 0, 2), n ? inbox_crc32(jpg, (uint32_t)n) : 0, 4);
	chat_heard(b, (size_t)(o - b), co_ip(kind), CHAT_PORT);
}
static inline void co_says(int kind, uint64_t id, uint32_t ago, const char *who, const char *text)
{
	co_post(kind, id, 0, ago, who, text, NULL, 0, 0, 0);
}

#endif
