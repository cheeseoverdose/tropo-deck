// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The Kestrel DROP's side of the app: see kestrel.h. A reading goes to the weather module as the NMEA MDA sentence
// a Kestrel bridge gives a DM-32UV, so everything downstream is the code those radios already run.
#include "kestrel.h"
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KES_VERSION 1
typedef struct {
	uint8_t version;
	kes_dev_t dev;
	uint8_t send_wx;
} kes_store_t;
static kes_store_t cfg;

static bool stack_ok, stack_tried;
static char stack_why[56];	// it didn't start, for this reason; "" when it did, or hasn't been tried
static kes_status_t st;
static kes_found_t found[KES_FOUND];
static int nfound;
static bool find_on, forget_req;
static bl_kestrel_t last;
static uint32_t last_ms;

static void save(void)
{
	cfg.version = KES_VERSION;
	hw_kv_set("kestrel", &cfg, sizeof(cfg));
}

// What the status says while the stack has nothing to say of its own
static void idle_text(void)
{
	st.state = !cfg.dev.on ? KS_OFF : cfg.dev.known ? KS_LOOKING : KS_NONE;
	st.failed = stack_why[0] != 0;
	snprintf(st.text, sizeof(st.text), "%s", st.failed ? stack_why : !cfg.dev.on ? "Off" :
		 cfg.dev.known ? "Looking for it" : "Looking for a Kestrel DROP");
}

// Bluetooth is brought up the first time something needs it (the Kestrel turned on, or a search for one) and then
// stays up, idle when there is nothing to do. A T-Deck that never uses a Kestrel never spends the memory or the
// battery on it. Called from the screens' task only, and never with the lock held: the stack takes a moment to start
// True: it was tried just now
static bool need_stack(void)
{
	if (stack_tried)
		return false;
	stack_tried = true;
	stack_why[0] = 0;
	stack_ok = kestrel_stack_start();
	if (!stack_ok)
		snprintf(stack_why, sizeof(stack_why), "Bluetooth didn't start");
	return true;
}

#if KD_TDP4
void kestrel_rest(void)
{
	static uint32_t idle_ms;		// 0: something needs it
	if (!stack_ok || cfg.dev.on || find_on) {
		idle_ms = 0;
	} else if (!idle_ms) {
		idle_ms = hw_ms() ? hw_ms() : 1;
	} else if (hw_ms() - idle_ms > 60000u) {
		stack_tried = stack_ok = false;
		kestrel_stack_stop();
	}
}
#endif

void kestrel_init(void)
{
	memset(&cfg, 0, sizeof(cfg));
	if (!hw_kv_get("kestrel", &cfg, sizeof(cfg)) || cfg.version != KES_VERSION)
		memset(&cfg, 0, sizeof(cfg));
	cfg.dev.name[sizeof(cfg.dev.name) - 1] = 0;
	stack_tried = stack_ok = false;
	stack_why[0] = 0;
	if (cfg.dev.on)
		need_stack();
	idle_text();
	app_wx_sources();
}

bool kestrel_available(void) { return !stack_tried || stack_ok; }

void kestrel_dev(kes_dev_t *out)
{
	app_lock();
	*out = cfg.dev;
	app_unlock();
}

void kestrel_status(kes_status_t *out)
{
	app_lock();
	*out = st;
	app_unlock();
}

void kestrel_set_on(bool on)
{
	if (on)
		need_stack();
	app_lock();
	cfg.dev.on = on;
	save();
	idle_text();
	app_unlock();
	app_wx_sources();
}

void kestrel_forget(void)
{
	app_lock();
	if (cfg.dev.known)
		forget_req = true;
	bool on = cfg.dev.on;
	memset(&cfg.dev, 0, sizeof(cfg.dev));
	cfg.dev.on = on;
	save();
	idle_text();
	app_unlock();
}

void kestrel_find(bool on)
{
	bool tried = on && need_stack();
	app_lock();
	find_on = on;	// the list keeps what was heard: kestrel_found gives the last half minute's
	if (tried)
		idle_text();
	app_unlock();
}

static int found_cmp(const void *a, const void *b)
{
	const kes_found_t *x = a, *y = b;
	if (x->kestrel != y->kestrel)
		return x->kestrel ? -1 : 1;
	return y->rssi - x->rssi;
}

