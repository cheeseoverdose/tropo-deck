// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The clock on the T-Display P4's socket (main/p4/ds3231.c) on a computer: the driver's two wires go to a made-up DS3231
// here, which answers bit by bit as its data sheet has it and counts its days by a calendar that isn't the driver's (the
// C library's). It runs fast, is set at any moment of a second, loses its battery, is pulled off in the middle of a
// byte, won't take what it is told, and shares its wires with the driver of the keyboard board
#define _GNU_SOURCE
#include "ds3231.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int checks, bad;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

// ---- The chip ---------------------------------------------------------------------------------------------------------
#define T0 1798626600000.0		// the time when the test begins: 30 December 2026, 10:30 UTC, in ms
static double now_us;			// time goes on only as the driver waits, and as the task that calls it sleeps
static bool c_there = true;		// it is plugged in
static double c_rate = 1;		// its seconds against true ones: 1.000002 gains two parts in a million
static struct tm c_tm;			// what it says: each of its counters, as it was written
static bool c_12;			// ... with twelve hours twice a day
static double c_from;			// when the second that it says began
static uint8_t c_ctl, c_st;
static bool c_dead;			// its counters stand still
static int c_deaf;			// so many times more, what is written into its time isn't taken
static int c_nack = -1;			// so many bytes from now it says nothing to one, once
static double c_set_us;			// when its seconds were last written
static double pull_at;			// it is pulled off at that moment
static int starts;

static uint8_t bcd(int v) { return (uint8_t)(v / 10 << 4 | v % 10); }
static int unbcd(uint8_t b) { return (b >> 4) * 10 + (b & 15); }
static void c_power(void)		// as it is when it first has a supply: the first moment of 2000, and it says that it has stood still
{
	memset(&c_tm, 0, sizeof(c_tm));
	c_tm.tm_mday = 1;
	c_tm.tm_year = 100;
	c_12 = false;
	c_from = now_us;
	c_ctl = 0x1C;
	c_st = 0x88;
}
static void c_up(void)			// its counters, brought up to now
{
	const double len = 1e6 / c_rate, n = floor((now_us - c_from) / len);
	if (c_dead) {
		c_from = now_us;
		return;
	}
	if (n < 1)
		return;
	const time_t t = timegm(&c_tm) + (time_t)n;
	gmtime_r(&t, &c_tm);
	c_from += n * len;
}
static double c_ms(void)		// what it says, to the moment: unix ms
{
	c_up();
	struct tm tm = c_tm;
	return (double)timegm(&tm) * 1000 + (now_us - c_from) * c_rate / 1000;
}
static void c_says(uint8_t *b)
{
	c_up();
	const int h = c_tm.tm_hour % 12 ? c_tm.tm_hour % 12 : 12;
	b[0] = bcd(c_tm.tm_sec);
	b[1] = bcd(c_tm.tm_min);
	b[2] = c_12 ? (uint8_t)(0x40 | (c_tm.tm_hour >= 12 ? 0x20 : 0) | bcd(h)) : bcd(c_tm.tm_hour);
	b[3] = (uint8_t)(c_tm.tm_wday + 1);
	b[4] = bcd(c_tm.tm_mday);
	b[5] = bcd(c_tm.tm_mon + 1);
	b[6] = bcd(c_tm.tm_year - 100);
}

