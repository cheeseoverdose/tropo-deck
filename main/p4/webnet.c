// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "webnet.h"
#include "httpc.h"
#include "wifi.h"
#include "../hw.h"
#include <stdatomic.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define JOBS	12			// asked for at once, at the most; the engine asks for six
#define WORKERS	4			// ... of which this many are seen to at a time, each on a connection of its own
#define RING	(48u << 10)		// what has come and hasn't been taken yet, of each
#define PIECE	8192u
#define KEEP_MS	20000u			// a connection that nothing is asked of is hung up after this
#define DIAL_MS	9000u
#define TRY_MS	4000u			// ... and when there is another way if it doesn't answer
#define TLS_MS	15000u
#define WAIT_MS	40000u			// for the first of an answer, and
#define MORE_MS	30000u			// ... for more of it

// ---- Tasks and locks: the P4's, and a computer's for the tests -------------------------------------------------------
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include <sys/time.h>
static SemaphoreHandle_t mx, bell;
#define LOCK() (void)xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() (void)xSemaphoreGive(mx)
#define BIG(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
static void nap(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static void ring(void)
{
	for (int i = 0; i < WORKERS; i++)
		(void)xSemaphoreGive(bell);
}
static void hear(uint32_t ms) { (void)xSemaphoreTake(bell, pdMS_TO_TICKS(ms)); }
static bool begin(void (*work)(void *), void *arg)
{
	return xTaskCreatePinnedToCoreWithCaps(work, "web net", 12288, arg, 3, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
}
static bool locks(void)
{
	mx = mx ? mx : xSemaphoreCreateMutex();
	bell = bell ? bell : xSemaphoreCreateCounting(WORKERS, 0);
	return mx && bell;
}
#else
#include <pthread.h>
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bell = PTHREAD_COND_INITIALIZER;
#define LOCK() (void)pthread_mutex_lock(&mx)
#define UNLOCK() (void)pthread_mutex_unlock(&mx)
#define BIG(n) malloc(n)
static void nap(uint32_t ms) { usleep(ms * 1000); }
static void ring(void) { pthread_cond_broadcast(&bell); }
static void hear(uint32_t ms)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	t.tv_nsec += (long)(ms % 1000) * 1000000;
	t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000;
	t.tv_nsec %= 1000000000;
	LOCK();
	pthread_cond_timedwait(&bell, &mx, &t);
	UNLOCK();
}
static void *run(void *a)
{
	void (*work)(void *) = ((void (**)(void *))a)[0];
	work(((void **)a)[1]);
	return NULL;
}
static bool begin(void (*work)(void *), void *arg)
{
	static void *a[WORKERS][2];
	static int n;
	pthread_t t;
	a[n][0] = (void *)work;
	a[n][1] = arg;
	return pthread_create(&t, NULL, run, a[n++]) == 0;
}
static bool locks(void) { return true; }
#endif

// ---- What is asked for ----------------------------------------------------------------------------------------------
enum { J_FREE, J_WAITS, J_RUNS, J_OVER };
typedef struct {
	int id;
	uint8_t st;			// J_*
	uint8_t what;			// WEB_FOR_*
	_Atomic bool dropped;		// nobody wants it any more
	bool headed, told;		// its header is here, and has been handed on
	bool post, forced;		// forced: by HTTPS, though its address says HTTP
	bool on_site;			// the page it is for is in the P4's own network itself
	char *url, *head, *type;
	uint8_t *body;
	uint32_t body_n;
	httpc_url_t u;
	uint32_t order;
	int status;
	char *lines;
	uint8_t *ring;
	size_t in, out, lent;		// counted from its beginning
	int fault;
	char why[160];
	char *path;			// a file: where it goes
	int fd, hops;
} job_t;
static EXT_BSS job_t jobs[JOBS];
static uint32_t orders;
static _Atomic bool on;			// the browser is up
static char agent[120];
static web_save_t saving;
static int saving_id;			// the job that fetches it

// ---- What is known of a site, by its name's mark: kept while the browser is up ---------------------------------------
enum {
	K_TRIED = 1,			// HTTPS is being tried although HTTP was asked for
	K_WORKS = 2,			// ... and has worked
	K_PLAIN = 4,			// ... and doesn't
	K_OWN = 8,			// it is in the P4's own network, and that is as it should be
	K_NEAR = 16,			// it is there, and an outside page asked for it: turned down
};
typedef struct {
	uint64_t host;
	uint32_t used;
	uint8_t what;			// K_*
	bool excused;			// that certificate is taken, though something is wrong with it
	uint8_t print[32];
	uint32_t wrong;			// WRONG_*
	web_safe_t safe;
} known_t;
#define KNOWN 48
static EXT_BSS known_t known[KNOWN];
static uint64_t shown_host, hand_host;	// the page that is up; the address the user gave last

static uint64_t mark(const char *s)	// (FNV-1a)
{
	uint64_t h = 14695981039346656037ull;
	for (; *s; s++)
		h = (h ^ (uint8_t)*s) * 1099511628211ull;
	return h ? h : 1;
}
static known_t *known_of(uint64_t h, bool make)	// (locked)
{
	static uint32_t clock;
	known_t *old = &known[0];
	for (int i = 0; i < KNOWN; i++) {
		if (known[i].host == h) {
			known[i].used = ++clock;
			return &known[i];
		}
		if (known[i].used < old->used)
			old = &known[i];
	}
	if (!make)
		return NULL;
	memset(old, 0, sizeof(*old));
	old->host = h;
	old->used = ++clock;
	return old;
}

// Those that are only to be had by HTTPS: they have said so (Strict-Transport-Security, RFC 6797), and how long that holds
typedef struct { uint64_t host; uint32_t until; uint32_t sub; } strict_t;	// sub: those under it too
#define STRICT 192
static EXT_BSS strict_t strict[STRICT];

static bool figures(const char *host)		// an address, not a name
{
	return strchr(host, ':') || host[strspn(host, "0123456789.")] == 0;
}
static bool is_strict(const char *host)		// (locked)
{
	const int64_t now = webnet_utc();
	if (figures(host))
		return false;
	for (const char *p = host; p; p = strchr(p, '.') ? strchr(p, '.') + 1 : NULL) {
		const uint64_t h = mark(p);
		for (int i = 0; i < STRICT; i++)
			if (strict[i].host == h && (p == host || strict[i].sub) && (!now || strict[i].until > now))
				return true;
	}
	return false;
}
static void take_strict(const char *host, const char *said)	// (locked) "max-age=31536000; includeSubDomains"
{
	const int64_t now = webnet_utc();
	const uint64_t h = mark(host);
	const char *a = said;
	uint32_t age = 0;
	bool sub = false, has = false;
	int at = 0;
	while (a && *a) {
		a += strspn(a, " \t;");
		if (!strncasecmp(a, "max-age=", 8)) {
			const char *v = a + 8 + (a[8] == '"');
			has = *v >= '0' && *v <= '9';
			const unsigned long long n = strtoull(v, NULL, 10);
			age = n > 63072000 ? 63072000 : (uint32_t)n;	// two years at the most
		} else if (!strncasecmp(a, "includeSubDomains", 17)) {
			sub = true;
		}
		a = strchr(a, ';');
	}
	if (!has || !now || figures(host))
		return;
	for (int i = 0; i < STRICT; i++) {
		if (strict[i].host == h) {
			at = i;
			break;
		}
		if (strict[i].until < strict[at].until)
			at = i;
	}
	if (!age && strict[at].host != h)
		return;
	strict[at] = age ? (strict_t){ .host = h, .until = (uint32_t)now + age, .sub = sub } : (strict_t){ 0 };
}

int webnet_strict(void *b, int max)
{
	static const char form[4] = { 'S', 'T', '1', 0 };
	int n = 4;
	LOCK();
	if (max >= 4)
		memcpy(b, form, 4);
	for (int i = 0; i < STRICT; i++)
		if (strict[i].host) {
			if (n + (int)sizeof(strict_t) <= max)
				memcpy((char *)b + n, &strict[i], sizeof(strict_t));
			n += (int)sizeof(strict_t);
		}
	UNLOCK();
	return n;
}
void webnet_strict_load(const void *b, int n)
{
	if (!locks() || n < 4 || memcmp(b, "ST1", 4) || (n - 4) % (int)sizeof(strict_t) || n > 4 + (int)sizeof(strict))
		return;
	LOCK();
	memset(strict, 0, sizeof(strict));
	memcpy(strict, (const char *)b + 4, (size_t)n - 4);
	UNLOCK();
}
void webnet_strict_forget(void)
{
	if (!locks())
		return;
	LOCK();
	memset(strict, 0, sizeof(strict));
	UNLOCK();
}

// ---- Where an address is --------------------------------------------------------------------------------------------
enum { OUTSIDE, NEAR, NOWHERE };	// on the internet; in the P4's own network; nowhere that a site can be
static int where(uint32_t ip)
{
	const uint32_t a = ip >> 24, b = ip >> 16 & 255;
	if (a == 0 || a == 127 || a >= 224)
		return NOWHERE;
	if (a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 100 && b >= 64 && b < 128))
		return NEAR;
	return OUTSIDE;
}
static bool near_name(const char *host)		// a name that only means something in the network it is asked in
{
	static const char *const ends[] = { ".local", ".lan", ".home", ".internal", ".localdomain", ".home.arpa" };
	const size_t n = strlen(host);
	if (!strchr(host, '.'))
		return true;
	for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++)
		if (n > strlen(ends[i]) && !strcasecmp(host + n - strlen(ends[i]), ends[i]))
			return true;
	return false;
}
static bool port_is_free(uint16_t p)		// one that is another service's isn't a web site's (the list browsers go by)
{
	static const uint16_t no[] = { 1, 7, 9, 11, 13, 15, 17, 19, 20, 21, 22, 23, 25, 37, 42, 43, 53, 69, 77, 79, 87, 95, 101, 102, 103, 104, 109, 110, 111, 113, 115,
		117, 119, 123, 135, 137, 139, 143, 161, 179, 389, 427, 465, 512, 513, 514, 515, 526, 530, 531, 532, 540, 548, 554, 556, 563, 587, 601, 636, 989, 990,
		993, 995, 1719, 1720, 1723, 2049, 3659, 4045, 4190, 5060, 5061, 6000, 6566, 6665, 6666, 6667, 6668, 6669, 6679, 6697, 10080 };
	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
		if (no[i] == p)
			return false;
	return true;
}

