// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "webwire.h"
#include "../hw.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/random.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif
#include "mbedtls/error.h"
#include "mbedtls/oid.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#define SLICE 60u			// ms: how often stop is asked

// ---- Where a name is -----------------------------------------------------------------------------------------------
#ifndef ESP_PLATFORM
int (*wire_try_find)(const char *host, uint32_t *ip, int max);
void (*wire_try_dial)(uint32_t *ip, uint16_t *port);
#endif
int wire_find(const char *host, uint32_t *ip, int max)
{
	const struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
	struct addrinfo *a = NULL;
	int n = 0;
#ifndef ESP_PLATFORM
	if (wire_try_find)
		return wire_try_find(host, ip, max);
#endif
	if (getaddrinfo(host, NULL, &want, &a) != 0)
		return 0;
	for (const struct addrinfo *i = a; i && n < max; i = i->ai_next) {
		if (i->ai_family != AF_INET)
			continue;
		const uint32_t v = ntohl(((const struct sockaddr_in *)(const void *)i->ai_addr)->sin_addr.s_addr);
		int k = 0;
		while (k < n && ip[k] != v)
			k++;
		if (k == n)
			ip[n++] = v;
	}
	freeaddrinfo(a);
	return n;
}

// ---- The line itself -----------------------------------------------------------------------------------------------
static int wait(wire_t *w, bool to_send, uint32_t t0, uint32_t ms)	// until something can be sent, or taken
{
	for (;;) {
		if (w->stop && w->stop(w->arg))
			return WIRE_STOPPED;
		const uint32_t gone = hw_ms() - t0;
		if (gone >= ms)
			return WIRE_QUIET;
		const uint32_t k = ms - gone < SLICE ? ms - gone : SLICE;
		struct timeval tv = { .tv_sec = 0, .tv_usec = (long)k * 1000 };
		fd_set f;
		FD_ZERO(&f);
		FD_SET(w->s, &f);
		const int r = select(w->s + 1, to_send ? NULL : &f, to_send ? &f : NULL, NULL, &tv);
		if (r > 0)
			return WIRE_OK;
		if (r < 0 && errno != EINTR)
			return WIRE_LOST;
	}
}

int wire_dial(wire_t *w, uint32_t ip, uint16_t port, uint32_t ms)
{
#ifndef ESP_PLATFORM
	if (wire_try_dial)
		wire_try_dial(&ip, &port);
#endif
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(ip) };
	const uint32_t t0 = hw_ms();
	int one = 1, e = 0;
	socklen_t n = sizeof(e);
	w->tls = NULL;
	w->wrong = 0;
	w->s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (w->s < 0)
		return WIRE_NO_MEMORY;
	(void)setsockopt(w->s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	(void)fcntl(w->s, F_SETFL, fcntl(w->s, F_GETFL, 0) | O_NONBLOCK);
	int r = WIRE_OK;
	if (connect(w->s, (const struct sockaddr *)(const void *)&a, sizeof(a)) != 0) {
		r = errno == EINPROGRESS ? wait(w, true, t0, ms) : WIRE_REFUSED;
		if (r == WIRE_OK && (getsockopt(w->s, SOL_SOCKET, SO_ERROR, &e, &n) != 0 || e))
			r = e == ECONNREFUSED || e == ECONNRESET ? WIRE_REFUSED : WIRE_NO_ANSWER;
		else if (r == WIRE_QUIET || r == WIRE_LOST)
			r = WIRE_NO_ANSWER;
	}
	if (r != WIRE_OK)
		wire_close(w);
	return r;
}

// ---- TLS ----------------------------------------------------------------------------------------------------------
#ifndef ESP_PLATFORM
const char *wire_roots;
static mbedtls_x509_crt roots;
#endif
static mbedtls_ssl_config conf;
static bool ready;

static int rnd(void *p, unsigned char *b, size_t n)
{
	(void)p;
#ifdef ESP_PLATFORM
	esp_fill_random(b, n);
	return 0;
#else
	return getrandom(b, n, 0) == (ssize_t)n ? 0 : MBEDTLS_ERR_SSL_NO_RNG;
#endif
}

