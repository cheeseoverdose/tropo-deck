// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// LilyGO's keyboard board for the T-Display P4 (main/p4/kbd.c) on a computer: the driver's two wires go to a made-up board
// here, which has its two chips on them as their data sheets describe them, bit by bit: the XL9555 expander, and the
// TCA8418 that reads the keys. Keys are pressed on it, and it is pulled off and put on in the middle of things
#include "kbd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, bad;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

// ---- The board ----------------------------------------------------------------------------------------------------
static double now_us;			// time goes on only as the driver waits
static bool there = true;		// it is on
static bool keys_dead;			// its key chip isn't
static bool m_sda = true, m_scl = true;	// what the P4 does with the wires: true: let go of
static bool s_sda = true;		// ... and the board
static double held_until;		// the clock is held down by a chip until then
static int stretch;			// ... now and then, for up to this many microseconds
static uint8_t xl[8], tca[0x40];
static uint8_t fifo[10];
static int nfifo;
static bool line_down;
static int supply_first;		// what the other radios' supply pin did when it first was an output: 1 went on at once, 2 off first
static int full_times;
static void (*between)(void);		// a key pressed just after the count was read as nothing, before the line is let go of

static bool sda(void) { return m_sda && (s_sda || !there); }
static bool scl(void) { return m_scl && (!there || now_us >= held_until); }

static void tca_reset(void)
{
	memset(tca, 0, sizeof(tca));
	nfifo = 0;
	line_down = false;
}
static void power(void)
{
	memset(xl, 0, sizeof(xl));
	xl[0] = xl[1] = xl[2] = xl[3] = xl[6] = xl[7] = 0xFF;
	tca_reset();
	supply_first = 0;
}
static bool xl_pin(int p) { return xl[6] >> p & 1 ? true : xl[2] >> p & 1; }	// (an input has a weak resistor up)
static bool tca_runs(void) { return !keys_dead && xl_pin(6); }

static void push(uint8_t e)
{
	if (!there || !tca_runs() || !(tca[0x1D] | tca[0x1E] | tca[0x1F]))
		return;
	if (nfifo == 10) {			// full: with both of these bits it says so, and the oldest goes
		full_times++;
		if ((tca[1] & 0x28) == 0x28) {
			memmove(fifo, fifo + 1, 9);
			fifo[9] = e;
			tca[2] |= 0x08;
		}
	} else {
		fifo[nfifo++] = e;
		tca[2] |= 0x01;
	}
	line_down = (tca[2] & 0x01 && tca[1] & 0x01) || (tca[2] & 0x08 && tca[1] & 0x08);
}
static void key(int n, bool down) { push((uint8_t)(n | (down ? 0x80 : 0))); }

static uint8_t reg_read(int chip, uint8_t r)
{
	if (chip == 0x20)
		return xl[r & 7];
	if (r == 3)
		return (uint8_t)nfifo;
	if (r >= 4 && r <= 0x0D) {		// (each of them gives the oldest)
		if (!nfifo)
			return 0;
		const uint8_t e = fifo[0];
		memmove(fifo, fifo + 1, (size_t)--nfifo);
		return e;
	}
	return tca[r & 0x3F];
}
static void reg_write(int chip, uint8_t r, uint8_t v)
{
	if (chip == 0x20) {
		const bool ran = tca_runs();
		xl[r & 7] = v;
		if (!supply_first && !(xl[6] & 1))
			supply_first = xl[2] & 1 ? 1 : 2;
		if (ran && !tca_runs())
			tca_reset();
		return;
	}
	if (r == 2) {
		if (between) {
			void (*f)(void) = between;
			between = NULL;
			f();
			tca[2] &= (uint8_t)~v;	// the one that came with it is taken back too: its line goes up with a key waiting
		} else {
			tca[2] &= (uint8_t)~v;
		}
	} else {
		tca[r & 0x3F] = v;
	}
	line_down = (tca[2] & 0x01 && tca[1] & 0x01) || (tca[2] & 0x08 && tca[1] & 0x08);
}

