// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "httpc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#include "esp_heap_caps.h"
#define BIG(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#include <zlib.h>
#define BIG(n) malloc(n)
#endif

#define LINE_MOST 16384			// letters of one line of a header, and
#define HEAD_MOST 65536			// ... of all of it

// ---- An address ----------------------------------------------------------------------------------------------------
bool httpc_url(const char *s, httpc_url_t *u)
{
	memset(u, 0, sizeof(*u));
	if (!strncasecmp(s, "https://", 8)) {
		u->https = true;
		s += 8;
	} else if (!strncasecmp(s, "http://", 7)) {
		s += 7;
	} else {
		return false;
	}
	const char *e = s + strcspn(s, "/?#"), *at = NULL, *c = NULL;
	for (const char *p = s; p < e; p++)
		if (*p == '@')			// (a name and a password: not sent to anyone from here)
			at = p;
	if (at)
		s = at + 1;
	const char *h0 = s, *h1 = e;
	if (*s == '[') {			// version 6
		const char *r = memchr(s, ']', (size_t)(e - s));
		if (!r)
			return false;
		h0 = s + 1;
		h1 = r;
		c = r + 1 < e ? r + 1 : NULL;
		if (c && *c != ':')
			return false;
	} else {
		c = memchr(s, ':', (size_t)(e - s));
		if (c)
			h1 = c;
	}
	const size_t n = (size_t)(h1 - h0);
	if (!n || n >= sizeof(u->host))
		return false;
	for (size_t i = 0; i < n; i++) {
		const unsigned char k = (unsigned char)h0[i];
		if (k <= ' ' || k == 127 || k == '"' || k == '<' || k == '>' || k == '\\' || k == '%')
			return false;
		u->host[i] = (char)(k >= 'A' && k <= 'Z' ? k + 32 : k);
	}
	u->port = u->https ? 443 : 80;
	if (c && c + 1 < e) {
		uint32_t p = 0;
		for (const char *q = c + 1; q < e; q++) {
			if (*q < '0' || *q > '9' || p > 65535)
				return false;
			p = p * 10 + (uint32_t)(*q - '0');
		}
		if (!p || p > 65535)
			return false;
		u->port = (uint16_t)p;
	}
	u->path = *e == '#' ? "" : e;
	return true;
}

// ---- What is asked -------------------------------------------------------------------------------------------------
typedef struct {
	char *b;
	size_t n, room;
	bool full;
} buf_t;
static void put(buf_t *o, const char *s, size_t n)
{
	if (o->n + n + 1 > o->room && !o->full) {
		const size_t room = (o->n + n + 1) * 2;
		char *b = realloc(o->b, room);
		if (!b) {
			o->full = true;
			return;
		}
		o->b = b;
		o->room = room;
	}
	if (o->full)
		return;
	memcpy(o->b + o->n, s, n);
	o->n += n;
	o->b[o->n] = 0;
}
static void puts_(buf_t *o, const char *s) { put(o, s, strlen(s)); }

static bool says(const char *line, size_t n, const char *name)	// a header's line begins with that name
{
	const size_t k = strlen(name);
	return n > k && line[k] == ':' && !strncasecmp(line, name, k);
}

