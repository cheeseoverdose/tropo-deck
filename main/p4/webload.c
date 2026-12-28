// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "webload.h"
#include "webfix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mmu_map.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rvruntime-frames.h"

#define MAP_PAGE (64u << 10)		// the P4 maps memory by these
static const char *TAG = "web";
static uint8_t *text, *data, *fonts;
static void *seen_at;			// where the code is run: the same memory, at another address
static uint32_t code0, code1;

// ---- What it does when it can't go on ---------------------------------------------------------------------------------
static TaskHandle_t runner;
static void (*fall)(void);
static struct { uint32_t cause, at, what; } hurt;

void __real_xt_unhandled_exception(void *frame);
void IRAM_ATTR __wrap_xt_unhandled_exception(void *frame)
{
	RvExcFrame *const f = frame;
	// (only in its own code: in the P4's it may have hold of something that others wait for)
	if (fall && runner && xTaskGetCurrentTaskHandle() == runner && f->mepc >= code0 && f->mepc < code1) {
		hurt.cause = f->mcause;
		hurt.at = f->mepc - code0;
		hurt.what = f->mtval;
		f->mepc = (uint32_t)fall;
		f->sp &= ~15u;
		return;
	}
	__real_xt_unhandled_exception(frame);
}

void webload_net(void (*fell)(void))
{
	if (hurt.cause || hurt.at)
		ESP_LOGE(TAG, "the engine fell: cause %lu at %lx, %lx", (unsigned long)hurt.cause, (unsigned long)hurt.at, (unsigned long)hurt.what);
	memset(&hurt, 0, sizeof(hurt));
	runner = xTaskGetCurrentTaskHandle();
	fall = fell;
}

bool webload_break(void)
{
	const TaskHandle_t t = runner;
	bool did = false;
	if (!t || !fall || t == xTaskGetCurrentTaskHandle())
		return false;
	vTaskSuspend(t);
	for (int i = 0; i < 20 && eTaskGetState(t) != eSuspended; i++)
		vTaskDelay(1);
	vTaskDelay(1);			// (it may have been running on the other core: until it is off it, and all of it is put away)
	RvExcFrame *const f = *(RvExcFrame **)(void *)t;	// (a task's first word: where what it was at is put away)
	if (f->mepc >= code0 && f->mepc < code1) {
		f->mepc = (uint32_t)fall;
		did = true;
	}
	vTaskResume(t);
	return did;
}

// ---- Bringing it in -----------------------------------------------------------------------------------------------------
static const esp_partition_t *place(void)
{
	return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "web");
}