// Its end of the wires. What it says of the time is taken as it is asked (at each START), so that no second begins in the middle of it
enum { IDLE, ADDR, REG, DATA, SEND, DEAF };
static struct { int st, bits; uint8_t sh, reg, out, at[7], w_reg, w_val; bool ack, read, waits; } sl;
static bool m_sda = true, m_scl = true;	// what the P4 does with the wires: true: let go of
static bool s_sda = true;		// ... and the chip
static double t_rise, t_fall, least_high = 1e9, least_low = 1e9;
static bool sda(void) { return m_sda && (s_sda || !c_there); }
static bool scl(void) { return m_scl; }
static uint8_t c_read(uint8_t r)
{
	if (r == 0)
		c_says(sl.at);		// (and when it has gone all the way round)
	return r < 7 ? sl.at[r] : r == 0x0E ? c_ctl : r == 0x0F ? c_st : r == 0x11 ? 0x19 : 0;
}
static void c_write(uint8_t r, uint8_t v)
{
	if (r == 0x0E)
		c_ctl = v;
	if (r == 0x0F)			// that it stood still can be taken back, not said
		c_st = (uint8_t)((c_st & v & 0x80) | (v & 0x08));
	if (r > 6)
		return;
	if (c_deaf) {
		c_deaf -= r == 6;
		return;
	}
	c_up();
	switch (r) {
	case 0:				// its count of this second begins anew
		c_tm.tm_sec = unbcd(v & 0x7F);
		c_from = c_set_us = now_us;
		break;
	case 1: c_tm.tm_min = unbcd(v & 0x7F); break;
	case 2:
		c_12 = (v & 0x40) != 0;
		c_tm.tm_hour = c_12 ? unbcd(v & 0x1F) % 12 + (v & 0x20 ? 12 : 0) : unbcd(v & 0x3F);
		break;
	case 3: break;
	case 4: c_tm.tm_mday = unbcd(v & 0x3F); break;
	case 5: c_tm.tm_mon = unbcd(v & 0x1F) - 1; break;
	default: c_tm.tm_year = 100 + unbcd(v); break;
	}
}
static uint8_t after_reg(uint8_t r) { return (uint8_t)(r >= 0x12 ? 0 : r + 1); }
static void edge(bool d0, bool c0)	// a wire was moved: they were d0 and c0 before
{
	const bool d1 = sda(), c1 = scl();
	if (!c_there)
		return;
	if (c0 && c1 && d0 && !d1) {		// START
		starts++;
		sl.st = ADDR;
		sl.bits = 0;
		sl.sh = 0;
		sl.ack = sl.waits = false;
		s_sda = true;
		c_says(sl.at);
		return;
	}
	if (c0 && c1 && !d0 && d1) {		// STOP
		sl.st = IDLE;
		s_sda = true;
		return;
	}
	if (!c0 && c1) {			// the clock goes up: a bit is there
		if (t_fall && now_us - t_fall < least_low)
			least_low = now_us - t_fall;
		t_rise = now_us;
		if (sl.st == SEND && sl.ack) {
			if (d1)			// left without a word: that was the last
				sl.st = DEAF;
		} else if (sl.ack && sl.waits) {	// its yes: what was written is taken now
			sl.waits = false;
			c_write(sl.w_reg, sl.w_val);
		} else if (!sl.ack && (sl.st == ADDR || sl.st == REG || sl.st == DATA)) {
			sl.sh = (uint8_t)(sl.sh << 1 | d1);
			sl.bits++;
		}
		return;
	}
	if (!(c0 && !c1))
		return;
	// ... and down: what is on the wire may change
	if (t_rise && now_us - t_rise < least_high)
		least_high = now_us - t_rise;
	t_fall = now_us;
	if (sl.st == IDLE || sl.st == DEAF)
		return;
	if (sl.st == SEND) {
		if (sl.ack) {			// it was taken: the next one
			sl.ack = false;
			sl.bits = 0;
			sl.reg = after_reg(sl.reg);
			sl.out = c_read(sl.reg);
		} else if (sl.bits == 8) {
			s_sda = true;
			sl.ack = true;
			return;
		}
		s_sda = sl.out >> (7 - sl.bits) & 1;
		sl.bits++;
		return;
	}
	if (sl.ack) {				// its yes is over
		sl.ack = false;
		s_sda = true;
		sl.bits = 0;
		if (sl.st == ADDR && sl.read) {
			sl.st = SEND;
			sl.out = c_read(sl.reg);
			s_sda = sl.out >> 7 & 1;
			sl.bits = 1;
		} else {
			sl.st = sl.st == ADDR ? REG : DATA;
		}
		return;
	}
	if (sl.bits < 8)
		return;
	if (c_nack >= 0 && c_nack-- == 0) {	// (a byte that it says nothing to)
		sl.st = DEAF;
		return;
	}
	if (sl.st == ADDR) {
		if (sl.sh >> 1 != 0x68) {	// somebody else's
			sl.st = DEAF;
			return;
		}
		sl.read = sl.sh & 1;
	} else if (sl.st == REG) {
		sl.reg = (uint8_t)(sl.sh > 0x12 ? 0 : sl.sh);
	} else {
		sl.waits = true;
		sl.w_reg = sl.reg;
		sl.w_val = sl.sh;
		sl.reg = after_reg(sl.reg);
	}
	sl.ack = true;
	s_sda = false;
}
static void after(double us)
{
	now_us += us;
	if (pull_at && now_us >= pull_at) {
		pull_at = 0;
		c_there = false;
		s_sda = true;
		sl.st = IDLE;
	}
}
static bool line;			// the keyboard's own wire: up when its board is on
static void w_sda(bool up) { const bool d0 = sda(), c0 = scl(); m_sda = up; edge(d0, c0); }
static void w_scl(bool up) { const bool d0 = sda(), c0 = scl(); m_scl = up; edge(d0, c0); }
static bool w_sda_up(void) { return sda(); }
static bool w_scl_up(void) { return scl(); }
static bool w_line(void) { return line; }
static void w_us(int us) { after(us); }
static void w_ms(int ms) { after(ms * 1000.0); }
static const kb_wires_t wires = { w_sda, w_scl, w_sda_up, w_scl_up, w_line, w_us, w_ms };

