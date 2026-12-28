// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// Pages and what is in them, by HTTP and HTTPS. The fetching itself, the certificates and what isn't to be fetched are the
// P4's (webapi.h: ask, got, drop). This side has the cookies, forms, and where a site sends one on to
#include "front.h"
#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/urldb.h"
#include "netsurf/inttypes.h"
#include "utils/corestrings.h"
#include "utils/http/response-codes.h"
#include "utils/messages.h"
#include "utils/nsoption.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "own.h"
#include "cookies.h"
#include <nspsl.h>
#include <nsutils/base64.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct get {
	struct get *next;
	struct fetch *f;
	nsurl *url;
	char *head;			// what goes with it
	char *body, *type;		// what is posted
	uint32_t body_n;
	char *to;			// where it is sent on to
	char *realm;
	int id, status;
	bool only_2xx, gone, headed;	// gone: aborted
	bool came;			// some of it has
	bool html;			// what is to come is a page, going by its header
	bool elsewhere;			// it was a page of another site that sent one here
	uint8_t waits;			// turns that it has waited for memory
} get_t;
static get_t *running;

bool net_busy(void) { return running != NULL; }

// ---- Whether two addresses are the same site's: example.co.nz and www.example.co.nz are, a.github.io and b.github.io aren't
static bool same_site(nsurl *a, nsurl *b)
{
	bool same = false;
	lwc_string *x = nsurl_get_component(a, NSURL_HOST), *y = nsurl_get_component(b, NSURL_HOST);
	if (x && y) {
		const char *p = nspsl_getpublicsuffix(lwc_string_data(x)), *q = nspsl_getpublicsuffix(lwc_string_data(y));
		if (p && q)
			same = !strcasecmp(p, q);
		else
			(void)lwc_string_isequal(x, y, &same);
	}
	if (x)
		lwc_string_unref(x);
	if (y)
		lwc_string_unref(y);
	return same;
}

// Where it is, for the cookies
typedef struct { lwc_string *host, *path; bool https; } place_t;
static bool place(nsurl *url, place_t *p)
{
	lwc_string *s = nsurl_get_component(url, NSURL_SCHEME);
	p->host = nsurl_get_component(url, NSURL_HOST);
	p->path = nsurl_get_component(url, NSURL_PATH);
	p->https = false;
	if (s) {
		(void)lwc_string_isequal(s, corestring_lwc_https, &p->https);
		lwc_string_unref(s);
	}
	return p->host != NULL;
}
static void place_end(place_t *p)
{
	if (p->host)
		lwc_string_unref(p->host);
	if (p->path)
		lwc_string_unref(p->path);
	p->host = p->path = NULL;
}

// ---- What goes with it ---------------------------------------------------------------------------------------------------
static bool add(char **s, const char *a, const char *b)
{
	const size_t n = *s ? strlen(*s) : 0, na = strlen(a), nb = b ? strlen(b) : 0;
	char *t = realloc(*s, n + na + nb + 3);
	if (!t)
		return false;
	memcpy(t + n, a, na);
	if (nb)
		memcpy(t + n + na, b, nb);
	memcpy(t + n + na + nb, "\r\n", 3);
	*s = t;
	return true;
}

// a form with a file or more than one kind of thing in it
static bool form(get_t *g, const struct fetch_multipart_data *m)
{
	char edge[40], *out = NULL, *t;
	size_t n = 0;
	snprintf(edge, sizeof(edge), "----tropo%08x%08x", (unsigned)H->random(), (unsigned)H->random());
	for (; m; m = m->next) {
		if (m->file)			// (there are no files here to be sent)
			continue;
		const size_t k = strlen(m->name) + strlen(m->value) + strlen(edge) + 80;
		t = realloc(out, n + k);
		if (!t) {
			free(out);
			return false;
		}
		out = t;
		n += (size_t)snprintf(out + n, k, "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n", edge, m->name, m->value);
	}
	t = realloc(out, n + strlen(edge) + 8);
	if (!t) {
		free(out);
		return false;
	}
	n += (size_t)snprintf(t + n, strlen(edge) + 8, "--%s--\r\n", edge);
	g->body = t;
	g->body_n = (uint32_t)n;
	g->type = malloc(strlen(edge) + 40);
	if (g->type)
		sprintf(g->type, "multipart/form-data; boundary=%s", edge);
	return g->type != NULL;
}