// Both chips' ends of the wires
enum { IDLE, ADDR, REG, DATA, SEND, DEAF };
static struct { int st, bits, chip; uint8_t sh, reg, out; bool ack, sending; } sl;
static double t_rise, t_fall, t_start, t_stop;
static double least_high = 1e9, least_low = 1e9, least_start = 1e9, least_free = 1e9;
static int starts;
static void wires(void (*move)(void))	// one of them is moved: what the chips make of it
{
	const bool d0 = sda(), c0 = scl();
	move();
	const bool d1 = sda(), c1 = scl();
	if (c0 && c1 && d0 && !d1) {		// START
		starts++;
		if (now_us - t_rise < least_start && t_rise)
			least_start = now_us - t_rise;
		if (t_stop && now_us - t_stop < least_free)
			least_free = now_us - t_stop;
		t_start = now_us;
		sl.st = ADDR;
		sl.bits = 0;
		sl.sh = 0;
		sl.ack = false;
		s_sda = true;
		return;
	}
	if (c0 && c1 && !d0 && d1) {		// STOP
		t_stop = now_us;
		sl.st = IDLE;
		s_sda = true;
		return;
	}
	if (!c0 && c1) {			// the clock goes up: a bit is there
		if (t_fall && now_us - t_fall < least_low)
			least_low = now_us - t_fall;
		t_rise = now_us;
		if (sl.st == SEND && sl.ack) {
			if (d1)			// left without a word: it was the last
				sl.st = DEAF;
		} else if (sl.st != SEND && sl.st != IDLE && sl.st != DEAF && !sl.ack) {
			sl.sh = (uint8_t)(sl.sh << 1 | d1);
			sl.bits++;
		}
		return;
	}
	if (c0 && !c1) {			// ... and down: what is on the wire may change
		if (t_rise && now_us - t_rise < least_high && t_start < t_rise)
			least_high = now_us - t_rise;
		t_fall = now_us;
		if (!there)
			return;
		if (stretch && rand() % 9 == 0)
			held_until = now_us + rand() % stretch;
		if (sl.st == SEND) {
			if (sl.ack) {		// it was taken: the next one
				sl.ack = false;
				sl.bits = 0;
				sl.reg += sl.chip == 0x20 || tca[1] & 0x80 ? 1 : 0;
				sl.out = reg_read(sl.chip, sl.reg);
			} else if (sl.bits == 8) {
				s_sda = true;
				sl.ack = true;
				return;
			}
			s_sda = sl.out >> (7 - sl.bits) & 1;
			sl.bits++;
			return;
		}
		if (sl.st == IDLE || sl.st == DEAF)
			return;
		if (sl.ack) {			// its yes is over
			sl.ack = false;
			s_sda = true;
			sl.bits = 0;
			if (sl.st == ADDR) {
				if (sl.sh & 1) {
					sl.st = SEND;
					sl.out = reg_read(sl.chip, sl.reg);
					s_sda = sl.out >> 7 & 1;
					sl.bits = 1;
				} else {
					sl.st = REG;
				}
			} else if (sl.st == REG) {
				sl.st = DATA;
			}
			sl.sh = 0;
			return;
		}
		if (sl.bits < 8)
			return;
		if (sl.st == ADDR) {
			sl.chip = sl.sh >> 1;
			if (sl.chip != 0x20 && !(sl.chip == 0x34 && tca_runs())) {
				sl.st = DEAF;
				return;
			}
		} else if (sl.st == REG) {
			sl.reg = sl.sh;
		} else {
			reg_write(sl.chip, sl.reg, sl.sh);
			sl.reg += sl.chip == 0x20 || tca[1] & 0x80 ? 1 : 0;
		}
		sl.ack = true;
		s_sda = false;
	}
}
static bool to_;
static void mv_sda(void) { m_sda = to_; }
static void mv_scl(void) { m_scl = to_; }
static void w_sda(bool up) { to_ = up; wires(mv_sda); }
static void w_scl(bool up) { to_ = up; wires(mv_scl); }
static bool w_sda_up(void) { return sda(); }
static bool w_scl_up(void) { return scl(); }
static bool w_line(void) { return there && !line_down; }
static void nothing(void) { }
static double let_go_at;		// the clock was let go of by the chip meanwhile: that is an edge too
static double pull_at;			// ... and the board is pulled off at that moment
static void after(double us)
{
	const bool c0 = scl();
	now_us += us;
	if (pull_at && now_us >= pull_at) {
		there = false;
		pull_at = 0;
		s_sda = true;
		sl.st = IDLE;
	}
	if (!c0 && scl()) {			// (as if it had been moved just now)
		const double was = held_until;
		held_until = now_us + 1;
		const bool d = sda();
		(void)d;
		held_until = was;
		t_rise = now_us;
		if (sl.st == SEND && sl.ack) {
			if (sda())
				sl.st = DEAF;
		} else if (sl.st != SEND && sl.st != IDLE && sl.st != DEAF && !sl.ack) {
			sl.sh = (uint8_t)(sl.sh << 1 | sda());
			sl.bits++;
		}
	}
	wires(nothing);
	(void)let_go_at;
}
static void w_us(int us) { after(us); }
static void w_ms(int ms) { after(ms * 1000.0); }
static const kb_wires_t wires_ = { w_sda, w_scl, w_sda_up, w_scl_up, w_line, w_us, w_ms };

