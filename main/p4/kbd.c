// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "kbd.h"
#include <ctype.h>
#include <string.h>

// ---- What was typed -----------------------------------------------------------------------------------------------
// Each key by itself, and with Fn, by the number the board's chip gives it: as LilyGO's own keymap has them
enum { K_MOD = 0x300 };			// ... and those that only change what the others are: this and their KB_ bit
#define MOD(bit) (uint16_t)(K_MOD | (bit))
static const struct { uint16_t key, fn; } map[KBD_KEYS + 1] = {
	{ 0, 0 },
	{ KB_F1, 0 }, { KB_F1 + 1, 0 }, { KB_F1 + 2, 0 }, { KB_F1 + 3, 0 }, { KB_F1 + 4, 0 },			// 1
	{ KB_F1 + 5, 0 }, { KB_F1 + 6, 0 }, { KB_F1 + 7, 0 }, { KB_F1 + 8, 0 }, { KB_F1 + 9, 0 },
	{ KB_ESC, 0 }, { KB_ESC, 0 }, { '1', '!' }, { '2', '@' }, { '3', '#' },					// 11
	{ '4', '$' }, { '5', '%' }, { '6', '^' }, { '7', '&' }, { '8', '*' },
	{ 'q', '\'' }, { 'w', '_' }, { 'e', '-' }, { 'r', '+' }, { 't', '=' },					// 21
	{ 'y', '\\' }, { 'u', '|' }, { 'i', ';' }, { 'o', ':' }, { 'p', '"' },
	{ MOD(KB_CAPS), 0 }, { 'a', '~' }, { 's', '[' }, { 'd', ']' }, { 'f', '{' },				// 31
	{ 'g', '}' }, { 'h', ',' }, { 'j', '`' }, { 'k', '/' }, { 'l', '?' },
	{ MOD(KB_ALT), 0 }, { 'z', 0 }, { 'x', 0 }, { 'c', 0 }, { 'v', 0 },					// 41
	{ 'b', '.' }, { 'n', '<' }, { 'm', '>' }, { MOD(KB_CTRL), 0 }, { K_UP, KB_PGUP },
	{ MOD(KB_FN), 0 }, { KB_APPS, 0 }, { MOD(KB_SHIFT), 0 }, { KB_TAB, 0 }, { ' ', ' ' },			// 51
	{ ' ', ' ' }, { ' ', ' ' }, { MOD(KB_FN), 0 }, { K_LEFT, KB_HOME }, { K_DOWN, KB_PGDN },
	{ KB_F1 + 10, 0 }, { '9', '(' }, { K_BKSP, 0 }, { K_ENTER, 0 }, { KB_REC, 0 },				// 61
	{ K_ENTER, 0 }, { '0', ')' }, { K_RIGHT, KB_END },
};
#define REP_FIRST	420u		// held this long it comes again, ms ...
#define REP_NEXT	60u		// ... and then this often

static uint16_t code_of(int n, uint8_t mods)
{
	const uint16_t k = map[n].key, fn = map[n].fn;
	if (mods & KB_FN && fn)
		return fn;
	if (k >= 'a' && k <= 'z')
		return !(mods & KB_SHIFT) != !(mods & KB_CAPS) ? (uint16_t)toupper(k) : k;
	if (k >= '0' && k <= '9' && mods & KB_SHIFT)	// (as on any keyboard; the marks are on those keys)
		return fn;
	return k;
}
static bool repeats(uint16_t c)		// not Enter, Esc and the like: once is what is meant
{
	return (c >= ' ' && c < 0x7F) || c == K_BKSP || (c >= K_UP && c <= K_RIGHT) || c == KB_PGUP || c == KB_PGDN;
}
static bool put(kbd_t *k, uint16_t c, bool down, bool again, uint32_t ms)	// false: there is no room for it
{
	const unsigned in = atomic_load_explicit(&k->in, memory_order_relaxed);
	const unsigned n = in - atomic_load_explicit(&k->out, memory_order_acquire);
	// One that comes again waits until the last has been taken: a screen that takes long to draw isn't run after for seconds.
	// And there is always room for the keys that are down to come up
	if (n >= KBD_WAITING - (down ? 16u : 0u) || (again && n))
		return false;
	k->q[in % KBD_WAITING] = (hw_key_t){ .ms = ms, .key = c, .mods = k->mods, .down = down, .again = again };
	atomic_store_explicit(&k->in, in + 1, memory_order_release);
	return true;
}
bool kbd_next(kbd_t *k, hw_key_t *e)
{
	const unsigned out = atomic_load_explicit(&k->out, memory_order_relaxed);
	if (out == atomic_load_explicit(&k->in, memory_order_acquire))
		return false;
	*e = k->q[out % KBD_WAITING];
	atomic_store_explicit(&k->out, out + 1, memory_order_release);
	return true;
}