static void gone(get_t *g)
{
	if (g->id)
		H->drop(g->id);
	nsurl_unref(g->url);
	free(g->head);
	free(g->body);
	free(g->type);
	free(g->to);
	free(g->realm);
	free(g);
}

static void *n_setup(struct fetch *f, struct nsurl *url, bool only_2xx, bool downgrade, const char *post, const struct fetch_multipart_data *parts,
		     const char **headers)
{
	(void)downgrade;
	get_t *g = calloc(1, sizeof(*g));
	if (!g)
		return NULL;
	g->f = f;
	g->url = nsurl_ref(url);
	g->only_2xx = only_2xx;
	bool ok = true;
	if (!fetch_for(f)) {
		g->elsewhere = front_found;
		front_found = false;
	}
	if (post) {
		g->body = strdup(post);
		g->body_n = (uint32_t)strlen(post);
		g->type = strdup("application/x-www-form-urlencoded");
		ok = g->body && g->type;
	} else if (parts) {
		ok = form(g, parts);
	}
	for (int i = 0; headers && headers[i] && ok; i++) {
		// "Referer: https://a.site/its/page?x": another site is told only which site it came from
		nsurl *from = fetch_for(f);
		if (!strncasecmp(headers[i], "Referer:", 8)) {
			g->elsewhere = true;
			if (!from || !same_site(from, url)) {
				nsurl *r = NULL, *o = NULL;
				const char *v = headers[i] + 8;
				while (*v == ' ')
					v++;
				if (nsurl_create(v, &r) == NSERROR_OK && !same_site(r, url) && nsurl_join(r, "/", &o) == NSERROR_OK) {
					ok = add(&g->head, "Referer: ", nsurl_access(o));
				} else {
					ok = add(&g->head, headers[i], NULL);
					g->elsewhere = false;
				}
				if (r)
					nsurl_unref(r);
				if (o)
					nsurl_unref(o);
				continue;
			}
		}
		ok = add(&g->head, headers[i], NULL);
	}
	if (!ok) {
		gone(g);
		return NULL;
	}
	return g;
}

static bool n_start(void *p)
{
	get_t *g = p;
	nsurl *from = fetch_for(g->f);
	g->next = running;
	running = g;
	if (from && (W.flags & WEB_NO_ADS) && !same_site(from, g->url)) {
		lwc_string *host = nsurl_get_component(g->url, NSURL_HOST);
		const bool ad = host && ads_from(lwc_string_data(host));
		if (host)
			lwc_string_unref(host);
		if (ad)
			return true;		// (without a number: it fails at the next turn, as if it weren't there)
	}
	// cookies: only the site's own. One that is only on the page as a part of it, from elsewhere, gets none and leaves none
	if (!from || same_site(from, g->url)) {
		place_t at;
		char *c = NULL;
		if (place(g->url, &at))
			c = cookies_give(at.https, lwc_string_data(at.host), at.path ? lwc_string_data(at.path) : "/", from || !g->elsewhere, !g->body);
		if (c)
			(void)add(&g->head, "Cookie: ", c);
		free(c);
		place_end(&at);
	}
	// a name and a password that were given for it (about:query/auth)
	const char *who = !from || same_site(from, g->url) ? urldb_get_auth_details(g->url, NULL) : NULL;
	if (who) {
		uint8_t *b = NULL;
		size_t n = 0;
		if (nsu_base64_encode_alloc((const uint8_t *)who, strlen(who), &b, &n) == NSUERROR_OK) {
			char *t = strndup((const char *)b, n);
			if (t)
				(void)add(&g->head, "Authorization: Basic ", t);
			free(t);
		}
		free(b);
	}
	const web_ask_t a = { .url = nsurl_access(g->url), .head = g->head ? g->head : "", .site = from ? nsurl_access(from) : NULL,
			      .body = (const uint8_t *)g->body, .body_n = g->body_n, .body_type = g->type, .what = from ? WEB_FOR_PART : WEB_FOR_PAGE };
	g->id = H->ask(&a);
	return true;
}