// ---- What drives it -------------------------------------------------------------------------------------------------
static kb_board_t B;
static kbd_t K;
static uint32_t ms(void) { return 1000u + (uint32_t)(now_us / 1000); }
static int came, went;
static void run(int for_ms)		// the input task: every 8 ms
{
	for (const double end = now_us + for_ms * 1000.0; now_us < end;) {
		const int e = kb_poll(&B, &K, ms());
		came += e == KB_CAME;
		went += e == KB_WENT;
		kbd_held(&K, ms());
		after(8000);
	}
}
static bool next(hw_key_t *e) { return kbd_next(&K, e); }
static int drop(void)
{
	hw_key_t e;
	int n = 0;
	while (next(&e))
		n++;
	return n;
}
static uint16_t type(int n)		// a key pressed and let go of: what it typed, or 0xFFFF when that isn't one down and one up of the same
{
	hw_key_t a, b, c;
	key(n, true);
	run(40);
	key(n, false);
	run(40);
	if (!next(&a))
		return 0;
	if (!next(&b) || next(&c) || !a.down || b.down || a.key != b.key || a.again)
		return 0xFFFF;
	return a.key;
}

// ---- The tests -----------------------------------------------------------------------------------------------------
static void test_on(void)
{
	power();
	there = false;
	kb_start(&B, &wires_);
	run(4000);
	CHECK(!B.on && !came && starts > 0 && starts < 20);	// nothing there: it asks a few times at the start, and leaves it at that
	const int was = starts;
	run(20000);
	CHECK(starts == was);
	there = true;
	power();
	run(60);
	CHECK(!B.on);			// (not before it is pushed right on)
	run(200);
	CHECK(B.on && came == 1 && !B.odd);
	// the expander: the lights off, the key chip out of its reset, the other radios' supply on, and off before that
	CHECK((xl[6] & 0x79) == 0 && (xl[6] & 0x86) == 0x86 && xl[7] == 0xFF);
	CHECK((xl[2] & 0x79) == 0x79 && supply_first == 2);
	// the key chip: seven rows and ten columns are keys, and a key pulls its line down
	CHECK(tca[0x1D] == 0x7F && tca[0x1E] == 0xFF && tca[0x1F] == 0x03 && (tca[1] & 0x81) == 0x81);
	// the wires went as slowly as I2C's plain speed asks for
	CHECK(least_high >= 4.0 && least_low >= 4.7 && least_start >= 4.0 && least_free >= 4.7);
	CHECK(!drop());
}