// ---- Jobs -----------------------------------------------------------------------------------------------------------
static void job_free(job_t *j)		// (locked)
{
	free(j->url);
	free(j->head);
	free(j->type);
	free(j->body);
	free(j->lines);
	free(j->ring);
	free(j->path);
	memset(j, 0, sizeof(*j));
	j->fd = -1;
}
static job_t *job_new(void)		// (locked)
{
	for (int i = 0; i < JOBS; i++)
		if (jobs[i].st == J_FREE) {
			job_free(&jobs[i]);
			jobs[i].order = ++orders;
			jobs[i].id = (int)((orders & 0xFFFFFF) << 4 | (uint32_t)(i + 1));
			return &jobs[i];
		}
	return NULL;
}
static job_t *job_of(int id)		// (locked)
{
	const int i = (id & 15) - 1;
	return id && i >= 0 && i < JOBS && jobs[i].id == id && jobs[i].st != J_FREE && !jobs[i].dropped ? &jobs[i] : NULL;
}

static void fail(job_t *j, int fault, const char *why)		// (locked)
{
	j->fault = fault;
	snprintf(j->why, sizeof(j->why), "%s", why);
	j->st = J_OVER;
}
// The answer is that it is at the same address, by HTTPS or by HTTP. False: no memory
static bool send_on(job_t *j, bool https)	// (locked)
{
	const char *rest = strstr(j->url, "://");
	const size_t n = strlen(j->url) + 24;
	char *l = calloc(1, n);
	if (!l || !rest) {
		free(l);
		return false;
	}
	snprintf(l, n, "Location: http%s%s", https ? "s" : "", rest);	// (it has no port of its own: those aren't sent on)
	free(j->lines);
	j->lines = l;
	j->status = 307;
	j->headed = true;
	j->fault = 0;
	j->st = J_OVER;
	return true;
}