// ---- What drives it -------------------------------------------------------------------------------------------------
static ds_t D;
static kb_board_t B;			// the keyboard's driver, on the same wires
static kbd_t K;
static bool with_kb;
static uint32_t ms_base = 5000;
static int period = 16;			// the input task looks every so many ms,
static int late;			// ... or up to so many later, now and then
static bool calm = true;
static int changes;
static double longest, longest_calm;	// how long the task was held in one go, us: at all, and while it wasn't to be
static uint32_t ms(void) { return ms_base + (uint32_t)(now_us / 1000); }	// hw_ms()
static double true_ms(void) { return T0 + now_us / 1000; }			// the time
static void run(double for_ms)
{
	for (const double end = now_us + for_ms * 1000; now_us < end;) {
		if (with_kb)
			(void)kb_poll(&B, &K, ms());
		const double from = now_us;
		changes += ds_poll(&D, ms(), calm);
		longest = fmax(longest, now_us - from);
		if (!calm)
			longest_calm = fmax(longest_calm, now_us - from);
		after(period * 1000.0 + (late && rand() % 4 == 0 ? rand() % (late * 1000) : 0));
	}
}
static void ask(void)			// it is to be set, by a clock that is right: the millisecond that has just begun
{
	ds_set(&D, (uint64_t)T0 + (uint64_t)(now_us / 1000), ms());
}
static double chip_out(void) { return c_ms() - true_ms(); }	// how far ahead the chip is, ms
static double said_out(void)		// ... and what the driver says it says
{
	return (double)D.said.unix_ms + (double)(uint32_t)(ms() - D.said.at) - true_ms();
}
static void fresh(void)			// a P4 that has just been switched on
{
	m_sda = m_scl = s_sda = true;
	sl.st = IDLE;
	ds_start(&D, &wires);
	kb_start(&B, &wires);
	memset(&K, 0, sizeof(K));
}

// ---- The tests -----------------------------------------------------------------------------------------------------
static void test_none(void)
{
	c_there = false;
	fresh();
	run(10000);
	CHECK(!D.said.there && !D.said.has && !D.said.lost && !changes);
	c_there = true;			// (it heard nothing of it)
	CHECK(starts == 0);
	// plugged in as it comes from the shop: never set, and told not to count on its battery
	c_power();
	c_ctl = 0x9C;
	run(2100);
	CHECK(D.said.there && !D.said.has && D.said.lost && !(c_ctl & 0x80) && (c_ctl & 0x7F) == 0x1C);
	run(3000);
	CHECK(D.said.there && !D.said.has && D.said.lost && D.said.sets == 0);
	// the wires went as slowly as I2C's plain speed asks for
	CHECK(least_high >= 4.0 && least_low >= 4.7);
}

