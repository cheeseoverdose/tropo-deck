// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The DM-32UV's contour map down its cable (dm32_topo.c), against the made-up radio (fake_cps.c): loaded into one that has none, part of
// it, another; stopped, and with the cable pulled out after any request, and gone on with; its DMR ID database, that needs the room or
// doesn't; answers lost and spoilt. A radio has the whole map or none that it takes for one, whatever happens. With the path of a
// simulated radio built from Tropo's own code (tests/host/cpsSimTopo) that is loaded as well
#include "dm32.h"
#include "dm32_own.h"
#include "cplug.h"
#include "fake_dm32.h"
#include "fake_cps.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 40) printf("FAILED test_topo.c:%d: %s\n", __LINE__, #x); } } while (0)
static uint32_t seed = 90;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

#define AT 0xB0000u			// the map's place in the made-up radio's image,
#define DB 0x50000u			// ... and the callsigns'
#define MOST (400u << 10)
static uint8_t A[MOST], B[MOST];
static uint32_t n_a;
static void a_map(uint8_t *m, uint32_t n)	// (what is in it is nothing to the way down the cable, but for its header)
{
	for (uint32_t i = 0; i < n; i++)
		m[i] = (uint8_t)(rnd(3) ? i >> 5 : rnd(256));
	memcpy(m, "TNTP\x01", 5);
	memset(m + 20 * 4096, 0xFF, 3 * 4096);	// (some of it is empty)
}

static bool plugged = true;
static int asks, pull_at;
static int port_read(void *c, uint8_t *b, int max, uint32_t wait)
{
	(void)c;
	const int n = fake_take(b, max);
	if (!n)
		FK.ms += wait ? wait : 1;
	return n;
}
static bool port_write(void *c, const uint8_t *b, int n) { (void)c; if (plugged) fake_feed(b, n); return plugged; }
static void port_drop(void *c) { (void)c; fake_drop(); }
static uint32_t port_ms(void) { return FK.ms; }
static int cable(char *chip, size_t n) { snprintf(chip, n, "CH340"); return plugged ? DMC_SERIAL : DMC_NONE; }
static uint32_t utc(void) { return 851000000u + FK.ms / 1000u; }
static dm_topo_t T;
static void asked(int op)
{
	(void)op;
	asks++;
	if (pull_at && asks == pull_at)
		plugged = false;
}
static void run(uint32_t ms)
{
	for (const uint32_t end = FK.ms + ms; (int32_t)(FK.ms - end) < 0;) {
		const uint32_t w = dm32_step();
		FK.ms += w < 1 ? 1 : w > 20 ? 20 : w;
	}
	dm32_topo(&T);
}
static bool over(uint32_t most)
{
	for (const uint32_t end = FK.ms + most; dm32_topo(&T), T.state == DMTPS_GOES && (int32_t)(FK.ms - end) < 0;) {
		const uint32_t w = dm32_step();
		FK.ms += w < 1 ? 1 : w > 20 ? 20 : w;
	}
	return T.state != DMTPS_GOES;
}
static void until(int done)			// so many blocks of a load are in
{
	bool loads = false;
	dm32_topo(&T);
	for (int i = 0; i < 100000 && T.state != DMTPS_DONE && !(loads && T.done >= done); i++) {
		run(1);
		loads |= T.state == DMTPS_GOES && !T.done && T.of && T.blocks;
	}
	CHECK(T.state == DMTPS_GOES && T.done == done);
}
static void ready(void)
{
	static const dm_hw_t hw = { { port_read, port_write, port_drop, port_ms, NULL, NULL }, cable, utc, NULL, NULL, NULL };
	fake_reset();
	plugged = true;
	dm32_init(&hw);
	CHECK(dm32_topo_go(DMTP_LOOK, A, n_a, false) != NULL);
	dm32_want(true);
	run(4000);
	CHECK(dm32_cps_can());
	FC.asked = asked;
	asks = pull_at = 0;
}
static bool has(const uint8_t *m) { return FC.img && !memcmp(FC.img + AT, m, n_a); }
static bool takes_it(void)		// it has a map by its header: then it has to be all of one
{
	return FC.img && !memcmp(FC.img + AT, "TNTP", 4);
}
static void database(char kind, uint32_t count, uint32_t size)
{
	uint8_t *d = FC.img + DB;
	memset(d, 0xFF, 64);
	if (!kind)
		return;
	memcpy(d, "Id", 2);
	d[2] = (uint8_t)kind;
	d[3] = kind == 'N' ? 0x4A + 15 : 0;
	d[4] = 1;
	dl_p32(d + 8, count);
	dl_p32(d + 12, size);
}