// What is down of those that say something as long as they are, whatever was typed with them
static void still_down(kbd_t *k)
{
	uint8_t mods = k->mods & KB_CAPS, con = 0;
	for (int n = 1; n <= KBD_KEYS; n++) {
		if (!k->as[n])
			continue;
		const uint16_t c = map[n].key;
		if (c >= K_MOD && c != MOD(KB_CAPS))
			mods |= (uint8_t)c;
		con |= c == ' ' ? KB_BAR : c == K_LEFT ? KB_DOT : c == K_RIGHT ? KB_DASH : 0;
	}
	if (mods & KB_SHIFT)		// (an arrow with that is for the screens: to go from one button to the next)
		con &= KB_BAR;
	k->mods = mods;
	atomic_store(&k->contacts, con);
}

void kbd_event(kbd_t *k, int n, bool down, uint32_t ms)
{
	if (n < 1 || n > KBD_KEYS || down == (k->as[n] != 0))	// (one that is down can't go down)
		return;
	if (!down) {
		const uint16_t c = k->as[n];
		k->as[n] = 0;
		still_down(k);
		if (k->rep == n)
			k->rep = 0;
		if (c < K_MOD)
			put(k, c, false, false, ms);
		return;
	}
	const uint16_t c = code_of(n, k->mods);
	k->as[n] = c;
	if (c == MOD(KB_CAPS))
		k->mods ^= KB_CAPS;
	still_down(k);
	if (c >= K_MOD)
		return;
	if (!put(k, c, true, false, ms)) {
		k->as[n] = K_MOD;	// (then nobody is told that it comes up, either)
		return;
	}
	k->rep = repeats(c) ? (uint8_t)n : 0;
	k->rep_ms = ms + REP_FIRST;
}

void kbd_held(kbd_t *k, uint32_t ms)
{
	if (!k->rep || (int32_t)(ms - k->rep_ms) < 0)
		return;
	k->rep_ms = ms + REP_NEXT;
	put(k, k->as[k->rep], true, true, ms);
}

void kbd_all_up(kbd_t *k, uint32_t ms)
{
	for (int n = 1; n <= KBD_KEYS; n++)
		if (k->as[n])
			kbd_event(k, n, false, ms);
}

// ---- The board: its two wires --------------------------------------------------------------------------------------
// I2C at a little under 100 kHz: at each change half a clock's wait, and the clock is waited for when it is let go of, as
// a chip may hold it down for a while
#define HALF 5				// microseconds
static bool clock_up(const kb_wires_t *w)
{
	w->scl(true);
	for (int i = 0; !w->scl_up(); i++) {
		if (i >= 100)
			return false;
		w->wait_us(HALF);
	}
	w->wait_us(HALF);
	return true;
}
static void clock_down(const kb_wires_t *w)
{
	w->scl(false);
	w->wait_us(HALF);
}
static bool begin(const kb_wires_t *w)	// also in the middle, for the way back
{
	w->sda(true);
	w->wait_us(HALF);
	if (!clock_up(w) || !w->sda_up())
		return false;
	w->sda(false);
	w->wait_us(HALF);
	clock_down(w);
	return true;
}
static void end(const kb_wires_t *w)
{
	w->sda(false);
	w->wait_us(HALF);
	clock_up(w);
	w->sda(true);
	w->wait_us(HALF);
}
static bool give(const kb_wires_t *w, uint8_t b)	// false: nobody took it
{
	for (int i = 7; i >= 0; i--) {
		w->sda(b >> i & 1);
		w->wait_us(1);
		if (!clock_up(w))
			return false;
		clock_down(w);
	}
	w->sda(true);
	w->wait_us(1);
	const bool ok = clock_up(w) && !w->sda_up();
	clock_down(w);
	return ok;
}
static bool take(const kb_wires_t *w, uint8_t *b, bool last)
{
	int v = 0;
	w->sda(true);
	for (int i = 0; i < 8; i++) {
		if (!clock_up(w))
			return false;
		v = v << 1 | (w->sda_up() ? 1 : 0);
		clock_down(w);
	}
	w->sda(last);			// taken: go on; the last is left without a word
	w->wait_us(1);
	const bool ok = clock_up(w);
	clock_down(w);
	w->sda(true);
	*b = (uint8_t)v;
	return ok;
}
static void clear(const kb_wires_t *w)	// a chip that was cut off in the middle of a byte lets go once it is through with it
{
	w->sda(true);
	for (int i = 0; i < 9 && !w->sda_up(); i++) {
		clock_down(w);
		clock_up(w);
	}
	end(w);
}