static void test_set(void)
{
	// set at any moment of a second: its own second then begins with the true one, to a millisecond or so
	double worst = 0, worst_said = 0;
	for (int i = 0; i < 40; i++) {
		period = i % 4 == 0 ? 3 : i % 4 == 1 ? 8 : i % 4 == 2 ? 16 : 20;
		after(1000.0 * (rand() % 997) + rand() % 1000);
		const int sets = D.said.sets;
		ask();
		run(2600);
		CHECK(D.said.sets == sets + 1 && D.said.has && !D.said.lost && D.said.there);
		worst = fmax(worst, fabs(chip_out()));
		worst_said = fmax(worst_said, fabs(said_out()));
		CHECK(D.said.about_ms == 3);
	}
	printf("the clock on the socket: set to within %.2f ms, and said to within %.2f ms\n", worst, worst_said);
	CHECK(worst < 1.3 && worst_said < 2.3);
	// it counts 24 hours, says that it has the time, and its 32 kHz pin is as it was
	CHECK(!c_12 && !(c_st & 0x80) && (c_st & 0x08));
	period = 16;
	// five minutes on its seconds are watched again, and again it says when one began: within half of what lies between two looks
	const uint32_t at = D.said.at;
	run(301000);
	CHECK(D.said.at != at && D.said.has && D.said.about_ms <= 12 && fabs(said_out()) <= D.said.about_ms);
	worst = 0;
	for (int i = 0; i < 30; i++) {
		period = 3 + rand() % 18;
		run(301500);		// (five minutes, and the second it takes)
		worst = fmax(worst, fabs(said_out()));
		CHECK(fabs(said_out()) <= D.said.about_ms + 0.5 && D.said.about_ms <= period / 2 + 4);
	}
	printf("the clock on the socket: read to within %.2f ms\n", worst);
	period = 16;
}

static void test_days(void)
{
	// any day up to 2099, leap years and all: what it is set to it says, by the C library's calendar
	static const char *const when[] = { "2026-01-01 00:00:00", "2027-12-31 23:59:58", "2028-02-28 23:59:59", "2028-02-29 12:00:00", "2028-03-01 00:00:00", "2036-02-07 06:28:16",
					    "2038-01-19 03:14:08", "2060-02-29 23:59:57", "2099-12-31 23:59:50" };
	for (size_t i = 0; i < sizeof(when) / sizeof(when[0]) + 60; i++) {
		struct tm tm = { 0 };
		time_t t;
		if (i < sizeof(when) / sizeof(when[0])) {
			(void)!strptime(when[i], "%Y-%m-%d %H:%M:%S", &tm);
			t = timegm(&tm);
		} else {
			t = (time_t)(1767225600 + (long long)(rand() % 27000) * 86400 + rand() % 86400);	// from 2026 on, 74 years
		}
		const uint64_t want = (uint64_t)t * 1000u + (uint64_t)(rand() % 1000);
		const int sets = D.said.sets;
		ds_set(&D, want, ms());
		const double then = now_us;
		run(2600);
		const double is = c_ms() - (now_us - then) / 1000;	// what it would have said when it was asked
		CHECK(D.said.sets == sets + 1 && fabs(is - (double)want) < 1.5);
		CHECK(fabs((double)D.said.unix_ms + (double)(uint32_t)(ms() - D.said.at) - c_ms()) < 2.3);
		if (i == 3)
			CHECK(c_tm.tm_year == 128 && c_tm.tm_mon == 1 && c_tm.tm_mday == 29);
	}
	// a time that it can't be given: before 2026, or after 2099
	const int sets = D.said.sets;
	ds_set(&D, 1700000000000ull, ms());
	run(3000);
	ds_set(&D, 4102444800000ull + 5000, ms());
	run(3000);
	CHECK(D.said.sets == sets && D.said.has);
	ask();
	run(2600);
	CHECK(D.said.sets == sets + 1 && fabs(chip_out()) < 1.3);
}