int webnet_ask(const web_ask_t *a)
{
	httpc_url_t site;
	int id = 0;
	LOCK();
	job_t *j = on ? job_new() : NULL;
	if (!j) {
		UNLOCK();
		return 0;
	}
	j->url = strdup(a->url);
	j->head = strdup(a->head ? a->head : "");
	j->type = a->body_type ? strdup(a->body_type) : NULL;
	j->what = a->what;
	j->post = a->body != NULL;
	if (a->body) {
		j->body = malloc(a->body_n + 1u);
		if (j->body)
			memcpy(j->body, a->body, a->body_n);
		j->body_n = a->body_n;
	}
	j->st = J_WAITS;
	id = j->id;
	if (!j->url || !j->head || (a->body && !j->body)) {
		fail(j, WEB_TOO_BIG, "There is no memory for it.");
	} else if (!httpc_url(j->url, &j->u)) {
		fail(j, WEB_BLOCKED, "That isn't an address of a web site.");
	} else if (!port_is_free(j->u.port)) {
		fail(j, WEB_BLOCKED, "What is at that port isn't a web site.");
	} else {
		const bool part = a->site && httpc_url(a->site, &site);
		known_t *k = known_of(mark(j->u.host), true), *s = part ? known_of(mark(site.host), false) : known_of(shown_host, false);
		j->on_site = s && s->what & K_OWN;
		if (!j->u.https) {
			const bool may = j->u.port == 80 && !near_name(j->u.host) && !figures(j->u.host);
			const bool must = may && (is_strict(j->u.host) || (part && site.https));
			if (must && j->post)
				j->forced = true;	// (one that is sent on would lose what is posted)
			else if (must || (may && !part && !j->post && !(k->what & K_PLAIN))) {
				if (!must && !(k->what & K_WORKS))
					k->what |= K_TRIED;
				if (!send_on(j, true))
					fail(j, WEB_TOO_BIG, "There is no memory for it.");
			} else if (part && site.https) {
				fail(j, WEB_BLOCKED, "Part of a private page that isn't private.");
			}
		}
	}
	const bool go = j->st == J_WAITS;
	UNLOCK();
	if (go)
		ring();
	return id;
}