static void test_keys(void)
{
	// as LilyGO's keymap has them: each number's own letter, and the one with Fn. .: not a letter
	static const char plain[] = "..........\0" "..12345678" "qwertyuiop" ".asdfghjkl" ".zxcvbnm.." "....   ..." ".9....0.";
	static const char fn[] = "..........\0" "..!@#$%^&*" "'_-+=\\|;:\"" ".~[]{},`/?" ".zxcv.<>.." "....   ..." ".(....)." ;
	const char *p[2] = { plain, fn };
	int letters = 0;
	for (int f = 0; f < 2; f++) {
		if (f) {
			key(51, true);
			run(30);
		}
		for (int n = 1; n <= KBD_KEYS; n++) {
			const char c = p[f][n <= 10 ? n - 1 : n];
			if (n == 51 || n == 58 || n == 31 || n == 41 || n == 49 || n == 53)
				continue;
			const uint16_t t = type(n);
			if (c != '.') {
				CHECK(t == (uint8_t)c);
				letters++;
			} else if (f && n == 46) {
				CHECK(t == '.');
			}
		}
	}
	CHECK(letters == 2 * 39 - 1);		// (26 letters, ten figures and the space bar's three; B with Fn is the full stop)
	key(51, false);
	run(30);
	static const struct { int n; uint16_t is, fn; } odd[] = {
		{ 1, KB_F1, KB_F1 }, { 10, KB_F1 + 9, KB_F1 + 9 }, { 61, KB_F1 + 10, KB_F1 + 10 }, { 11, KB_ESC, KB_ESC }, { 12, KB_ESC, KB_ESC },
		{ 50, K_UP, KB_PGUP }, { 60, K_DOWN, KB_PGDN }, { 59, K_LEFT, KB_HOME }, { 68, K_RIGHT, KB_END }, { 52, KB_APPS, KB_APPS },
		{ 54, KB_TAB, KB_TAB }, { 63, K_BKSP, K_BKSP }, { 64, K_ENTER, K_ENTER }, { 66, K_ENTER, K_ENTER }, { 65, KB_REC, KB_REC } };
	for (unsigned i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
		CHECK(type(odd[i].n) == odd[i].is);
		key(58, true);			// the other Fn
		CHECK(type(odd[i].n) == odd[i].fn);
		key(58, false);
		run(20);
		CHECK(!drop());			// Fn by itself types nothing
	}
	// capitals: with Shift, or Caps Lock, or neither with both; the marks over the figures with Shift as well
	key(53, true);
	CHECK(type(21) == 'Q' && type(42) == 'Z' && type(13) == '!' && type(67) == ')' && type(55) == ' ');
	key(53, false);
	CHECK(type(21) == 'q' && !(K.mods & KB_SHIFT));
	CHECK(type(31) == 0 && K.mods == KB_CAPS && type(21) == 'Q' && type(13) == '1');
	key(53, true);
	CHECK(type(21) == 'q');
	key(53, false);
	CHECK(type(31) == 0 && K.mods == 0 && type(21) == 'q');
	// a key comes up as what it went down as, whatever has been let go of meanwhile
	hw_key_t e;
	key(53, true);
	key(32, true);
	run(20);
	key(53, false);
	run(20);
	key(32, false);
	run(20);
	CHECK(next(&e) && e.key == 'A' && e.down && e.mods == KB_SHIFT);
	CHECK(next(&e) && e.key == 'A' && !e.down && e.mods == 0 && !next(&e));
	// numbers nobody has
	key(0, true);
	key(69, true);
	key(80, true);
	key(97, true);
	run(30);
	CHECK(!drop() && B.on);
}