static void test_drift(void)
{
	// it gains two parts in a million. The P4 is off for two days, then on again: the chip says what it has counted, 0.35 s more than has gone by
	c_rate = 1.000002;
	ask();
	run(2600);
	CHECK(fabs(chip_out()) < 1.3);
	after(2 * 86400e6);
	// (for the moment it takes one of its seconds to begin, all that is known of it is that it is there: not that it has lost the time,
	// which would have the P4 forget what it knows of it)
	fresh();
	bool only_there = false;
	for (int i = 0; i < 200 && !D.said.has; i++) {
		run(period);
		CHECK(D.said.there && !D.said.lost);
		only_there = only_there || !D.said.has;
	}
	CHECK(only_there);
	run(400);
	CHECK(D.said.there && D.said.has && !D.said.lost && D.said.sets == 0);
	CHECK(fabs(said_out() - 345.6) < D.said.about_ms + 1 && fabs(chip_out() - 345.6) < 0.5);
	// ... and a month on, with the P4's own count of milliseconds gone round meanwhile
	ms_base = 0xFFFFF000u - (uint32_t)(now_us / 1000);
	fresh();
	run(1500);
	CHECK(D.said.has);
	ask();
	run(8000);			// (across the moment it goes round)
	CHECK(D.said.sets == 1 && fabs(chip_out()) < 1.4 && fabs(said_out()) < 2.4);
	run(301000);
	CHECK(D.said.has && fabs(said_out()) <= D.said.about_ms + 1);
	after(30 * 86400e6);
	fresh();
	run(1500);
	CHECK(D.said.has && fabs(said_out() - 30 * 86400 * 0.002) < D.said.about_ms + 2);
	c_rate = 1;
	ask();
	run(2600);
	// twelve hours twice a day, as somebody else may have set it: read as it is, in the morning and after noon
	c_12 = true;
	for (int i = 0; i < 26; i++) {
		after(3600e6 - 2000e3);
		fresh();
		run(2000);
		CHECK(D.said.has && fabs(said_out()) <= D.said.about_ms + 1);
	}
	ask();
	run(2600);
	CHECK(!c_12 && fabs(chip_out()) < 1.3);
}

static void test_lost(void)
{
	// its battery is taken out with the P4 off: it starts at 2000 again, and says that it has stood still
	c_power();
	fresh();
	run(40);
	CHECK(D.said.there && !D.said.has && D.said.lost);	// (known at once)
	run(1500);
	CHECK(D.said.there && !D.said.has && D.said.lost);
	ask();
	run(2600);
	CHECK(D.said.has && !D.said.lost && D.said.sets == 1 && !(c_st & 0x80));
	// ... and with the P4 on, its plug pulled and pushed in again within a few seconds: that is seen too
	const int n = changes;
	c_power();
	run(11000);
	CHECK(D.said.there && !D.said.has && D.said.lost && changes > n);
	ask();
	run(2600);
	CHECK(D.said.has && D.said.sets == 2);
	// a time from before 2026 that it says it has kept: nobody has set it
	c_tm.tm_year = 119;
	c_st = 0x08;
	fresh();
	run(1500);
	CHECK(D.said.there && !D.said.has && D.said.lost);
	// one that doesn't count
	ask();
	run(2600);
	c_dead = true;
	fresh();
	run(4000);
	CHECK(D.said.there && !D.said.has && D.said.lost);
	c_dead = false;
	ask();
	run(2600);
	CHECK(D.said.has && !D.said.lost);
	// just switched on, with a task that comes too seldom at first to say when a second began: nothing is known of it yet, and not that it
	// has lost the time. Once the task comes as often as it does, it is read: within seconds, not at the next five minutes
	period = 90;
	fresh();
	run(6000);
	CHECK(D.said.there && !D.said.has && !D.said.lost);
	period = 16;
	run(5000);
	CHECK(D.said.has && !D.said.lost && fabs(said_out()) <= D.said.about_ms + 0.5);
}