static void test_plain(void)
{
	n_a = 75 * 4096 - 700;
	a_map(A, n_a);
	a_map(B, n_a);
	ready();
	CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000) && T.state == DMTPS_DONE && T.on_radio == DMTPM_NONE && T.blocks == 75 && T.db_known && !T.db_count);
	CHECK(T.have == 3);			// (what is empty in the map is so in the radio already)
	ready();
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && dm32_topo_go(DMTP_LOAD, A, n_a, false) != NULL);
	CHECK(over(400000) && T.state == DMTPS_DONE && has(A) && T.on_radio == DMTPM_WHOLE && T.have == 75 && FC.commits == 1);
	const int blocks = FC.blocks;
	CHECK(blocks == 73);			// its first twice, and those that aren't empty
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(60000) && T.state == DMTPS_DONE && FC.blocks == blocks);	// it has it
	CHECK(!dm32_topo_go(DMTP_LOOK, B, n_a, false) && over(60000) && T.state == DMTPS_DONE && T.on_radio == DMTPM_OTHER);
	// another in its place; and taken off
	CHECK(!dm32_topo_go(DMTP_LOAD, B, n_a, false) && over(400000) && T.state == DMTPS_DONE && has(B));
	CHECK(!dm32_topo_go(DMTP_REMOVE, NULL, 0, false) && over(60000) && T.state == DMTPS_DONE && !takes_it() && T.on_radio == DMTPM_NONE);
	CHECK(!dm32_topo_go(DMTP_REMOVE, NULL, 0, false) && over(60000) && T.state == DMTPS_DONE);
	CHECK(!dm32_topo_go(DMTP_LOOK, B, n_a, false) && over(60000) && T.on_radio == DMTPM_PART && T.have == 74);
	// everything else goes on: a beacon while it is being loaded
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false));
	until(5);
	dm32_beacon();
	run(700);
	CHECK(FK.beacons_asked == 1 && T.state == DMTPS_GOES);
	CHECK(over(400000) && T.state == DMTPS_DONE && has(A));
}
static void test_database(void)
{
	static const struct { char kind; uint32_t count, size; bool fits; } d[] = {
		{ 'N', 17475, 0, true }, { 'N', 17476, 0, false }, { 'C', 200000, 0x40000, true }, { 'C', 200000, 0x40001, false } };
	for (int i = 0; i < 4; i++) {
		ready();
		CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000));
		database(d[i].kind, d[i].count, d[i].size);
		CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000) && T.db_count == d[i].count && T.db_fits == d[i].fits);
		CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(400000) && T.state == (d[i].fits ? DMTPS_DONE : DMTPS_FAILED) && T.database == !d[i].fits && has(A) == d[i].fits);
		CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, true) && over(400000) && T.state == DMTPS_DONE && has(A));
	}
}
static void test_wrong(void)
{
	ready();
	CHECK(dm32_topo_go(DMTP_LOAD, A, 63, false) && dm32_topo_go(DMTP_LOAD, A, 9u << 20, false));
	FC.locked = true;
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(60000) && T.state == DMTPS_FAILED && strstr(T.why, "written now"));
	FC.locked = false;
	FC.bad_end = 9;
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(60000) && T.state == DMTPS_FAILED && strstr(T.why, "couldn't be written") && !takes_it());
	CHECK(FC.aborts && !dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(400000) && T.state == DMTPS_DONE && has(A));
	// stopped, and gone on with
	ready();
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false));
	until(20);
	const int done = T.done;
	dm32_topo_stop();
	CHECK(over(5000) && T.state == DMTPS_FAILED && strstr(T.why, "Stopped") && !takes_it());
	const int blocks = FC.blocks;
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(400000) && T.state == DMTPS_DONE && has(A) && FC.blocks - blocks <= 74 - done);
}
static void test_cable(void)
{
	// answers lost and spoilt; the radio busy
	for (int t = 0; t < 30; t++) {
		ready();
		CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false));
		while (!over(1)) {
			if (rnd(40) == 0)
				FK.drop = 1 + (int)rnd(2);
			if (rnd(40) == 0)
				FK.garble = 1;
			if (rnd(60) == 0)
				FK.corrupt_request = 1;
			if (rnd(60) == 0)
				FK.busy = (int)rnd(4);
			run(1);
		}
		CHECK(takes_it() ? has(A) : T.state == DMTPS_FAILED);
		FK.drop = FK.garble = FK.corrupt_request = FK.busy = 0;
		if (T.state != DMTPS_DONE) {	// (three in a row lost: the radio has gone, for a moment)
			run(12000);
			CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(400000) && T.state == DMTPS_DONE && has(A));
		}
	}
	// pulled out after any request
	int most = 0;
	for (int a = 1; a < 6000; a += 1 + (int)rnd(a < 60 ? 2 : 90)) {
		ready();
		pull_at = a;
		CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false));
		CHECK(over(900000));
		if (asks < a)
			break;
		most = a;
		CHECK(T.state == DMTPS_FAILED && (!takes_it() || has(A)));
		plugged = true;
		run(12000);
		CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, false) && over(900000) && T.state == DMTPS_DONE && has(A));
	}
	printf("contour map: the cable pulled out after some of its %d requests, and gone on with\n", most);
	CHECK(most > 3000);
}