static void n_abort(void *p)
{
	get_t *g = p, *r = running;
	g->gone = true;
	while (r && r != g)
		r = r->next;
	if (!r) {			// it was still waiting for its turn
		struct fetch *f = g->f;
		fetch_remove_from_queues(f);
		fetch_free(f);
	}
}
static void n_free(void *p)
{
	get_t *g = p;
	for (get_t **q = &running; *q; q = &(*q)->next)
		if (*q == g) {
			*q = g->next;
			break;
		}
	gone(g);
}

static void tell(get_t *g, fetch_msg_type t, const char *s)
{
	fetch_msg m = { .type = t };
	if (t == FETCH_REDIRECT)
		m.data.redirect = s;
	else if (t == FETCH_AUTH)
		m.data.auth.realm = s;
	else
		m.data.error = s;
	fetch_send_callback(&m, g->f);
}

// ---- A page of our own, in the place of one that can't be had ------------------------------------------------------------------
// (it stands where the page would have been, so that going back, and trying again, are as they are for any other)
static void put(get_t *g, const char *s, size_t n)
{
	fetch_msg m = { .type = FETCH_DATA };
	m.data.header_or_data.buf = (const uint8_t *)s;
	m.data.header_or_data.len = n;
	if (n && !g->gone)
		fetch_send_callback(&m, g->f);
}
static void puts_(get_t *g, const char *s) { put(g, s, strlen(s)); }
static void put_text(get_t *g, const char *s)		// (as it is: none of it is taken for a tag)
{
	for (; *s && !g->gone; s++) {
		const size_t n = strcspn(s, "<>&\"'");
		put(g, s, n);
		s += n;
		if (!*s)
			break;
		puts_(g, *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : "&#39;");
	}
}

static void own_page(get_t *g, const char *title, const char *text)
{
	static const char *const head[] = { "Content-Type: text/html; charset=utf-8", "Cache-Control: no-store" };
	lwc_string *host = nsurl_get_component(g->url, NSURL_HOST);
	if (!fetch_for(g->f))
		front_own(g->url);
	if (!g->headed) {
		fetch_set_http_code(g->f, 200);
		for (int i = 0; i < 2 && !g->gone; i++) {
			fetch_msg m = { .type = FETCH_HEADER };
			m.data.header_or_data.buf = (const uint8_t *)head[i];
			m.data.header_or_data.len = strlen(head[i]);
			fetch_send_callback(&m, g->f);
		}
	}
	puts_(g, "<!DOCTYPE html><html lang=en><meta charset=utf-8><title>");
	put_text(g, title);
	puts_(g, "</title><style>");
	for (int i = 0; own_files[i].name; i++)
		if (!strcmp(own_files[i].name, "internal.css"))
			put(g, (const char *)own_files[i].b, own_files[i].n);
	puts_(g, "</style><h1>");
	put_text(g, title);
	puts_(g, "</h1><p>");
	put_text(g, text);
	puts_(g, "</p><p class=where>");
	if (host)
		put_text(g, lwc_string_data(host));
	puts_(g, "</p>");
	if (!g->body) {			// (what was posted isn't sent twice by a tap that doesn't say so)
		puts_(g, "<p><a class=button href=\"");
		put_text(g, nsurl_access(g->url));
		puts_(g, "\">Try again</a></p>");
	}
	if (host)
		lwc_string_unref(host);
}