int webnet_got(int id, web_got_t *g)
{
	int r = WEB_WAIT;
	memset(g, 0, sizeof(*g));
	LOCK();
	job_t *j = job_of(id);
	if (j) {
		j->out += j->lent;
		j->lent = 0;
	}
	if (!j) {
		g->fault = WEB_BROKEN;
		r = WEB_FAILED;
	} else if (j->headed && !j->told) {
		j->told = true;
		g->status = j->status;
		g->head = j->lines ? j->lines : "";
		r = WEB_HEAD;
	} else if (j->in != j->out) {
		const size_t at = j->out % RING, n = j->in - j->out;
		j->lent = n < RING - at ? n : RING - at;
		g->b = j->ring + at;
		g->n = (uint32_t)j->lent;
		r = WEB_BODY;
	} else if (j->st == J_OVER) {
		g->fault = j->fault;
		g->why = j->why;
		r = j->fault ? WEB_FAILED : WEB_END;
	}
	UNLOCK();
	return r;
}

void webnet_drop(int id)
{
	LOCK();
	job_t *j = job_of(id);
	if (j) {
		if (j->st == J_RUNS)
			j->dropped = true;	// (the task that is at it clears it away)
		else
			job_free(j);
	}
	UNLOCK();
}

// ---- Connections ----------------------------------------------------------------------------------------------------
typedef struct {
	wire_t w;
	char host[256];
	uint16_t port;
	bool tls;
	uint32_t last;			// when it was last of use
	job_t *j;			// what it is at
	uint8_t *buf;
} conn_t;
static conn_t conns[WORKERS];

static bool unwanted(void *arg)
{
	const conn_t *const c = arg;
	return !on || c->j->dropped;
}
static void hang_up(conn_t *c)
{
	wire_close(&c->w);
	LOCK();
	c->host[0] = 0;
	UNLOCK();
}
static uint16_t port_of(const job_t *j) { return j->forced && j->u.port == 80 ? 443 : j->u.port; }
static bool tls_of(const job_t *j) { return j->forced || j->u.https; }
static bool goes(const conn_t *c, const job_t *j)
{
	return c->host[0] && c->port == port_of(j) && c->tls == tls_of(j) && !strcmp(c->host, j->u.host);
}
static job_t *pick(conn_t *c)		// (locked) what there is to do for it: the one asked for first, but one for the site it is at before that
{
	job_t *best = NULL, *here = NULL;
	bool file = false;			// one is on its way: another waits until that is over, stopped or not (it may have the same name)
	for (int i = 0; i < JOBS; i++)
		file |= jobs[i].st == J_RUNS && jobs[i].path;
	for (int i = 0; i < JOBS; i++) {
		job_t *const j = &jobs[i];
		if (j->st != J_WAITS || (j->path && file))
			continue;
		if (!best || (int32_t)(j->order - best->order) < 0)
			best = j;
		if (goes(c, j) && !j->post && (!here || (int32_t)(j->order - here->order) < 0))
			here = j;
	}
	if (here)
		return here;
	for (int i = 0; i < WORKERS && best && !best->post; i++)	// (one that is at that site and idle will have it in a moment)
		if (&conns[i] != c && !conns[i].j && goes(&conns[i], best) && hw_ms() - conns[i].last < KEEP_MS / 2)
			return NULL;
	return best;
}

