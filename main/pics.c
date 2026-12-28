// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "pics.h"
#include "app.h"
#include "chat.h"
#include "jpgenc.h"
#include "picture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#define KEEP 14				// so many pictures are kept as they were drawn last
#define PATH 200
typedef struct {
	uint64_t key;
	uint32_t used;			// when it was asked for last. 0: a free place
	int room_w, room_h, w, h;
	uint8_t state;			// PIC_*
	bool busy, drop;		// it is being made; it isn't wanted any more
	uint16_t *px;
	char path[PATH];
} pic_t;
static EXT_BSS pic_t P[KEEP];
static uint32_t turn_no;		// (a clock that only this moves)

static struct { uint8_t state; char path[PATH]; uint8_t *jpg; uint32_t n; uint16_t w, h; } pack;

// ---- Files --------------------------------------------------------------------------------------------------------------
typedef struct { FILE *f; uint32_t at, size; } file_t;

static bool open_(file_t *f, const char *path)
{
	memset(f, 0, sizeof(*f));
	f->f = fopen(path, "rb");
	const long n = f->f && fseek(f->f, 0, SEEK_END) == 0 ? ftell(f->f) : 0;
	if (n > 0 && fseek(f->f, 0, SEEK_SET) == 0) {
		(void)setvbuf(f->f, NULL, _IOFBF, 4096);
		f->size = (uint32_t)n;
		return true;
	}
	if (f->f)
		fclose(f->f);
	return false;
}

static size_t rd(void *ctx, uint32_t at, uint8_t *buf, size_t n)
{
	file_t *f = ctx;
#ifdef ESP_PLATFORM
	static uint32_t reads;
	if (!(++reads & 31))
		vTaskDelay(1);		// (a big one takes seconds: those below it have their turn)
#endif
	if (at != f->at && fseek(f->f, (long)at, SEEK_SET) != 0)
		return 0;
	const size_t got = fread(buf, 1, n, f->f);
	f->at = at + (uint32_t)got;
	return got;
}

// ---- One to be shown ------------------------------------------------------------------------------------------------------
static bool show_one(void)
{
	pic_t *p = NULL;
	char path[PATH];
	int rw, rh, w = 0, h = 0;
	app_lock();
	for (int i = 0; i < KEEP; i++)			// the one that was asked for last is looked at now
		if (P[i].used && P[i].state == PIC_COMING && !P[i].busy && (!p || P[i].used > p->used))
			p = &P[i];
	if (p) {
		p->busy = true;
		rw = p->room_w;
		rh = p->room_h;
		memcpy(path, p->path, sizeof(path));
	}
	app_unlock();
	if (!p)
		return false;
	file_t f;
	pic_info_t i;
	uint16_t *px = NULL;
	if (open_(&f, path)) {
		if (pic_info(rd, &f, &i) && i.plain) {
			pic_fit(i.w, i.h, i.turn, rw, rh, false, &w, &h);
			px = malloc((size_t)w * (size_t)h * 2);
			const pic_to_t to = { .w = w, .h = h, .turn = i.turn, .px = px, .stride = w };
			if (px && !pic_draw(rd, &f, &to, 1)) {
				free(px);
				px = NULL;
			}
		}
		fclose(f.f);
	}
	app_lock();
	p->busy = false;
	if (p->drop) {
		free(px);
		memset(p, 0, sizeof(*p));
	} else {
		p->px = px;
		p->w = w;
		p->h = h;
		p->state = px ? PIC_HERE : PIC_NONE;
	}
	app_unlock();
	ui_dirty_from_task();
	return true;
}

// ---- One to be packed -----------------------------------------------------------------------------------------------------
// What a camera writes beside the picture is left out: when, where, a small copy, notes. How its colors were made (0xEE) stays
static uint32_t bare(uint8_t *b, uint32_t n)
{
	uint32_t in = 2, out = 2;
	while (in + 4 <= n && b[in] == 0xFF) {
		if (b[in + 1] == 0xFF) {
			in++;
			continue;
		}
		const uint8_t m = b[in + 1];
		if (m == 0xDA) {		// the picture itself, to the end
			memmove(b + out, b + in, n - in);
			return out + n - in;
		}
		const uint32_t len = 2u + ((uint32_t)b[in + 2] << 8 | b[in + 3]);
		if (len < 4 || in + len > n)
			break;
		if (!((m >= 0xE1 && m <= 0xEF && m != 0xEE) || m == 0xFE)) {
			memmove(b + out, b + in, len);
			out += len;
		}
		in += len;
	}
	return 0;
}

typedef struct { const uint8_t *rgb; int w; } whole_t;
static void rows(void *ctx, int y, int n, uint8_t *rgb)
{
	const whole_t *m = ctx;
	memcpy(rgb, m->rgb + (size_t)y * (size_t)m->w * 3, (size_t)n * (size_t)m->w * 3);
}