static void failed(get_t *g, const web_got_t *w)
{
	static const char *const title[] = { [WEB_NO_NET] = "There is no connection", [WEB_NO_HOST] = "There is no such site", [WEB_NO_ANSWER] = "The site doesn't answer",
		[WEB_BAD_CERT] = "This may not be the site it says it is", [WEB_BLOCKED] = "This isn't opened", [WEB_TOO_BIG] = "That is too big",
		[WEB_BROKEN] = "The connection was lost" };
	const bool known = w->fault > 0 && w->fault < (int)(sizeof(title) / sizeof(title[0]));
	own_page(g, known ? title[w->fault] : "The page can't be opened", w->why ? w->why : "");
}

// The site says that there is no page, and has nothing more to say
static void refused(get_t *g)
{
	const int s = g->status;
	char t[160];
	snprintf(t, sizeof(t), "%s (%d)", s == 401 || s == 403 ? "The site doesn't let you see this page." : s == 404 || s == 410 ? "There is no page at this address any more, or there never was." :
		 s == 429 ? "The site says that it is asked too often. Wait a little." : s >= 500 ? "Something is wrong at the site itself. It may be better in a while." :
		 "The site can't do what it was asked.", s);
	own_page(g, s == 404 || s == 410 ? "There is no such page" : "The site has no page to show", t);
}

static char *value(const char *v)
{
	while (*v == ' ' || *v == '\t')
		v++;
	size_t n = strlen(v);
	while (n && (v[n - 1] == ' ' || v[n - 1] == '\t'))
		n--;
	char *s = malloc(n + 1);
	if (s) {
		memcpy(s, v, n);
		s[n] = 0;
	}
	return s;
}

// The header has come. True: that is all there is to it
static bool head(get_t *g, const web_got_t *w)
{
	nsurl *from = fetch_for(g->f);
	const bool own = !from || same_site(from, g->url);
	char line[32];
	fetch_msg m = { .type = FETCH_HEADER };
	g->status = w->status;
	g->html = true;
	fetch_set_http_code(g->f, w->status);
	snprintf(line, sizeof(line), "HTTP/1.1 %d \r\n", w->status);
	m.data.header_or_data.buf = (const uint8_t *)line;
	m.data.header_or_data.len = strlen(line);
	fetch_send_callback(&m, g->f);
	for (const char *h = w->head; h && *h && !g->gone; h += strlen(h) + 1) {
		const char *said = h;
		char as[80];
		if (!strncasecmp(h, "Location:", 9)) {
			free(g->to);
			g->to = value(h + 9);
		} else if (!strncasecmp(h, "Set-Cookie:", 11)) {
			place_t at;
			if (own && place(g->url, &at)) {
				cookies_take(h + 11, at.https, lwc_string_data(at.host), at.path ? lwc_string_data(at.path) : "/");
				place_end(&at);
			}
			continue;
		} else if (!strncasecmp(h, "Content-Type:", 13)) {
			char *t = value(h + 13);
			g->html = t && (!strncasecmp(t, "text/html", 9) || !*t);
			// a page that is only text, whatever it is for a program, is shown as text
			static const char *const texts[] = { "text/javascript", "application/javascript", "application/x-javascript", "application/json", "text/json",
				"text/css", "text/xml", "application/xml", "application/rss+xml", "application/atom+xml", "text/csv", "text/markdown", "text/x-" };
			for (size_t i = 0; !from && t && i < sizeof(texts) / sizeof(texts[0]); i++)
				if (!strncasecmp(t, texts[i], strlen(texts[i]))) {
					const char *more = strchr(t, ';');
					snprintf(as, sizeof(as), "Content-Type: text/plain%s", more && strlen(more) < 40 ? more : "; charset=utf-8");
					said = as;
				}
			free(t);
		} else if (!strncasecmp(h, "WWW-Authenticate:", 17)) {
			const char *r = strstr(h, "realm=\""), *e = r ? strchr(r + 7, '"') : NULL;
			free(g->realm);
			g->realm = e ? strndup(r + 7, (size_t)(e - r - 7)) : NULL;
		}
		m.data.header_or_data.buf = (const uint8_t *)said;
		m.data.header_or_data.len = strlen(said);
		fetch_send_callback(&m, g->f);
	}
	if (g->gone)
		return true;
	if (w->status == HTTP_RESPONSE_NOT_MODIFIED && !g->body) {
		tell(g, FETCH_NOTMODIFIED, NULL);
		return true;
	}
	if (w->status >= 300 && w->status < 400 && g->to) {
		tell(g, FETCH_REDIRECT, g->to);
		return true;
	}
	if (w->status == HTTP_RESPONSE_UNAUTHORIZED && w->status) {
		tell(g, FETCH_AUTH, g->realm ? g->realm : "");
		return true;
	}
	if (g->only_2xx && (w->status < 200 || w->status > 299)) {
		tell(g, FETCH_ERROR, messages_get("Not2xx"));
		return true;
	}
	return false;
}