static void day(char *b, size_t n, int64_t t)
{
	static const char *const m[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
	const time_t s = (time_t)t;
	struct tm d;
	gmtime_r(&s, &d);
	snprintf(b, n, "%d %s %d", d.tm_mday, m[d.tm_mon % 12], d.tm_year + 1900);
}
static void say_wrong(const known_t *k, char *b, size_t n)	// (locked) what is the matter with its certificate
{
	char at[32], now[32];
	const web_safe_t *const s = &k->safe;
	day(at, sizeof(at), s->until);
	day(now, sizeof(now), webnet_utc());
	if (k->wrong & WRONG_NAME)
		snprintf(b, n, "It shows a certificate that isn't its own%s%s.", s->owner[0] ? " but one of " : "", s->owner);
	else if (k->wrong & WRONG_UNKNOWN)
		snprintf(b, n, "%s", k->what & (K_OWN | K_NEAR) ? "Nobody vouches for it but itself. That is usual for a router, or another device of your own." :
			 "Nobody that is trusted here vouches for it.");
	else if (k->wrong & WRONG_OLD)
		snprintf(b, n, "Its certificate ran out on %s. By this P4's clock it is %s.", at, now);
	else if (k->wrong & WRONG_EARLY)
		snprintf(b, n, "Its certificate isn't good yet. By this P4's clock it is %s.", now);
	else
		snprintf(b, n, "Its certificate is of a kind that is too easily forged.");
}

typedef struct { int fault; char why[160]; } fault_t;
#define FAULT(f, code, ...) do { (f)->fault = (code); snprintf((f)->why, sizeof((f)->why), __VA_ARGS__); } while (0)

// To the site it is for. False: f says why not
static bool call(conn_t *c, job_t *j, fault_t *f)
{
	uint32_t ip[6], ms;
	const uint64_t h = mark(j->u.host);
	int r = WIRE_NO_ANSWER;
	bool near = false, may;
	hang_up(c);
	if (!net_up()) {
		FAULT(f, WEB_NO_NET, "The P4 isn't on a Wi-Fi network.");
		return false;
	}
	const int n = wire_find(j->u.host, ip, 6);
	if (unwanted(c))
		return false;
	if (n < 1) {
		FAULT(f, WEB_NO_HOST, "%s can't be found.", j->u.host);
		return false;
	}
	for (int i = 0; i < n; i++) {
		if (where(ip[i]) == NOWHERE) {
			FAULT(f, WEB_BLOCKED, "There can't be a web site at that address.");
			return false;
		}
		near = near || where(ip[i]) == NEAR;
	}
	// what is in the P4's own network (the router, a computer) is for whoever holds it, and not for a page from outside to get at
	LOCK();
	known_t *k = known_of(h, true);
	if (near) {
		may = k->what & K_OWN || h == hand_host || j->on_site;
		k->what |= may ? K_OWN : K_NEAR;
	} else {
		may = true;
		k->what &= (uint8_t)~(K_OWN | K_NEAR);
	}
	ms = k->what & K_TRIED && !(k->what & K_WORKS) ? TRY_MS : DIAL_MS;
	UNLOCK();
	if (!may) {
		FAULT(f, WEB_BLOCKED, "It is in the network that the P4 is on itself, and a page from outside asked for it.");
		return false;
	}
	for (int i = 0; i < n && r != WIRE_OK && r != WIRE_STOPPED; i++)
		r = wire_dial(&c->w, ip[i], port_of(j), ms / (uint32_t)(n < 3 ? n : 3) + 1000);
	if (r != WIRE_OK) {
		FAULT(f, WEB_NO_ANSWER, r == WIRE_REFUSED ? "Nothing answers for a web site there." : "It may be down, or the way to it.");
		return false;
	}
	if (tls_of(j)) {
		for (int i = 0; i < 80 && !webnet_utc() && !unwanted(c); i++)	// (it is on its way, once there is a network)
			nap(100);
		const int64_t now = webnet_utc();
		if (!now) {
			FAULT(f, WEB_BAD_CERT, "The P4 doesn't know what day it is, so it can't tell whether the site's certificate is still good. Its clock is set by the GPS, or by the network.");
			return false;
		}
#ifdef ESP_PLATFORM
		if (llabs((long long)time(NULL) - now) > 2) {	// (what a certificate's days are held against)
			const struct timeval tv = { .tv_sec = (time_t)now };
			(void)settimeofday(&tv, NULL);
		}
#endif
		r = wire_secure(&c->w, j->u.host, TLS_MS);
		if (r != WIRE_OK) {
			FAULT(f, r == WIRE_NO_MEMORY ? WEB_TOO_BIG : r == WIRE_QUIET ? WEB_NO_ANSWER : WEB_BROKEN, "%s", r == WIRE_NO_MEMORY ? "There is no memory for it." :
			      r == WIRE_TLS ? "It has no way to keep what is said private that is safe enough for here." : "It hung up before anything was said.");
			return false;
		}
		LOCK();
		k = known_of(h, true);
		const bool same = !memcmp(k->print, c->w.print, sizeof(k->print));
		k->wrong = c->w.wrong;
		snprintf(k->safe.owner, sizeof(k->safe.owner), "%s", c->w.owner);
		snprintf(k->safe.by, sizeof(k->safe.by), "%s", c->w.by);
		k->safe.until = c->w.until;
		const bool fine = !k->wrong || (k->excused && same && !is_strict(j->u.host));
		k->excused = k->excused && same;
		memcpy(k->print, c->w.print, sizeof(k->print));
		k->safe.how = !fine ? SAFE_NOT : k->wrong ? SAFE_EXCUSED : SAFE_YES;
		if (!fine) {
			f->fault = WEB_BAD_CERT;
			say_wrong(k, f->why, sizeof(f->why));
		}
		UNLOCK();
		if (!fine)
			return false;
	}
	LOCK();
	snprintf(c->host, sizeof(c->host), "%s", j->u.host);
	c->port = port_of(j);
	c->tls = tls_of(j);
	UNLOCK();
	return true;
}

static bool put(job_t *j, const uint8_t *b, size_t n)	// some of what it is, for whoever asked for it. False: nobody wants it any more
{
	while (n) {
		size_t k = 0;
		LOCK();
		const bool gone = !on || j->dropped;
		if (!gone && !j->ring)
			j->ring = BIG(RING);
		if (j->ring && !gone) {
			const size_t at = j->in % RING, room = RING - (j->in - j->out);
			k = room < RING - at ? room : RING - at;
			k = k < n ? k : n;
			memcpy(j->ring + at, b, k);
			j->in += k;
		}
		const bool none = !j->ring;
		UNLOCK();
		if (gone || none)
			return false;
		b += k;
		n -= k;
		if (!k)
			nap(4);
	}
	return true;
}

// ---- A file -----------------------------------------------------------------------------------------------------------
static bool its(const job_t *j) { return saving.state == SAVE_GOING && j->id == saving_id; }	// (locked) it is still wanted
static void save_over(job_t *j, const char *why)
{
	char part[300];
	if (j->fd >= 0)
		close(j->fd);
	j->fd = -1;
	snprintf(part, sizeof(part), "%s.part", j->path);
	LOCK();
	if (!its(j))			// (stopped as it was waited for, there is no other word of that: it isn't whole, and what there was stays)
		why = "stopped";
	UNLOCK();
	if (!why) {
		(void)unlink(j->path);		// (a FAT card renames onto nothing that is there)
		if (rename(part, j->path) != 0)
			why = "It couldn't be given its name.";
	}
	if (why)
		(void)unlink(part);
	LOCK();
	if (its(j)) {
		saving.state = why ? SAVE_BROKE : SAVE_DONE;
		snprintf(saving.why, sizeof(saving.why), "%s", why ? why : "");
	}
	j->fault = 0;
	j->st = J_OVER;
	UNLOCK();
}
// Its header has come. 1: go on, 0: it is somewhere else, and that is where to go on, -1: it is over
static int save_begin(job_t *j, const httpc_t *h)
{
	const char *v = httpc_header(h, "Location");
	char part[300];
	if (h->status >= 300 && h->status < 400 && v && *v && ++j->hops < 6) {
		// (an address of its own, or one that goes by this one)
		httpc_url_t u;
		const char *host = strstr(j->url, "://") + 3;
		const size_t root = (size_t)(host - j->url) + strcspn(host, "/?#");
		size_t dir = root;
		for (size_t i = root; j->url[i] && j->url[i] != '?' && j->url[i] != '#'; i++)
			if (j->url[i] == '/')
				dir = i + 1;
		const size_t keep = httpc_url(v, &u) ? 0 : v[0] == '/' && v[1] == '/' ? (size_t)(host - j->url) - 2 : v[0] == '/' ? root : dir;
		char *to = malloc(keep + strlen(v) + 2);
		if (!to)
			return save_over(j, "There is no memory for it."), -1;
		memcpy(to, j->url, keep);
		sprintf(to + keep, "%s%s", keep == root && v[0] != '/' ? "/" : "", v);
		const bool was = j->u.https;
		char name[256];
		snprintf(name, sizeof(name), "%s", j->u.host);
		free(j->url);
		j->url = to;
		if (!httpc_url(j->url, &j->u) || !port_is_free(j->u.port) || (was && !j->u.https))
			return save_over(j, was ? "It is sent on to a place that isn't private." : "It is sent on to nowhere."), -1;
		if (strcmp(name, j->u.host))
			j->head[0] = 0;		// (what goes with it was for the first site alone)
		return 0;
	}
	if (h->status != 200) {
		snprintf(part, sizeof(part), "The site says no (%d).", h->status);
		return save_over(j, part), -1;
	}
	snprintf(part, sizeof(part), "%s.part", j->path);
	j->fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (j->fd < 0)
		return save_over(j, "It can't be written there."), -1;
	v = httpc_header(h, "Content-Length");
	LOCK();
	if (its(j)) {
		saving.have = 0;
		saving.all = v ? (uint32_t)strtoul(v, NULL, 10) : 0;
	}
	UNLOCK();
	return 1;
}
static bool save_more(job_t *j, const uint8_t *b, size_t n)
{
	if (write(j->fd, b, n) != (ssize_t)n) {
		save_over(j, "There is no more room for it.");
		return false;
	}
	LOCK();
	const bool stopped = !its(j);
	if (!stopped)
		saving.have += (uint32_t)n;
	UNLOCK();
	if (stopped)
		save_over(j, "stopped");
	return !stopped;
}

// ---- One after another ------------------------------------------------------------------------------------------------
// Its header has come: what it says about the site itself, and then it is for whoever asked
static void headed(job_t *j, const httpc_t *h)
{
	LOCK();
	if (tls_of(j)) {
		known_t *const k = known_of(mark(j->u.host), true);
		const char *v = httpc_header(h, "Strict-Transport-Security");
		httpc_url_t to;
		if (v && !k->wrong)
			take_strict(j->u.host, v);
		v = httpc_header(h, "Location");
		if (h->status >= 300 && h->status < 400 && v && httpc_url(v, &to) && !to.https && !strcmp(to.host, j->u.host) && !is_strict(j->u.host)) {
			k->what |= K_PLAIN;		// it wants to be had by HTTP: it isn't sent back here once more
			k->what &= (uint8_t)~K_TRIED;
		} else {
			k->what |= K_WORKS;
			k->what &= (uint8_t)~(K_TRIED | K_PLAIN);
		}
	}
	j->status = h->status;
	j->lines = calloc(1, h->head_n + 2);
	if (j->lines && h->head)
		memcpy(j->lines, h->head, h->head_n);
	j->headed = true;
	UNLOCK();
}

static void over(conn_t *c, job_t *j, const fault_t *f)
{
	if (j->path) {
		save_over(j, f ? f->why : NULL);
	} else {
		LOCK();
		if (f && !j->headed && !j->dropped) {
			known_t *const k = known_of(mark(j->u.host), true);
			// HTTPS was only tried: what was asked for was HTTP, and that is what there is
			if (j->u.https && k->what & K_TRIED && !(k->what & K_WORKS) && !is_strict(j->u.host) &&
			    (f->fault == WEB_NO_ANSWER || f->fault == WEB_BAD_CERT || f->fault == WEB_BROKEN)) {
				k->what |= K_PLAIN;
				k->what &= (uint8_t)~K_TRIED;
				if (!send_on(j, false))
					fail(j, f->fault, f->why);
			} else {
				fail(j, f->fault, f->why);
			}
		} else if (f) {
			fail(j, f->fault, f->why);
		} else {
			j->st = J_OVER;
		}
		UNLOCK();
	}
	c->last = hw_ms();
}

static void serve(conn_t *c, job_t *j)
{
	httpc_t h;
	fault_t f = { 0 };
	bool again;
	int r, got;
start:
	httpc_begin(&h);
	again = goes(c, j) && !j->post;		// on the line there is. If that was hung up meanwhile, once more on a new one
	for (;;) {
		size_t n = 0;
		if (!again && !call(c, j, &f)) {
			hang_up(c);
			over(c, j, f.fault ? &f : NULL);
			return;
		}
		const httpc_ask_t a = { .agent = agent, .head = j->head, .post = j->post, .type = j->type, .body_n = j->body_n };
		char *ask = httpc_request(&j->u, &a, &n);
		r = ask ? wire_send(&c->w, ask, n, MORE_MS) : WIRE_NO_MEMORY;
		free(ask);
		if (r == WIRE_OK && j->post)
			r = wire_send(&c->w, j->body, j->body_n, 4 * MORE_MS);
		got = 0;
		if (r == WIRE_OK)
			r = wire_take(&c->w, c->buf, PIECE, WAIT_MS, &got);
		if (!again || r == WIRE_STOPPED || (r == WIRE_OK && got))
			break;
		again = false;
	}
	while (r == WIRE_OK) {
		const uint8_t *p = c->buf;
		size_t n = (size_t)got;
		int e = got ? HC_MORE : httpc_closed(&h);
		while (got && (e = httpc_next(&h, &p, &n)) != HC_MORE) {
			if (e == HC_HEAD && j->path) {
				const int k = save_begin(j, &h);
				if (k <= 0) {
					httpc_end(&h);
					hang_up(c);
					if (!k)
						goto start;
					c->last = hw_ms();
					return;
				}
			} else if (e == HC_HEAD) {
				headed(j, &h);
			} else if (e == HC_BODY && j->path) {
				if (!save_more(j, h.b, h.n)) {
					httpc_end(&h);
					hang_up(c);
					c->last = hw_ms();
					return;
				}
			} else if (e == HC_BODY) {
				if (!put(j, h.b, h.n)) {
					// (what is left of a word or two, as goes with one that is sent on, is quicker read than a new call is made)
					if (!on || !h.sized || h.left > 2 * PIECE) {
						r = WIRE_STOPPED;
						break;
					}
				}
			} else {
				break;
			}
		}
		if (r != WIRE_OK || e == HC_END || e == HC_BAD) {
			const bool keep = r == WIRE_OK && e == HC_END && h.keep && !n;
			if (e == HC_BAD)
				FAULT(&f, h.head ? WEB_BROKEN : WEB_NO_ANSWER, "%s", h.why ? h.why : "What came makes no sense.");
			httpc_end(&h);
			if (!keep)
				hang_up(c);
			over(c, j, f.fault ? &f : NULL);
			return;
		}
		const bool dropped = j->dropped;
		if (dropped)
			c->w.stop = NULL;		// (the few bytes that are left of it)
		r = wire_take(&c->w, c->buf, PIECE, dropped ? 500 : MORE_MS, &got);
		c->w.stop = unwanted;
		if (dropped && (r != WIRE_OK || !got))
			r = WIRE_STOPPED;
	}
	if (r != WIRE_STOPPED)
		FAULT(&f, r == WIRE_QUIET && !h.head ? WEB_NO_ANSWER : WEB_BROKEN, "%s", r == WIRE_QUIET ? "It has been waited for long enough." : "It hung up in the middle.");
	httpc_end(&h);
	hang_up(c);
	over(c, j, f.fault ? &f : NULL);
}

static void work(void *arg)
{
	conn_t *const c = arg;
	for (;;) {
		LOCK();
		job_t *const j = on ? pick(c) : NULL;
		if (j)
			j->st = J_RUNS;
		c->j = j;
		UNLOCK();
		if (j) {
			serve(c, j);
			LOCK();
			c->j = NULL;
			if (j->dropped || !on || j->path)
				job_free(j);
			UNLOCK();
			continue;
		}
		if (c->host[0] && (!on || hw_ms() - c->last > KEEP_MS))
			hang_up(c);
		hear(c->host[0] || on ? 1000 : 600000);
	}
}

// ---- For the browser's task, and the screens -------------------------------------------------------------------------
void webnet_start(const char *who)
{
	static int begun;
	if (!locks() || !wire_ready())
		return;
	LOCK();
	snprintf(agent, sizeof(agent), "%s", who);
	memset(known, 0, sizeof(known));
	shown_host = hand_host = 0;
	for (int i = 0; i < JOBS; i++)
		if (jobs[i].st != J_RUNS && !jobs[i].path)	// (a file for somebody else may be waiting for its turn)
			job_free(&jobs[i]);
	on = true;
	UNLOCK();
	for (; begun < WORKERS; begun++) {
		conn_t *const c = &conns[begun];
		c->w = (wire_t){ .s = -1, .stop = unwanted, .arg = c };
		c->buf = c->buf ? c->buf : BIG(PIECE);
		if (!c->buf || !begin(work, c))
			break;
	}
}

// What the pages asked for isn't wanted any more. all: nor is a file that is on its way, and nothing goes on
static void let_go(bool all)
{
	if (!locks())
		return;
	LOCK();
	on = on && !all;
	for (int i = 0; i < JOBS; i++)
		if (jobs[i].path && !all)
			continue;
		else if (jobs[i].st == J_RUNS)
			jobs[i].dropped = true;
		else
			job_free(&jobs[i]);
	if (all && saving.state == SAVE_GOING) {
		saving.state = SAVE_BROKE;
		snprintf(saving.why, sizeof(saving.why), "The browser was closed.");
	}
	memset(known, 0, sizeof(known));	// (where one has been isn't kept, nor what was excused)
	UNLOCK();
	ring();
}
void webnet_stop(void) { let_go(true); }
void webnet_leave(void) { let_go(false); }

static uint64_t host_mark(const char *url)
{
	httpc_url_t u;
	return httpc_url(url, &u) ? mark(u.host) : 0;
}
void webnet_by_hand(const char *url)
{
	LOCK();
	hand_host = host_mark(url);
	UNLOCK();
}
void webnet_shown(const char *url)
{
	LOCK();
	shown_host = host_mark(url);
	UNLOCK();
}
bool webnet_bad(const char *url, char *why, size_t n)
{
	bool bad = false;
	LOCK();
	httpc_url_t u;
	const known_t *const k = httpc_url(url, &u) ? known_of(mark(u.host), false) : NULL;
	if (k && k->what & K_NEAR) {
		snprintf(why, n, "A page from outside sent you to %s, which is in the network that the P4 is on itself. The sign-in page of a hotel's Wi-Fi is there, and so is the router.", u.host);
		bad = true;
	} else if (k && k->wrong && !k->excused && !is_strict(u.host)) {
		say_wrong(k, why, n);
		bad = true;
	}
	UNLOCK();
	return bad;
}
void webnet_excuse(const char *url)
{
	LOCK();
	known_t *const k = known_of(host_mark(url), false);
	if (k && k->what & K_NEAR)
		k->what = (uint8_t)((k->what & ~K_NEAR) | K_OWN);
	else if (k)
		k->excused = true;
	UNLOCK();
}
void webnet_safe(const char *url, web_safe_t *s)
{
	httpc_url_t u;
	memset(s, 0, sizeof(*s));
	if (!httpc_url(url, &u) || !u.https)
		return;
	LOCK();
	const known_t *const k = known_of(mark(u.host), false);
	if (k)
		*s = k->safe;
	UNLOCK();
}

bool webnet_save(const char *url, const char *head, const char *path, const char *name)
{
	bool ok = false;
	LOCK();
	job_t *const j = on && saving.state != SAVE_GOING ? job_new() : NULL;
	if (j) {
		j->url = strdup(url);
		j->head = strdup(head ? head : "");
		j->path = strdup(path);
		j->what = WEB_FOR_PAGE;
		ok = j->url && j->head && j->path && httpc_url(j->url, &j->u) && port_is_free(j->u.port);
		if (ok) {
			memset(&saving, 0, sizeof(saving));
			snprintf(saving.name, sizeof(saving.name), "%s", name);
			saving.state = SAVE_GOING;
			saving_id = j->id;
			j->st = J_WAITS;
		} else {
			job_free(j);
		}
	}
	UNLOCK();
	if (ok)
		ring();
	return ok;
}
void webnet_saving(web_save_t *s)
{
	if (!locks()) {
		memset(s, 0, sizeof(*s));
		return;
	}
	LOCK();
	*s = saving;
	UNLOCK();
}
void webnet_save_stop(void)
{
	if (!locks())
		return;
	LOCK();
	saving.state = SAVE_NONE;
	for (int i = 0; i < JOBS; i++)
		if (jobs[i].path && jobs[i].st == J_RUNS)
			jobs[i].dropped = true;		// (its task looks up from whatever it waits for, and takes away what has come)
		else if (jobs[i].path && jobs[i].st == J_WAITS)
			job_free(&jobs[i]);
	UNLOCK();
	ring();
}