// Whether those the P4 trusts vouch for this certificate: it is one of theirs, or one of them has signed it
static bool vouched(mbedtls_x509_crt *c)
{
#ifdef ESP_PLATFORM
	extern int esp_crt_verify_callback(void *p, mbedtls_x509_crt *crt, int depth, uint32_t *flags);	// (ESP-IDF's list of them)
	uint32_t f = MBEDTLS_X509_BADCERT_NOT_TRUSTED;
	return esp_crt_verify_callback(NULL, c, 0, &f) == 0 && !f;
#else
	for (mbedtls_x509_crt *r = &roots; r && r->version; r = r->next) {
		if (r->raw.len == c->raw.len && !memcmp(r->raw.p, c->raw.p, r->raw.len))
			return true;
		unsigned char h[MBEDTLS_MD_MAX_SIZE];
		const mbedtls_md_info_t *const m = mbedtls_md_info_from_type(c->MBEDTLS_PRIVATE(sig_md));
		if (r->subject_raw.len == c->issuer_raw.len && !memcmp(r->subject_raw.p, c->issuer_raw.p, r->subject_raw.len) && m &&
		    mbedtls_pk_can_do(&r->pk, c->MBEDTLS_PRIVATE(sig_pk)) && mbedtls_md(m, c->tbs.p, c->tbs.len, h) == 0 &&
		    mbedtls_pk_verify_ext(c->MBEDTLS_PRIVATE(sig_pk), c->MBEDTLS_PRIVATE(sig_opts), &r->pk, c->MBEDTLS_PRIVATE(sig_md), h,
					  mbedtls_md_get_size(m), c->MBEDTLS_PRIVATE(sig).p, c->MBEDTLS_PRIVATE(sig).len) == 0)
			return true;
	}
	return false;
#endif
}

static void name_of(const mbedtls_x509_name *n, char *b, size_t max)	// the organization, or failing that its common name
{
	const mbedtls_x509_name *best = NULL;
	for (; n; n = n->next)
		if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_ORGANIZATION, &n->oid) == 0)
			best = n;
		else if (!best && MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &n->oid) == 0)
			best = n;
	size_t k = best ? best->val.len : 0;
	k = k < max - 1 ? k : max - 1;
	for (size_t i = 0; i < k; i++)
		b[i] = best->val.p[i] >= ' ' && best->val.p[i] != 127 ? (char)best->val.p[i] : '?';
	b[k] = 0;
}