// ---- Tropo's own code --------------------------------------------------------------------------------------------------------------------
static int to_sim = -1, from_sim = -1;
static pid_t sim_pid;
static bool sim_start(const char *path)
{
	int a[2], b[2];
	if (pipe(a) || pipe(b))
		return false;
	sim_pid = fork();
	if (!sim_pid) {
		dup2(a[0], 0);
		dup2(b[1], 1);
		close(a[1]);
		close(b[0]);
		execl(path, path, (char *)NULL);
		_exit(127);
	}
	close(a[0]);
	close(b[1]);
	to_sim = a[1];
	from_sim = b[0];
	return true;
}
static int by_sim(const uint8_t *q, int n, uint8_t *r)	// frames of the debug link both ways, as the simulated radio has them
{
	static uint8_t seq, f[DL_FRAME_MAX], in[4096];
	static int have;
	const int k = dl_frame(f, DL_CODEPLUG, ++seq, q, n);
	if (write(to_sim, f, (size_t)k) != k)
		return -1;
	have = 0;
	for (;;) {
		struct pollfd p = { from_sim, POLLIN, 0 };
		if (poll(&p, 1, 3000) < 1)
			return -1;
		const ssize_t got = read(from_sim, in + have, sizeof(in) - (size_t)have);
		if (got <= 0)
			return -1;
		have += (int)got;
		while (have >= 2 && (in[0] != 0xA5 || in[1] != 0x5A))
			memmove(in, in + 1, (size_t)--have);
		const int len = have >= 6 ? in[4] | in[5] << 8 : 0;
		if (have >= 8 && have >= 8 + len) {
			CHECK(in[2] == (DL_CODEPLUG | 0x80) && in[3] == seq && dl_crc16(in + 2, (size_t)(4 + len)) == (in[6 + len] | in[7 + len] << 8));
			memcpy(r, in + 6, (size_t)len);
			return len;
		}
	}
}
static void test_sim(const char *path)
{
	signal(SIGPIPE, SIG_IGN);
	if (!sim_start(path)) {
		CHECK(false);
		return;
	}
	ready();
	FC.asked = NULL;
	fake_cps_by = by_sim;
	CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000) && T.state == DMTPS_DONE);
	CHECK(!dm32_topo_go(DMTP_LOAD, A, n_a, true) && over(900000) && T.state == DMTPS_DONE && T.on_radio == DMTPM_WHOLE);
	if (T.state != DMTPS_DONE)
		printf("the radio's own code: %s\n", T.why);
	CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000) && T.on_radio == DMTPM_WHOLE && T.have == 75);
	CHECK(!dm32_topo_go(DMTP_LOOK, B, n_a, false) && over(60000) && T.on_radio == DMTPM_OTHER);
	CHECK(!dm32_topo_go(DMTP_REMOVE, NULL, 0, false) && over(60000) && T.state == DMTPS_DONE);
	CHECK(!dm32_topo_go(DMTP_LOOK, A, n_a, false) && over(60000) && T.on_radio == DMTPM_PART && T.have == 74);
	printf("contour map: loaded into the radio's own code, looked at and taken off\n");
	kill(sim_pid, SIGTERM);
	waitpid(sim_pid, NULL, 0);
	fake_cps_by = NULL;
}

int main(int argc, char **argv)
{
	test_plain();
	test_database();
	test_wrong();
	test_cable();
	if (argc > 1 && argv[1][0])
		test_sim(argv[1]);
	printf("contour map: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