static bool reg_set(const kb_wires_t *w, uint8_t chip, uint8_t reg, uint8_t v)
{
	const bool ok = begin(w) && give(w, (uint8_t)(chip << 1)) && give(w, reg) && give(w, v);
	end(w);
	return ok;
}
static bool reg_get(const kb_wires_t *w, uint8_t chip, uint8_t reg, uint8_t *v, int n)	// n of them, one after another
{
	bool ok = begin(w) && give(w, (uint8_t)(chip << 1)) && give(w, reg) && begin(w) && give(w, (uint8_t)(chip << 1 | 1));
	for (int i = 0; i < n && ok; i++)
		ok = take(w, &v[i], i == n - 1);
	end(w);
	return ok;
}

// The same for another chip on these two wires, which is the clock on the socket beside the header (ds3231.c): n of its registers
// from reg on, given or taken in one go. False: it didn't answer
bool kb_wire_put(const kb_wires_t *w, uint8_t chip, uint8_t reg, const uint8_t *v, int n)
{
	bool ok = begin(w) && give(w, (uint8_t)(chip << 1)) && give(w, reg);
	for (int i = 0; i < n && ok; i++)
		ok = give(w, v[i]);
	end(w);
	return ok;
}
bool kb_wire_get(const kb_wires_t *w, uint8_t chip, uint8_t reg, uint8_t *v, int n) { return reg_get(w, chip, reg, v, n); }
void kb_wire_clear(const kb_wires_t *w) { clear(w); }

// ---- ... and its two chips -------------------------------------------------------------------------------------------
// The expander, an XL9555. Its first eight pins: 0 the supply of the board's other radios (on), 1 and 2 theirs too, 3 to 5
// the small lights (low is on), 6 the key chip's reset (low), 7 another radio's
#define XL		0x20
#define XL_OUT		2		// what its outputs are
#define XL_IN		6		// which pins aren't outputs
#define P_RADIOS	0x01
#define P_LEDS		0x38
#define P_KEYS		0x40
// The key chip, a TCA8418: it looks at the keys by itself, keeps what up to ten did, and pulls its line down
#define TCA		0x34
#define TCA_CFG		0x01		// its registers count up by themselves; a key says so; the oldest goes when it is full, and that says so too
#define CFG		0xA9
#define TCA_INT		0x02		// why its line is down: ones written there take that back
#define INT_FULL	0x08
#define TCA_COUNT	0x03		// how many wait
#define TCA_EVENT	0x04		// the oldest: its number, and 0x80 when it went down. Reading it takes it out
#define TCA_ROWS	0x1D		// which of its pins the keys' rows and columns are on: seven and ten

#define LOOK_MS		2000u		// it is asked this often whether it is still as it was set up

static bool keys_on(const kb_wires_t *w)
{
	uint8_t v = 0;
	if (!reg_set(w, TCA, TCA_ROWS, 0x7F) || !reg_set(w, TCA, TCA_ROWS + 1, 0xFF) || !reg_set(w, TCA, TCA_ROWS + 2, 0x03) ||
	    !reg_set(w, TCA, TCA_CFG, CFG))
		return false;
	for (int i = 0; i < 12; i++) {	// what was pressed before anybody asked
		if (!reg_get(w, TCA, TCA_EVENT, &v, 1))
			return false;
		if (!v)
			break;
	}
	return reg_set(w, TCA, TCA_INT, 0x1F);
}