static void test_held(void)
{
	hw_key_t e;
	// held: once, then after a while again and again, for as long as it is; as fast as somebody takes them, and no faster
	key(63, true);
	run(400);
	CHECK(next(&e) && e.key == K_BKSP && e.down && !e.again && !next(&e));
	int n = 0;
	for (int t = 0; t < 1000; t += 8) {
		run(8);
		while (next(&e)) {
			CHECK(e.key == K_BKSP && e.down && e.again);
			n++;
		}
	}
	CHECK(n >= 13 && n <= 17);
	run(3000);
	CHECK(drop() == 1);
	key(63, false);
	run(20);
	CHECK(next(&e) && e.key == K_BKSP && !e.down);
	run(1000);
	CHECK(!drop());
	// Enter, Esc and those that only change the others don't
	key(64, true);
	key(53, true);
	run(2000);
	CHECK(next(&e) && e.key == K_ENTER && !next(&e));
	key(64, false);
	key(53, false);
	run(20);
	drop();
	// the ones for Morse, whatever they type
	CHECK(atomic_load(&K.contacts) == 0);
	key(59, true);
	run(20);
	CHECK(atomic_load(&K.contacts) == KB_DOT);
	key(68, true);
	run(20);
	CHECK(atomic_load(&K.contacts) == (KB_DOT | KB_DASH));
	key(59, false);
	key(56, true);
	run(20);
	CHECK(atomic_load(&K.contacts) == (KB_DASH | KB_BAR));
	key(68, false);
	key(56, false);
	run(20);
	CHECK(atomic_load(&K.contacts) == 0);
	drop();
}

static void late(void) { key(21, true); }
static void test_many(void)
{
	hw_key_t e;
	// ten things at once, in the order they were done
	for (int i = 0; i < 5; i++)
		key(21 + i, true);
	for (int i = 0; i < 5; i++)
		key(21 + i, false);
	run(8);
	for (int i = 0; i < 10; i++)
		CHECK(next(&e) && e.key == (uint16_t)"qwertqwert"[i] && e.down == (i < 5));
	CHECK(!next(&e));
	// a key that comes just as the line is being let go of isn't left waiting for the next one
	between = late;
	key(22, true);
	run(8);
	CHECK(next(&e) && e.key == 'w' && next(&e) && e.key == 'q' && !next(&e) && nfifo == 0 && !line_down);
	key(21, false);
	key(22, false);
	run(16);
	drop();
	// more than it holds: some are lost, and none is taken to be down for ever
	key(23, true);
	run(16);
	for (int i = 0; i < 6; i++) {
		key(24, true);
		key(24, false);
	}
	key(23, false);
	key(25, true);
	CHECK(full_times > 0);
	run(16);
	int down = 0;
	while (next(&e))
		down += e.down ? 1 : -1;
	CHECK(down == 0 && !K.rep && !K.mods);
	for (int n = 1; n <= KBD_KEYS; n++)
		CHECK(!K.as[n]);
	key(25, false);
	run(16);
	CHECK(!drop() && type(21) == 'q');
	// nobody takes them for a while: the last ones have no room, but each that is told of comes up again
	for (int i = 0; i < 40; i++) {
		for (int k = 0; k < 3; k++)
			key(21 + (i + k) % 10, true);
		run(8);
		for (int k = 0; k < 3; k++)
			key(21 + (i + k) % 10, false);
		run(8);
	}
	int n = 0, open = 0;
	while (next(&e)) {
		open += e.down ? 1 : -1;
		CHECK(open >= 0 && open <= 3);
		n++;
	}
	CHECK(n > 40 && n <= KBD_WAITING && open == 0 && type(21) == 'q');
}

static void test_lamps(void)
{
	CHECK(kb_leds(&B, KB_LED_CAPS) && (xl[2] & 0x38) == 0x30);
	CHECK(kb_leds(&B, KB_LED_TX | KB_LED_NEWS) && (xl[2] & 0x38) == 0x08);
	CHECK((xl[2] & 0x41) == 0x41);		// (and nothing else is touched)
	const int was = starts;
	CHECK(kb_leds(&B, KB_LED_TX | KB_LED_NEWS) && starts == was);
	CHECK(kb_leds(&B, 0) && (xl[2] & 0x38) == 0x38);
}