static void test_wrong(void)
{
	// it doesn't take what it is told, once: asked again by itself
	c_deaf = 1;
	int sets = D.said.sets;
	after(250e3);
	ask();
	run(5000);
	CHECK(D.said.sets == sets + 1 && D.said.has && fabs(chip_out()) < 1.3);
	// ... or ever: three times, then it is left, and what it says isn't gone by
	c_deaf = 1000;
	c_tm.tm_min = (c_tm.tm_min + 7) % 60;
	sets = D.said.sets;
	ask();
	run(9000);
	CHECK(D.said.sets == sets && !D.said.has && D.said.lost && D.said.there && c_deaf == 997);
	// (five minutes on it is read again: it has a time, its own, which is for whoever set it to make something of)
	run(301000);
	CHECK(D.said.has && !D.said.lost && fabs(chip_out()) > 60000 && fabs(said_out() - chip_out()) <= D.said.about_ms + 0.5);
	c_deaf = 0;
	ask();
	run(2600);
	CHECK(D.said.sets == sets + 1 && D.said.has && fabs(chip_out()) < 1.3);
	// a byte that it says nothing to, at any place in what is said to it
	for (int i = 0; i < 40; i++) {
		sets = D.said.sets;
		after(1000.0 * (rand() % 900));
		ask();
		c_nack = i % 14;
		run(6000);
		CHECK(D.said.there && D.said.has && D.said.sets == sets + 1 && fabs(chip_out()) < 1.3);
		c_nack = i % 9;
		run(301000);
		CHECK(D.said.there && D.said.has && fabs(said_out()) <= D.said.about_ms + 0.5);
		c_nack = -1;
	}
	// while the task that has the wires can't be held (Morse is keyed), it isn't set; after, it is
	calm = false;
	sets = D.said.sets;
	ask();
	run(5000);
	CHECK(D.said.sets == sets && D.said.has);
	calm = true;
	run(2600);
	CHECK(D.said.sets == sets + 1 && fabs(chip_out()) < 6);	// (by the P4's own clock, which is the test's: five seconds on it is as true)
	// a task that comes too seldom to say when a second began: nothing new is said, and nothing wrong. Later it is
	const uint32_t at = D.said.at;
	period = 90;
	run(301000 + 4000);
	CHECK(D.said.at == at && D.said.has && fabs(said_out()) < 4);
	period = 16;
	run(301000);
	CHECK(D.said.at != at && fabs(said_out()) <= D.said.about_ms + 0.5);
	// ... and one that is late now and then
	late = 70;
	for (int i = 0; i < 12; i++) {
		sets = D.said.sets;
		ask();
		run(12000);
		CHECK(D.said.sets == sets + 1 && fabs(chip_out()) < 1.3 && fabs(said_out()) < 2.3);
		run(301000);
		CHECK(fabs(said_out()) <= D.said.about_ms + 0.5);
	}
	late = 0;
}

static void test_off(void)
{
	// pulled off, in the middle of a byte now and then: it is gone within a second or so, and the wires are let go of
	for (int i = 0; i < 60; i++) {
		fresh();
		run(1500);
		CHECK(D.said.there && D.said.has);
		if (i & 1)
			ask();
		pull_at = now_us + 1000.0 * (rand() % 1200) + rand() % 1000;
		run(1300);
		CHECK(!c_there);
		run(10400);
		CHECK(!D.said.there && !D.said.has && m_sda && m_scl);
		c_there = true;
		run(2100);
		CHECK(D.said.there);
		run(1100);
		CHECK(D.said.has && fabs(said_out()) <= D.said.about_ms + 1.5);
	}
	// the P4 was started afresh in the middle of a byte that the chip was saying: it holds the wire down until somebody clocks it through
	sl.st = SEND;
	sl.out = 0;
	sl.bits = 3;
	sl.ack = false;
	s_sda = false;
	m_sda = m_scl = true;
	ds_start(&D, &wires);
	run(4100);
	CHECK(D.said.there && sda());
	run(1100);
	CHECK(D.said.has && fabs(said_out()) <= D.said.about_ms + 1.5);
}

static void test_shared(void)
{
	// the keyboard's driver is on the same wires. With no board it asks for one a few times at the start; with its line pulled up by something that
	// isn't one, every few seconds for good. The clock hears none of that, and says nothing to it
	with_kb = true;
	for (int i = 0; i < 2; i++) {
		line = i == 1;
		fresh();
		run(1500);
		CHECK(D.said.there && D.said.has && !B.on);
		const int sets = D.said.sets;
		ask();
		run(2600);
		CHECK(D.said.sets == sets + 1 && fabs(chip_out()) < 1.3);
		run(302000);
		CHECK(D.said.has && fabs(said_out()) <= D.said.about_ms + 0.5 && !B.on && !B.odd);
	}
	line = false;
	with_kb = false;
}

int main(void)
{
	srand(11);
	test_none();
	test_set();
	test_days();
	test_drift();
	test_lost();
	test_wrong();
	test_off();
	test_shared();
	// the task that has the wires was never held for longer than setting the clock takes, once: 25 ms and the writing. And while it wasn't to be held, not
	// at all
	printf("the clock on the socket: the task was held for %.1f ms at the most\n", longest / 1000);
	CHECK(longest > 3000 && longest < 27000 && longest_calm < 2500);
	printf("the clock on the socket: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