char *httpc_request(const httpc_url_t *u, const httpc_ask_t *a, size_t *n)
{
	static const char *const own[] = { "Host", "Connection", "User-Agent", "Accept-Encoding", "Content-Length", "Content-Type", "Transfer-Encoding",
					   "Upgrade", "Keep-Alive", "TE", "Trailer", "Expect", "Proxy-Authorization" };
	buf_t o = { 0 };
	char t[64];
	puts_(&o, a->post ? "POST " : "GET ");
	if (u->path[0] != '/')
		puts_(&o, "/");
	for (const char *p = u->path; *p && *p != '#'; p++) {	// (nothing in it can end the line)
		if ((unsigned char)*p > ' ' && *p != 127) {
			put(&o, p, 1);
		} else {
			snprintf(t, sizeof(t), "%%%02X", (unsigned)(unsigned char)*p);
			puts_(&o, t);
		}
	}
	puts_(&o, " HTTP/1.1\r\nHost: ");
	const bool six = strchr(u->host, ':') != NULL;
	puts_(&o, six ? "[" : "");
	puts_(&o, u->host);
	puts_(&o, six ? "]" : "");
	if (u->port != (u->https ? 443 : 80)) {
		snprintf(t, sizeof(t), ":%u", u->port);
		puts_(&o, t);
	}
	puts_(&o, "\r\nUser-Agent: ");
	puts_(&o, a->agent);
	puts_(&o, "\r\nAccept-Encoding: gzip, deflate\r\nConnection: keep-alive\r\n");
	bool accept = false, language = false;
	for (const char *l = a->head ? a->head : ""; *l;) {
		size_t k = strcspn(l, "\r\n");
		bool skip = !k || !memchr(l, ':', k);
		for (size_t i = 0; i < sizeof(own) / sizeof(own[0]) && !skip; i++)
			skip = says(l, k, own[i]);
		accept = accept || says(l, k, "Accept");
		language = language || says(l, k, "Accept-Language");
		if (!skip) {
			put(&o, l, k);
			puts_(&o, "\r\n");
		}
		l += k;
		l += strspn(l, "\r\n");
	}
	if (!accept)
		puts_(&o, "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/webp,*/*;q=0.8\r\n");
	if (!language)
		puts_(&o, "Accept-Language: en-NZ,en;q=0.9\r\n");
	if (a->post) {
		puts_(&o, "Content-Type: ");
		puts_(&o, a->type && a->type[0] ? a->type : "application/x-www-form-urlencoded");
		snprintf(t, sizeof(t), "\r\nContent-Length: %lu\r\n", (unsigned long)a->body_n);
		puts_(&o, t);
	}
	puts_(&o, "\r\n");
	if (o.full) {
		free(o.b);
		return NULL;
	}
	*n = o.n;
	return o.b;
}

// ---- Unpacking -----------------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static bool unz_begin(httpc_t *h)
{
	h->unz = BIG(sizeof(tinfl_decompressor));
	if (h->unz)
		tinfl_init((tinfl_decompressor *)h->unz);
	return h->unz != NULL;
}
static void unz_end(httpc_t *h)
{
	free(h->unz);
	h->unz = NULL;
}
// What there is of it, unpacked, into out from out_at on. -1: it is broken; 1: it has come to its end; 0: not yet
static int unz(httpc_t *h, const uint8_t **b, size_t *n, size_t *made)
{
	size_t in = *n, room = HC_OUT - h->out_at;
	const tinfl_status s = tinfl_decompress((tinfl_decompressor *)h->unz, *b, &in, h->out, h->out + h->out_at, &room,
						TINFL_FLAG_HAS_MORE_INPUT | (h->zlib ? TINFL_FLAG_PARSE_ZLIB_HEADER : 0));
	*b += in;
	*n -= in;
	*made = room;
	h->more_in = s == TINFL_STATUS_HAS_MORE_OUTPUT;
	return s < TINFL_STATUS_DONE ? -1 : s == TINFL_STATUS_DONE;
}
#else
static bool unz_begin(httpc_t *h)
{
	z_stream *z = calloc(1, sizeof(*z));
	h->unz = z;
	if (z && inflateInit2(z, h->zlib ? 15 : -15) != Z_OK) {
		free(z);
		h->unz = NULL;
	}
	return h->unz != NULL;
}
static void unz_end(httpc_t *h)
{
	if (h->unz)
		(void)inflateEnd((z_stream *)h->unz);
	free(h->unz);
	h->unz = NULL;
}
static int unz(httpc_t *h, const uint8_t **b, size_t *n, size_t *made)
{
	z_stream *z = h->unz;
	z->next_in = (Bytef *)(uintptr_t)*b;
	z->avail_in = (uInt)*n;
	z->next_out = h->out + h->out_at;
	z->avail_out = (uInt)(HC_OUT - h->out_at);
	const int r = inflate(z, Z_NO_FLUSH);
	*made = HC_OUT - h->out_at - z->avail_out;
	*b += *n - z->avail_in;
	*n = z->avail_in;
	h->more_in = !z->avail_out && r == Z_OK;
	return r == Z_STREAM_END ? 1 : r == Z_OK || r == Z_BUF_ERROR ? 0 : -1;
}
#endif