static void one(get_t *g)
{
	size_t had = 0;
	while (!g->gone) {
		web_got_t w;
		memset(&w, 0, sizeof(w));
		// Is there memory for more of it? The first of a page is taken in whatever there is: once it is known to be a page, the one that
		// is shown can be let go of for it. Then the page is what has come of it
		const bool page = !fetch_for(g->f);
		if (g->came && front_full(page ? FULL_TEXT : FULL_PARTS)) {
			if (g->waits++ < 3) {
				front_want_room();
				return;
			}
			if (page)
				front_cut();
			tell(g, page ? FETCH_FINISHED : FETCH_ERROR, page ? NULL : "NoMemory");
			break;
		}
		g->waits = 0;
		const int k = g->id ? H->got(g->id, &w) : WEB_FAILED;
		if (k == WEB_WAIT)
			return;
		if (k == WEB_HEAD) {
			const bool done = head(g, &w);
			g->headed = true;
			if (done)
				break;
		} else if (k == WEB_BODY) {
			fetch_msg m = { .type = FETCH_DATA };
			m.data.header_or_data.buf = w.b;
			m.data.header_or_data.len = w.n;
			fetch_send_callback(&m, g->f);
			had += w.n;
			g->came = true;
			if (had >= 64u << 10)		// (the rest at the next turn)
				return;
		} else if (k == WEB_END) {
			if (page && !g->came && g->html && g->status >= 400)
				refused(g);
			if (!g->gone)
				tell(g, FETCH_FINISHED, NULL);
			break;
		} else if (page && (g->came || !g->headed || g->html)) {
			if (g->came)		// the rest of it is lost: what there is of it is shown
				front_cut();
			else
				failed(g, &w);
			if (!g->gone)
				tell(g, FETCH_FINISHED, NULL);
			break;
		} else {
			tell(g, FETCH_ERROR, w.why ? w.why : "FetchFailed");
			break;
		}
	}
	fetch_remove_from_queues(g->f);
	fetch_free(g->f);
}

static void n_poll(lwc_string *scheme)
{
	bool match = false;
	if (lwc_string_isequal(scheme, corestring_lwc_https, &match) != lwc_error_ok || !match)
		return;			// (both kinds are gone through together)
	static get_t *now[16];
	int n = 0;
	for (get_t *g = running; g && n < 16; g = g->next)
		now[n++] = g;
	for (int i = 0; i < n; i++) {
		get_t *g = running;		// (one may have ended another)
		while (g && g != now[i])
			g = g->next;
		if (g)
			one(g);
	}
}

static bool n_init(lwc_string *scheme) { (void)scheme; return true; }
static bool n_can(const struct nsurl *url) { return nsurl_has_component(url, NSURL_HOST); }
static void n_final(lwc_string *scheme) { (void)scheme; }

nserror net_register(void)
{
	static const struct fetcher_operation_table t = {
		.initialise = n_init, .acceptable = n_can, .setup = n_setup, .start = n_start, .abort = n_abort, .free = n_free, .poll = n_poll,
		.finalise = n_final,
	};
	nserror e = fetcher_add(lwc_string_ref(corestring_lwc_http), &t);
	return e == NSERROR_OK ? fetcher_add(lwc_string_ref(corestring_lwc_https), &t) : e;
}