static uint8_t *packed(file_t *f, uint32_t *n, int *w, int *h)
{
	static const uint8_t quality[] = { 82, 72, 60, 48, 36, 24 };
	static const uint16_t side[] = { CHAT_SIDE, 1024, 800, 640, 480 };	// (as large as there is memory for)
	pic_info_t i;
	if (!pic_info(rd, f, &i) || !i.plain)
		return NULL;
	if (f->size <= CHAT_PHOTO && !i.turn && i.w <= CHAT_SIDE && i.h <= CHAT_SIDE) {	// it does as it is
		uint8_t *b = malloc(f->size);
		if (b && rd(f, 0, b, f->size) == f->size && (*n = i.says ? bare(b, f->size) : f->size) != 0) {
			*w = i.w;
			*h = i.h;
			return b;
		}
		free(b);
	}
	for (size_t s = 0; s < sizeof(side) / sizeof(side[0]); s++) {
		pic_fit(i.w, i.h, i.turn, side[s], side[s], false, w, h);
		uint8_t *rgb = malloc((size_t)*w * (size_t)*h * 3), *out = NULL;
		if (!rgb)
			continue;
		const pic_to_t to = { .w = *w, .h = *h, .turn = i.turn, .rgb = rgb };
		whole_t m = { rgb, *w };
		size_t k = 0;
		const bool ok = pic_draw(rd, f, &to, 1);
		for (size_t q = 0; ok && !out && q < sizeof(quality); q++)
			jpg_encode_mem((jpg_enc_t){ .w = *w, .h = *h, .quality = quality[q], .tight = true, .rows = rows, .ctx = &m }, CHAT_PHOTO, &out, &k);
		free(rgb);
		*n = (uint32_t)k;
		if (out || !ok)
			return out;
	}
	return NULL;
}

static bool pack_one(void)
{
	if (pack.state != PACK_GOING)
		return false;
	file_t f;
	uint8_t *jpg = NULL;
	uint32_t n = 0;
	int w = 0, h = 0;
	if (open_(&f, pack.path)) {
		jpg = packed(&f, &n, &w, &h);
		fclose(f.f);
	}
	app_lock();
	pack.jpg = jpg;
	pack.n = n;
	pack.w = (uint16_t)w;
	pack.h = (uint16_t)h;
	pack.state = jpg ? PACK_DONE : PACK_FAILED;
	app_unlock();
	ui_dirty_from_task();
	return true;
}

bool pics_step(void) { return pack_one() || show_one(); }

// ---- The task -----------------------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static TaskHandle_t task;
static void pics_task(void *arg)
{
	(void)arg;
	for (int idle = 0;;) {
		if (pics_step()) {
			idle = 0;
			vTaskDelay(1);
			continue;
		}
		vTaskDelay(pdMS_TO_TICKS(50));
		if (++idle < 60)
			continue;
		app_lock();			// three seconds with nothing to do: it goes, and its memory with it
		bool more = pack.state == PACK_GOING;
		for (int i = 0; i < KEEP; i++)
			more |= P[i].used && P[i].state == PIC_COMING;
		if (!more)
			task = NULL;
		app_unlock();
		if (!more)
			vTaskDelete(NULL);
		idle = 0;
	}
}
static void poke(void)			// (locked)
{
	if (!task && xTaskCreatePinnedToCore(pics_task, "pics", 8192, NULL, 1, &task, 1) != pdPASS)
		task = NULL;		// (no memory for it now: asked for again the next time that something is drawn)
}
#else
static void poke(void) {}
#endif

// ---- For the screens ------------------------------------------------------------------------------------------------------
const uint16_t *pics_get(uint64_t key, const char *path, int room_w, int room_h, int *w, int *h, int *state)
{
	pic_t *p = NULL, *old = NULL;
	app_lock();
	for (int i = 0; i < KEEP && !p; i++) {
		pic_t *q = &P[i];
		if (q->used && !q->drop && q->key == key && q->room_w == room_w && q->room_h == room_h)
			p = q;
		else if (!q->busy && (!old || q->used < old->used))
			old = q;
	}
	if (!p && old) {
		free(old->px);
		memset(old, 0, sizeof(*old));
		p = old;
		p->key = key;
		p->room_w = room_w;
		p->room_h = room_h;
		p->state = (size_t)snprintf(p->path, sizeof(p->path), "%s", path) < sizeof(p->path) ? PIC_COMING : PIC_NONE;
	}
	const uint16_t *px = NULL;
	*state = PIC_COMING;
	if (p) {
		p->used = ++turn_no;
		*w = p->w;
		*h = p->h;
		*state = p->state;
		px = p->px;
		if (p->state == PIC_COMING)
			poke();
	}
	app_unlock();
	return px;
}

void pics_let_go(void)
{
	app_lock();
	for (int i = 0; i < KEEP; i++) {
		if (P[i].busy) {
			P[i].drop = true;
			continue;
		}
		free(P[i].px);
		memset(&P[i], 0, sizeof(P[i]));
	}
	app_unlock();
}

bool pics_pack(const char *path)
{
	app_lock();
	const bool ok = pack.state != PACK_GOING;
	if (ok) {
		free(pack.jpg);
		pack.jpg = NULL;
		pack.state = (size_t)snprintf(pack.path, sizeof(pack.path), "%s", path) < sizeof(pack.path) ? PACK_GOING : PACK_FAILED;
		poke();
	}
	app_unlock();
	return ok;
}

int pics_packed(uint8_t **jpg, uint32_t *n, uint16_t *w, uint16_t *h)
{
	app_lock();
	const int s = pack.state;
	if (s == PACK_GOING)
		poke();
	if (s == PACK_DONE) {
		*jpg = pack.jpg;
		*n = pack.n;
		*w = pack.w;
		*h = pack.h;
		pack.jpg = NULL;
	}
	if (s != PACK_GOING)
		pack.state = PACK_NONE;
	app_unlock();
	return s;
}