// Where memory is seen can only be changed by a task whose own stack is in the chip, as the caches stand still for it: this
// browser's is outside. n 0: it isn't to be seen at seen_at any more
typedef struct {
	TaskHandle_t who;
	esp_paddr_t pa;
	size_t n;
	esp_err_t r;
	volatile bool done;
} remap_t;
static void remap_task(void *arg)
{
	remap_t *const m = arg;
	const TaskHandle_t who = m->who;
	if (m->n)
		m->r = esp_mmu_map(m->pa, m->n, MMU_TARGET_PSRAM0, MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ | MMU_MEM_CAP_32BIT, ESP_MMU_MMAP_FLAG_PADDR_SHARED, &seen_at);
	else
		m->r = esp_mmu_unmap(seen_at);
	m->done = true;
	xTaskNotifyGive(who);
	vTaskDelete(NULL);
}
static bool remap(esp_paddr_t pa, size_t n)
{
	remap_t m = { .who = xTaskGetCurrentTaskHandle(), .pa = pa, .n = n, .r = ESP_FAIL };
	if (xTaskCreatePinnedToCore(remap_task, "web map", 4096, &m, 5, NULL, 1) != pdPASS)
		return false;
	while (!m.done)			// (others may wake this one too)
		(void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	return m.r == ESP_OK;
}

static uint8_t *big(size_t align, size_t n) { return heap_caps_aligned_alloc(align, (n + align - 1) & ~(align - 1), MALLOC_CAP_SPIRAM); }

bool webload(web_loaded_t *l, char *why, size_t n)
{
	const esp_partition_t *const p = place();
	web_head_t h;
	uint8_t *img = NULL;
	webunload();
	if (!p || esp_partition_read(p, 0, &h, sizeof(h)) != ESP_OK || !web_whole(&h, p->size)) {
		snprintf(why, n, "The browser isn't in this P4's flash. It comes with the whole image.");
		return false;
	}
	const size_t text_n = (h.text + MAP_PAGE - 1) & ~(size_t)(MAP_PAGE - 1), at = sizeof(h);
	text = big(MAP_PAGE, text_n);
	data = big(WEB_PAGE, h.data + h.zeros);
	fonts = big(128, h.fonts);
	img = big(128, sizeof(h) + h.text + h.data + h.fixes);	// (web_fix goes through the lists behind the parts: here, until it has)
	bool ok = text && data && fonts && img;
	if (!ok)
		snprintf(why, n, "There isn't enough memory free for it.");
	if (ok && (esp_partition_read(p, 0, img, at + h.text + h.data + h.fixes) != ESP_OK ||
		   esp_partition_read(p, at + h.text + h.data + h.fixes, fonts, h.fonts) != ESP_OK ||
		   esp_rom_crc32_le(esp_rom_crc32_le(0, img + at, h.text + h.data + h.fixes), fonts, h.fonts) != h.crc)) {
		snprintf(why, n, "The browser in this P4's flash is spoilt. Put the whole image on again.");
		ok = false;
	}
	if (ok) {
		esp_paddr_t pa = 0;
		mmu_target_t t = MMU_TARGET_PSRAM0;
		memcpy(text, img + at, h.text);
		memcpy(data, img + at + h.text, h.data);
		memset(data + h.data, 0, h.zeros);
		// A program isn't run from where the memory was handed out: the P4 lets nothing be run from there. It is run from the same
		// memory at another address, where nothing can be written
		ok = esp_mmu_vaddr_to_paddr(text, &pa, &t) == ESP_OK && t == MMU_TARGET_PSRAM0 && !(pa % MAP_PAGE) &&
		     remap(pa, text_n) &&
		     web_fix((const web_head_t *)(const void *)img, text, (uint32_t)seen_at, data, (uint32_t)data) &&
		     esp_cache_msync(text, text_n, ESP_CACHE_MSYNC_FLAG_DIR_C2M) == ESP_OK &&
		     esp_cache_msync(seen_at, text_n, ESP_CACHE_MSYNC_FLAG_DIR_M2C) == ESP_OK &&
		     esp_cache_msync(seen_at, text_n, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST) == ESP_OK;
		if (!ok)
			snprintf(why, n, "The browser couldn't be made ready to run.");
	}
	free(img);
	if (!ok) {
		webunload();
		return false;
	}
	code0 = (uint32_t)seen_at;
	code1 = code0 + h.text;
	l->way_in = (const web_engine_t *(*)(const web_host_t *))(code0 + h.entry);
	l->fonts = fonts;
	l->fonts_n = h.fonts;
	return true;
}

void webunload(void)
{
	fall = NULL;
	code0 = code1 = 0;
	if (seen_at && !remap(0, 0)) {
		// (it is still to be seen there: what is there has to stay, or somebody else's would be run)
		ESP_LOGE(TAG, "the engine's memory is kept");
		text = NULL;
	}
	seen_at = NULL;
	free(text);
	free(data);
	free(fonts);
	text = data = fonts = NULL;
}

#else
// On a computer it is a library of its own, brought in anew each time as it is on the P4
#include <dlfcn.h>
static void *lib;
static uint8_t *fonts;
const char *webload_engine = "../browser/build/host/libweb.so", *webload_fonts = "../browser/fonts/web.fonts";
bool webload(web_loaded_t *l, char *why, size_t n)
{
	long k = 0;
	webunload();
	FILE *f = fopen(webload_fonts, "rb");
	if (f && fseek(f, 0, SEEK_END) == 0 && (k = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
		fonts = malloc((size_t)k);
		if (fonts && fread(fonts, 1, (size_t)k, f) != (size_t)k)
			k = 0;
	}
	if (f)
		fclose(f);
	lib = fonts && k > 0 ? dlopen(webload_engine, RTLD_NOW | RTLD_LOCAL) : NULL;
	void *const in = lib ? dlsym(lib, "web_engine") : NULL;
	if (!in) {
		webunload();
		snprintf(why, n, "The browser isn't in this P4's flash. It comes with the whole image.");
		return false;
	}
	*l = (web_loaded_t){ .fonts = fonts, .fonts_n = (size_t)k };
	memcpy(&l->way_in, &in, sizeof(in));
	return true;
}
void webunload(void)
{
	if (lib)
		dlclose(lib);
	lib = NULL;
	free(fonts);
	fonts = NULL;
}
void webload_net(void (*fell)(void)) { (void)fell; }
bool webload_break(void) { return false; }
#endif