int kestrel_found(kes_found_t *out, int max)
{
	app_lock();
	int n = 0;
	for (int i = 0; i < nfound && n < max; i++)
		if (hw_ms() - found[i].ms < 30000u)
			out[n++] = found[i];
	app_unlock();
	qsort(out, (size_t)n, sizeof(*out), found_cmp);
	return n;
}

static void take(const uint8_t addr[6], uint8_t type, const char *name)
{
	kes_dev_t *d = &cfg.dev;
	if (d->known && memcmp(d->addr, addr, 6) != 0)
		forget_req = true;	// the one before: its connection goes
	memcpy(d->addr, addr, 6);
	d->addr_type = type;
	d->known = true;
	snprintf(d->name, sizeof(d->name), "%s", name[0] ? name : "Kestrel DROP");
	save();
	idle_text();
}

void kestrel_take(const kes_found_t *f)
{
	need_stack();
	app_lock();
	cfg.dev.on = true;
	take(f->addr, f->addr_type, f->name);
	app_unlock();
	app_wx_sources();
}

bool kestrel_reading(bl_kestrel_t *out, uint32_t *ms)
{
	app_lock();
	*out = last;
	if (ms)
		*ms = last_ms;
	bool have = last_ms != 0;
	app_unlock();
	return have;
}

bool kestrel_send_wx(void) { return cfg.send_wx != 0; }

void kestrel_set_send_wx(bool on)
{
	app_lock();
	cfg.send_wx = on ? 1 : 0;
	save();
	app_unlock();
}

// ---- From the stack -----------------------------------------------------------------------------------------------
void kesc_wants(kesc_wants_t *w)
{
	app_lock();
	memset(w, 0, sizeof(*w));
	w->find = find_on;
	w->dev = cfg.dev;
	w->forget = forget_req;
	forget_req = false;
	app_unlock();
}

void kesc_state(uint8_t state, const char *text)
{
	app_lock();
	st.state = state;
	snprintf(st.text, sizeof(st.text), "%s", text);
	app_unlock();
	ui_dirty_from_task();
}

void kesc_failed(const char *why)
{
	app_lock();
	snprintf(stack_why, sizeof(stack_why), "%s", why);
	stack_tried = false;
	idle_text();
	app_unlock();
	ui_dirty_from_task();
}

void kesc_heard(const uint8_t addr[6], uint8_t type, int8_t rssi, const bl_adv_t *adv)
{
	bool is = bl_is_kestrel(adv), dirty = false;
	app_lock();
	// the Find list
	int i;
	for (i = 0; i < nfound; i++)
		if (memcmp(found[i].addr, addr, 6) == 0)
			break;
	if (i == nfound) {
		if (nfound < KES_FOUND) {
			nfound++;
		} else {	// full: the one heard longest ago goes
			i = 0;
			for (int j = 1; j < nfound; j++)
				if (hw_ms() - found[j].ms > hw_ms() - found[i].ms)
					i = j;
		}
		memset(&found[i], 0, sizeof(found[i]));
		memcpy(found[i].addr, addr, 6);
		dirty = find_on;
	}
	found[i].addr_type = type;
	found[i].rssi = rssi;
	found[i].ms = hw_ms();
	if (adv->name[0])
		snprintf(found[i].name, sizeof(found[i].name), "%s", adv->name);
	if (is)
		found[i].kestrel = true;	// what it was seen to be, a name in one report and the service in another
	// the Kestrel in use, or the first one heard when none is chosen
	kes_dev_t *d = &cfg.dev;
	if (d->known && memcmp(d->addr, addr, 6) == 0) {
		st.rssi = rssi;
	} else if (d->on && !d->known && found[i].kestrel) {
		take(addr, type, found[i].name);
		dirty = true;
	}
	app_unlock();
	if (dirty)
		ui_dirty_from_task();
}

void kesc_reading(const bl_kestrel_t *k)
{
	char s[160];
	app_lock();
	last = *k;
	last_ms = hw_ms() ? hw_ms() : 1;
	st.ms = last_ms;
	bl_kestrel_mda(k, s, sizeof(s));
	app_unlock();
	weather_nmea(s, strlen(s), hw_ms());	// as a Kestrel bridge on a DM-32UV's cable: the same sentence
	ui_dirty_from_task();
}