static bool set_up(kb_board_t *b)
{
	const kb_wires_t *w = b->w;
	b->odd = false;
	clear(w);
	// what each pin will be before it is an output, so nothing twitches: the lights off, the key chip in reset, no supply yet
	b->out = (uint8_t)~(P_KEYS | P_RADIOS);
	if (!reg_set(w, XL, XL_OUT, b->out))
		return false;
	b->odd = true;			// (until its keys answer too)
	if (!reg_set(w, XL, XL_IN, (uint8_t)~(P_RADIOS | P_LEDS | P_KEYS)))
		return false;
	w->wait_ms(10);
	// The board's other radios get their supply though nothing here uses them: they are on the P4's own radio's wires, and a
	// chip without a supply drags down the wires it is on. LilyGO's firmware has them on as well, and asleep (hw_p4_kb.c)
	b->out |= P_KEYS | P_RADIOS;
	if (!reg_set(w, XL, XL_OUT, b->out))
		return false;
	w->wait_ms(10);
	if (!keys_on(w))
		return false;
	b->odd = false;
	return true;
}

void kb_start(kb_board_t *b, const kb_wires_t *w)
{
	memset(b, 0, sizeof(*b));
	b->w = w;
}

bool kb_leds(kb_board_t *b, int leds)
{
	const uint8_t out = (uint8_t)((b->out | P_LEDS) & ~(leds << 3 & P_LEDS));
	if (!b->on)
		return false;
	if (out == b->out)
		return true;
	if (!reg_set(b->w, XL, XL_OUT, out))
		return false;
	b->out = out;
	return true;
}

// What waits in the key chip. False: it didn't answer
static bool listen(kb_board_t *b, kbd_t *k, uint32_t ms)
{
	const kb_wires_t *w = b->w;
	for (int round = 0; round < 4; round++) {
		uint8_t v[3];
		// why, how many, and the first of them: three registers in a row
		if (!reg_get(w, TCA, TCA_INT, v, 3))
			return false;
		for (int n = v[1] & 15; n > 0 && v[2]; n--) {
			kbd_event(k, v[2] & 0x7F, (v[2] & 0x80) != 0, ms);
			if (n > 1 && !reg_get(w, TCA, TCA_EVENT, &v[2], 1))
				return false;
		}
		if (v[0] & INT_FULL)	// some were lost, and one of those may have been a key coming up
			kbd_all_up(k, ms);
		if (!(v[1] & 15) && !(v[0] & 0x1F))
			return true;
		// its line goes up again; and once more round, for one that came between the two
		if (!reg_set(w, TCA, TCA_INT, 0x1F))
			return false;
	}
	return true;
}

static bool as_it_was(const kb_board_t *b)	// neither chip has been without its supply for a moment
{
	uint8_t v[1];
	return reg_get(b->w, TCA, TCA_CFG, v, 1) && v[0] == CFG && reg_get(b->w, XL, XL_OUT, v, 1) && v[0] == b->out;
}

int kb_poll(kb_board_t *b, kbd_t *k, uint32_t ms)
{
	const bool up = b->w->line_up();
	if (!b->on) {
		if (!up) {
			b->up_ms = 0;
			b->odd = false;
		} else if (!b->up_ms) {
			b->up_ms = ms_mark(ms);
			b->fails = 0;
		}
		// Its line is up, and has been for as long as it takes to push the board on. At the start it is asked three times
		// even so: a key pressed while the P4 started afresh holds the line down until somebody takes it
		if ((b->fails && (int32_t)(ms - b->retry_ms) < 0) || !((up && ms - b->up_ms >= 80u) || b->first < 3))
			return KB_SAME;
		b->first += b->first < 3;
		if (!set_up(b)) {
			b->fails += b->fails < 9;
			b->retry_ms = ms + (b->fails < 5 ? 300u : 2500u);
			return KB_SAME;
		}
		b->on = true;
		b->fails = b->misses = 0;
		b->look_ms = ms;
		return KB_CAME;
	}
	bool ok = true;
	if (!up) {
		ok = listen(b, k, ms);
	} else if (ms - b->look_ms >= LOOK_MS) {
		b->look_ms = ms;
		ok = as_it_was(b);
		if (!ok) {		// (then all of it again, unless it is gone)
			kbd_all_up(k, ms);
			if (set_up(b)) {
				b->misses = 0;
				return KB_CAME;
			}
		}
	}
	b->misses = ok ? 0 : (uint8_t)(b->misses + 1);
	if (b->misses < 3)
		return KB_SAME;
	b->on = b->odd = false;		// pulled off
	b->up_ms = 0;
	b->first = 3;
	kbd_all_up(k, ms);
	return KB_WENT;
}