static void test_off(void)
{
	hw_key_t e;
	// pulled off with a key down: the key comes up, it is said once, and it can be put on again
	key(63, true);
	run(16);
	CHECK(next(&e) && e.down);
	const int c = came, g = went;
	there = false;
	run(100);
	CHECK(!B.on && went == g + 1 && came == c && !kb_leds(&B, 1));
	while (next(&e))
		;
	CHECK(e.key == K_BKSP && !e.down);
	run(5000);
	CHECK(!drop() && went == g + 1);
	there = true;
	power();
	run(300);
	CHECK(B.on && came == c + 1 && type(21) == 'q');
	// pulled off and pushed on in the middle of anything, a few thousand times
	stretch = 60;
	for (int i = 0; i < 3000; i++) {
		pull_at = now_us + rand() % 60000;
		for (int k = 0; k < 5; k++) {
			const int n = 1 + rand() % KBD_KEYS;
			key(n, true);
			run(8);
			if (rand() % 4)
				key(n, false);
			run(8);
		}
		there = false;
		s_sda = true;
		pull_at = 0;
		run(80);
		CHECK(!B.on);
		int open = 0;
		while (next(&e))
			open += e.again ? 0 : e.down ? 1 : -1;
		CHECK(open == 0 && !K.rep);
		there = true;
		power();
		sl.st = IDLE;
		run(120 + rand() % 60);
		CHECK(B.on);
	}
	K.mods = 0;
	CHECK(type(21) == 'q');
	stretch = 0;
	// its supply goes for a moment while nothing is pressed: it is set up again within a few seconds, and says so
	const int c2 = came;
	power();
	run(2300);
	CHECK(B.on && came == c2 + 1 && tca[1] == 0xA9 && type(21) == 'q');
}

static void test_restart(void)
{
	// the P4 starts afresh with the board on, and a key was pressed meanwhile: its line has been down since
	key(21, true);
	CHECK(line_down);
	memset(&K, 0, sizeof(K));
	came = 0;
	kb_start(&B, &wires_);
	run(1000);
	CHECK(B.on && came == 1 && !line_down);
	key(21, false);
	run(20);
	CHECK(!drop() && type(22) == 'w');
	// something else on those two sockets, that has an expander at the same address but no keys: it is left alone
	there = false;
	run(100);
	keys_dead = true;
	there = true;
	power();
	run(500);
	CHECK(!B.on && B.odd);
	const int was = starts;
	run(10000);
	CHECK(!B.on && starts - was < 60);
	keys_dead = false;
	power();
	run(3000);
	CHECK(B.on && !B.odd && type(21) == 'q');
}

static void test_random(void)
{
	// anything at all, but never more at once than it holds: every one of them comes, in order
	static struct { uint16_t c; bool down; } want[64];
	bool down[KBD_KEYS + 1] = { false };
	int typed = 0;
	stretch = 100;
	for (int i = 0; i < 40000; i++) {
		int w = 0;
		for (int k = rand() % 5; k > 0; k--) {
			const int n = 21 + rand() % 10;		// the letters' top row: nothing with it that changes them
			down[n] = !down[n];
			key(n, down[n]);
			want[w].c = (uint16_t)"qwertyuiop"[n - 21];
			want[w++].down = down[n];
		}
		run(8 + rand() % 30);
		hw_key_t e;
		int got = 0;
		while (next(&e)) {
			if (e.again)
				continue;
			if (got >= w || want[got].c != e.key || want[got].down != e.down)
				break;
			got++;
		}
		typed += got;
		if (got != w) {
			CHECK(got == w);
			break;
		}
	}
	CHECK(typed > 60000 && B.on);
	stretch = 0;
}

int main(void)
{
	srand(7);
	test_on();
	test_keys();
	test_held();
	test_many();
	test_lamps();
	test_off();
	test_restart();
	test_random();
	printf("LilyGO's keyboard: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