static int64_t since_1970(const mbedtls_x509_time *t)
{
	const int y = t->year - (t->mon < 3), m = (t->mon + 9) % 12, era = y / 400, yoe = y % 400;
	const int doy = (153 * m + 2) / 5 + t->day - 1;
	return ((int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400 + t->hour * 3600 + t->min * 60 + t->sec;
}

// Each certificate the site sent, from the last down to its own: each has signed the one after it, or that one is marked. What is wrong
// with those over one that is vouched for is of no matter: many sites send more than they need, and some of it has run out
static int look(void *p, mbedtls_x509_crt *c, int depth, uint32_t *flags)
{
	wire_t *const w = p;
	w->above = vouched(c) ? *flags & ~(uint32_t)MBEDTLS_X509_BADCERT_NOT_TRUSTED : w->above | *flags;
	*flags = 0;
	if (depth == 0) {
		(void)mbedtls_sha256(c->raw.p, c->raw.len, w->print, 0);
		name_of(&c->issuer, w->by, sizeof(w->by));
		name_of(&c->subject, w->owner, sizeof(w->owner));
		w->until = since_1970(&c->valid_to);
	}
	return 0;
}

static uint32_t wrong(uint32_t f)
{
	uint32_t w = 0;
	if (f & MBEDTLS_X509_BADCERT_EXPIRED)
		w |= WRONG_OLD;
	if (f & MBEDTLS_X509_BADCERT_FUTURE)
		w |= WRONG_EARLY;
	if (f & MBEDTLS_X509_BADCERT_CN_MISMATCH)
		w |= WRONG_NAME;
	if (f & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
		w |= WRONG_UNKNOWN;
	if (f & (MBEDTLS_X509_BADCERT_BAD_MD | MBEDTLS_X509_BADCERT_BAD_PK | MBEDTLS_X509_BADCERT_BAD_KEY))
		w |= WRONG_WEAK;
	if (f & ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE | MBEDTLS_X509_BADCERT_CN_MISMATCH | MBEDTLS_X509_BADCERT_NOT_TRUSTED |
			    MBEDTLS_X509_BADCERT_BAD_MD | MBEDTLS_X509_BADCERT_BAD_PK | MBEDTLS_X509_BADCERT_BAD_KEY))
		w |= WRONG_OTHER;
	return w;
}

bool wire_ready(void)
{
	static const char *alpn[] = { "http/1.1", NULL };
	// Only what keeps a secret secret even if the site's key is found out later (ECDHE), and no worn-out ciphers
	static const int suites[] = {
		MBEDTLS_TLS1_3_AES_128_GCM_SHA256, MBEDTLS_TLS1_3_AES_256_GCM_SHA384, MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256,
		MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
		MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
		MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
		MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256,
		MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA384, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA384, 0,
	};
	if (ready)
		return true;
	mbedtls_ssl_config_init(&conf);
	if (psa_crypto_init() != PSA_SUCCESS ||
	    mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
		mbedtls_ssl_config_free(&conf);
		return false;
	}
#ifdef ESP_PLATFORM
	esp_log_level_set("esp-x509-crt-bundle", ESP_LOG_NONE);	// (it calls each that is only vouched for by the next an error)
	if (esp_crt_bundle_attach(&conf) != ESP_OK) {
		mbedtls_ssl_config_free(&conf);
		return false;
	}
#else
	mbedtls_x509_crt_init(&roots);
	if (wire_roots)
		(void)mbedtls_x509_crt_parse_file(&roots, wire_roots);
	static mbedtls_x509_crt none;
	mbedtls_ssl_conf_ca_chain(&conf, &none, NULL);
#endif
	// (what is wrong with a certificate is found out by look, and acted on before anything is said)
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
	mbedtls_ssl_conf_rng(&conf, rnd, NULL);
	mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_ciphersuites(&conf, suites);
	(void)mbedtls_ssl_conf_alpn_protocols(&conf, alpn);
	return ready = true;
}

static int out(void *p, const unsigned char *b, size_t n)
{
	const wire_t *const w = p;
	const int r = (int)send(w->s, b, n, MSG_NOSIGNAL);
	return r >= 0 ? r : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : -0x4E;	// (NET_SEND_FAILED)
}
static int in(void *p, unsigned char *b, size_t n)
{
	const wire_t *const w = p;
	const int r = (int)recv(w->s, b, n, 0);
	return r >= 0 ? r : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : -0x4C;	// (NET_RECV_FAILED)
}

int wire_secure(wire_t *w, const char *host, uint32_t ms)
{
	const uint32_t t0 = hw_ms();
	mbedtls_ssl_context *const s = calloc(1, sizeof(*s));
	if (!s)
		return WIRE_NO_MEMORY;
	mbedtls_ssl_init(s);
	w->tls = s;
	w->wrong = w->above = 0;
	w->by[0] = w->owner[0] = 0;
	w->until = 0;
	memset(w->print, 0, sizeof(w->print));
	if (!ready || mbedtls_ssl_setup(s, &conf) != 0 || mbedtls_ssl_set_hostname(s, host) != 0)
		return WIRE_NO_MEMORY;
	mbedtls_ssl_set_verify(s, look, w);
	mbedtls_ssl_set_bio(s, w, out, in, NULL);
	for (;;) {
		int r = mbedtls_ssl_handshake(s);
		if (!r)
			break;
		if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE)
			return r == MBEDTLS_ERR_SSL_CONN_EOF || r == -0x4C || r == -0x4E ? WIRE_LOST : r == MBEDTLS_ERR_SSL_ALLOC_FAILED ? WIRE_NO_MEMORY : WIRE_TLS;
		r = wait(w, r == MBEDTLS_ERR_SSL_WANT_WRITE, t0, ms);
		if (r != WIRE_OK)
			return r;
	}
	w->wrong = wrong(w->above | mbedtls_ssl_get_verify_result(s));
	return WIRE_OK;
}

// ---- What is said -------------------------------------------------------------------------------------------------
int wire_send(wire_t *w, const void *b, size_t n, uint32_t ms)
{
	const uint8_t *p = b;
	const uint32_t t0 = hw_ms();
	while (n) {
		int r = w->tls ? mbedtls_ssl_write(w->tls, p, n) : out(w, p, n);
		if (r > 0) {
			p += r;
			n -= (size_t)r;
			continue;
		}
		if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
			continue;
		if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE)
			return WIRE_LOST;
		r = wait(w, r == MBEDTLS_ERR_SSL_WANT_WRITE, t0, ms);
		if (r != WIRE_OK)
			return r;
	}
	return WIRE_OK;
}

int wire_take(wire_t *w, void *b, size_t n, uint32_t ms, int *got)
{
	const uint32_t t0 = hw_ms();
	*got = 0;
	for (;;) {
		int r = w->tls ? mbedtls_ssl_read(w->tls, b, n) : in(w, b, n);
		if (r > 0) {
			*got = r;
			return WIRE_OK;
		}
		if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF)
			return WIRE_OK;
		if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
			continue;
		if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE)
			return WIRE_LOST;
		r = wait(w, r == MBEDTLS_ERR_SSL_WANT_WRITE, t0, ms);
		if (r != WIRE_OK)
			return r;
	}
}

void wire_close(wire_t *w)
{
	if (w->tls) {
		(void)mbedtls_ssl_close_notify(w->tls);		// (said once: whether it is heard isn't waited for)
		mbedtls_ssl_free(w->tls);
		free(w->tls);
	}
	if (w->s >= 0)
		close(w->s);
	w->tls = NULL;
	w->s = -1;
}