// ---- What comes back -----------------------------------------------------------------------------------------------
enum { A_STATUS, A_HEADER, A_BODY, A_SIZE, A_CHUNK, A_AFTER, A_TRAILER, A_END, A_BAD };
// Before what is packed gzip has a header of its own: ten bytes, and then what its flags say (RFC 1952)
enum { G_FIXED, G_EXTRA0, G_EXTRA1, G_EXTRA, G_NAME, G_COMMENT, G_CHECK, G_DATA };
enum { GF_CHECK = 2, GF_EXTRA = 4, GF_NAME = 8, GF_COMMENT = 16 };

void httpc_begin(httpc_t *h) { memset(h, 0, sizeof(*h)); }
void httpc_end(httpc_t *h)
{
	unz_end(h);
	free(h->line);
	free(h->head);
	free(h->out);
	memset(h, 0, sizeof(*h));
	h->at = A_END;
}

static int bad(httpc_t *h, const char *why)
{
	h->at = A_BAD;
	h->keep = false;
	h->why = why;
	return HC_BAD;
}

const char *httpc_header(const httpc_t *h, const char *name)
{
	for (const char *l = h->head; l && *l; l += strlen(l) + 1)
		if (says(l, strlen(l), name)) {
			l += strlen(name) + 1;
			while (*l == ' ' || *l == '\t')
				l++;
			return l;
		}
	return NULL;
}
static bool lists(const char *v, const char *word)	// "a, b;q=1, c" has it
{
	const size_t n = strlen(word);
	while (v && *v) {
		v += strspn(v, " \t,");
		if (!strncasecmp(v, word, n) && (!v[n] || strchr(" \t,;", v[n])))
			return true;
		v += strcspn(v, ",");
	}
	return false;
}

// A line, without what ends it. 0: there is more to come, 1: here it is, -1: too long
static int line(httpc_t *h, const uint8_t **b, size_t *n)
{
	while (*n) {
		const uint8_t *e = memchr(*b, '\n', *n);
		const size_t k = e ? (size_t)(e - *b) : *n;
		if (h->line_n + k > LINE_MOST)
			return -1;
		if (h->line_n + k + 1 > h->line_room) {
			const size_t room = (h->line_n + k + 1) * 2 + 64;
			char *l = realloc(h->line, room);
			if (!l)
				return -1;
			h->line = l;
			h->line_room = room;
		}
		memcpy(h->line + h->line_n, *b, k);
		h->line_n += k;
		*b += k + (e != NULL);
		*n -= k + (e != NULL);
		if (e) {
			while (h->line_n && (h->line[h->line_n - 1] == '\r' || h->line[h->line_n - 1] == ' ' || h->line[h->line_n - 1] == '\t'))
				h->line_n--;
			h->line[h->line_n] = 0;
			return 1;
		}
	}
	return 0;
}

static bool head_add(httpc_t *h, const char *s, size_t n)
{
	if (h->head_n + n + 2 > HEAD_MOST || ++h->lines > 300)
		return false;
	if (h->head_n + n + 2 > h->head_room) {
		const size_t room = (h->head_n + n + 2) * 2 + 512;
		char *b = realloc(h->head, room);
		if (!b)
			return false;
		h->head = b;
		h->head_room = room;
	}
	memcpy(h->head + h->head_n, s, n);
	h->head_n += n;
	h->head[h->head_n++] = 0;
	h->head[h->head_n] = 0;
	return true;
}
static void head_drop(httpc_t *h, const char *name)
{
	for (char *l = h->head; l && *l;) {
		const size_t n = strlen(l) + 1;
		if (says(l, n - 1, name)) {
			memmove(l, l + n, h->head_n - (size_t)(l + n - h->head) + 1);
			h->head_n -= n;
		} else {
			l += n;
		}
	}
}

// All of the header is here: what comes after it, and how it will end
static int headed(httpc_t *h)
{
	const char *v;
	if (h->status < 200) {		// "go on": the answer itself is still to come
		if (++h->early > 5 || h->status == 101)
			return bad(h, "The site speaks another language.");
		h->head_n = 0;
		h->lines = 0;
		h->at = A_STATUS;
		return HC_MORE;
	}
	h->keep = h->keep ? !lists(httpc_header(h, "Connection"), "close") : lists(httpc_header(h, "Connection"), "keep-alive");
	h->chunked = lists(httpc_header(h, "Transfer-Encoding"), "chunked");
	v = httpc_header(h, "Content-Length");
	if (h->chunked) {
		h->sized = false;
	} else if (v && *v >= '0' && *v <= '9') {
		char *e;
		h->left = strtoull(v, &e, 10);
		if (*e && *e != ',')
			return bad(h, "The site's answer makes no sense.");
		h->sized = true;
	} else if (v) {
		return bad(h, "The site's answer makes no sense.");
	} else {
		h->keep = false;	// it ends when the connection does
	}
	v = httpc_header(h, "Content-Encoding");
	if (lists(v, "gzip") || lists(v, "x-gzip")) {
		h->packed = true;
	} else if (lists(v, "deflate")) {
		h->packed = h->zlib = true;
		h->gz = G_DATA;
	} else if (v && *v && !lists(v, "identity")) {
		return bad(h, "The site's answer is packed in a way that isn't known here.");
	}
	if (h->packed)
		head_drop(h, "Content-Length");
	head_drop(h, "Content-Encoding");
	head_drop(h, "Transfer-Encoding");
	if (h->status == 204 || h->status == 304 || (h->sized && !h->left)) {
		h->packed = false;
		h->at = A_END;
	} else {
		h->at = h->chunked ? A_SIZE : A_BODY;
		h->out = h->packed ? BIG(HC_OUT) : NULL;
		if (h->packed && !h->out)
			return bad(h, "There is no memory for it.");
	}
	h->line_n = 0;
	return HC_HEAD;
}

// Past gzip's own header. False: it isn't one
static bool gzip_skip(httpc_t *h, const uint8_t **b, size_t *n)
{
	while (h->gz != G_DATA) {
		// (what its flags don't say isn't there)
		if ((h->gz == G_EXTRA0 && !(h->gz_flags & GF_EXTRA)) || (h->gz == G_NAME && !(h->gz_flags & GF_NAME)) ||
		    (h->gz == G_COMMENT && !(h->gz_flags & GF_COMMENT)) || (h->gz == G_CHECK && !(h->gz_flags & GF_CHECK))) {
			h->gz = h->gz == G_EXTRA0 ? G_NAME : h->gz + 1;
			h->gz_n = 0;
			continue;
		}
		if (!*n)
			return true;
		const uint8_t c = *(*b)++;
		--*n;
		switch (h->gz) {
		case G_FIXED:
			if ((h->gz_n == 0 && c != 0x1F) || (h->gz_n == 1 && c != 0x8B) || (h->gz_n == 2 && c != 8))
				return false;
			if (h->gz_n == 3)
				h->gz_flags = c;
			if (++h->gz_n == 10)
				h->gz = G_EXTRA0;
			break;
		case G_EXTRA0:
			h->gz_n = c;
			h->gz = G_EXTRA1;
			break;
		case G_EXTRA1:
			h->gz_n |= (uint16_t)(c << 8);
			h->gz = h->gz_n ? G_EXTRA : G_NAME;
			break;
		case G_EXTRA:
			if (!--h->gz_n)
				h->gz = G_NAME;
			break;
		case G_NAME:
		case G_COMMENT:
			if (!c)
				h->gz++;
			break;
		default:
			if (++h->gz_n == 2)
				h->gz = G_DATA;
			break;
		}
	}
	return true;
}

// Some of its body, k bytes at the most: what is to be handed on, or HC_MORE when nothing came of them
static int body(httpc_t *h, const uint8_t **b, size_t *n, size_t k)
{
	const uint8_t *p = *b, *const p0 = p;
	if (!h->packed || h->unpacked) {
		*b += k;
		*n -= k;
		h->b = p;
		h->n = h->packed ? 0 : k;		// (after the end of what is packed there is its length, and nothing to see)
		if (h->sized || h->chunked)
			h->left -= k;
		return h->n ? HC_BODY : HC_MORE;
	}
	size_t left = k, made = 0;
	if (!gzip_skip(h, &p, &left))
		return bad(h, "What came is spoilt.");
	if (h->gz == G_DATA && !h->unz && left) {
		if (h->zlib && (*p & 0x0F) != 8)
			h->zlib = false;		// (some say deflate and leave out what goes round it)
		if (!unz_begin(h))
			return bad(h, "There is no memory for it.");
	}
	if (h->unz && (left || h->more_in)) {
		const int r = unz(h, &p, &left, &made);
		if (r < 0)
			return bad(h, "What came is spoilt.");
		h->unpacked = r > 0;
	}
	const size_t took = (size_t)(p - p0);
	*b += took;
	*n -= took;
	if (h->sized || h->chunked)
		h->left -= took;
	h->b = h->out + h->out_at;
	h->n = made;
	h->out_at = (h->out_at + made) & (HC_OUT - 1);
	return made ? HC_BODY : HC_MORE;
}

int httpc_next(httpc_t *h, const uint8_t **b, size_t *n)
{
	for (;;) {
		int r;
		switch (h->at) {
		case A_STATUS:
			r = line(h, b, n);
			if (r < 0)
				return bad(h, "The site's answer makes no sense.");
			if (!r)
				return HC_MORE;
			if (!h->line_n)			// (an empty line before it does no harm)
				continue;
			// "HTTP/1.1 200 OK"
			if (strncmp(h->line, "HTTP/1.", 7) || h->line_n < 12 || h->line[8] != ' ' || h->line[9] < '1' || h->line[9] > '9' || h->line[10] < '0' ||
			    h->line[10] > '9' || h->line[11] < '0' || h->line[11] > '9')
				return bad(h, "What answers there isn't a web site.");
			h->status = (h->line[9] - '0') * 100 + (h->line[10] - '0') * 10 + h->line[11] - '0';
			h->keep = h->line[7] != '0';
			h->line_n = 0;
			h->at = A_HEADER;
			continue;
		case A_HEADER:
			r = line(h, b, n);
			if (r < 0)
				return bad(h, "The site's answer makes no sense.");
			if (!r)
				return HC_MORE;
			if (!h->line_n) {
				r = headed(h);
				if (r != HC_MORE)
					return r;
				continue;
			}
			if (h->line[0] != ' ' && h->line[0] != '\t' && memchr(h->line, ':', h->line_n) && strlen(h->line) == h->line_n && h->line[0] != ':')
				if (!head_add(h, h->line, h->line_n))
					return bad(h, "The site's answer is too long.");
			h->line_n = 0;
			continue;
		case A_SIZE:
			r = line(h, b, n);
			if (r < 0)
				return bad(h, "What came is spoilt.");
			if (!r)
				return HC_MORE;
			{
				char *e;
				h->left = strtoull(h->line, &e, 16);
				if (e == h->line || (*e && *e != ';' && *e != ' ') || h->line[0] == '-' || h->left >> 40)
					return bad(h, "What came is spoilt.");
			}
			h->line_n = 0;
			h->at = h->left ? A_CHUNK : A_TRAILER;
			continue;
		case A_AFTER:				// the end of the line after a piece
			r = line(h, b, n);
			if (r < 0 || (r && h->line_n))
				return bad(h, "What came is spoilt.");
			if (!r)
				return HC_MORE;
			h->line_n = 0;
			h->at = A_SIZE;
			continue;
		case A_TRAILER:
			r = line(h, b, n);
			if (r < 0)
				return bad(h, "What came is spoilt.");
			if (!r)
				return HC_MORE;
			r = h->line_n != 0;
			h->line_n = 0;
			if (!r)
				h->at = A_END;
			continue;
		case A_CHUNK:
		case A_BODY: {
			if (!*n && !h->more_in)
				return HC_MORE;
			const size_t k = (h->sized || h->chunked) && h->left < *n ? (size_t)h->left : *n;
			r = body(h, b, n, k);
			if (r == HC_BAD)
				return r;
			if ((h->sized || h->chunked) && !h->left && !h->more_in)
				h->at = h->chunked ? A_AFTER : A_END;
			if (r == HC_BODY)
				return r;
			continue;
		}
		case A_END:
			if (h->packed && !h->unpacked) {
				h->packed = false;
				return bad(h, "Not all of it came.");
			}
			return HC_END;
		default: return HC_BAD;
		}
	}
}

int httpc_closed(httpc_t *h)
{
	h->keep = false;
	if (h->at == A_END || (h->at == A_BODY && !h->sized && (!h->packed || h->unpacked))) {
		h->at = A_END;
		return HC_END;
	}
	return h->at == A_BAD ? HC_BAD : bad(h, h->at == A_STATUS ? "The site hung up without an answer." : "Not all of it came.");
}
