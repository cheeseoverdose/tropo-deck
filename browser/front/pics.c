// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// Pictures: JPEG, PNG and WebP, by libjpeg-turbo, libpng and libwebp. A photo from a site is often many times what the screen
// has room for, and would take all of the memory there is: here one is unpacked when it is drawn, straight to the size it is
// drawn at, a row at a time. What was drawn last is kept while there is room. NetSurf's own way of keeping them
// (image_cache.c), which holds each at its full size, is only here in name, for its GIF pictures.
#include "front.h"
#include "utils/errors.h"
#include "utils/utils.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "netsurf/plotters.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "content/llcache.h"
#include "desktop/gui_internal.h"
#include "image/image.h"
#include "image/image_cache.h"
#include "image/gif.h"
#include "image/svg.h"
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jpeglib.h>
#include <png.h>
#include <webp/decode.h>

enum { P_JPEG, P_PNG, P_WEBP };
#define MOST_SIDE	20000		// a side longer than this, and
#define MOST_ALL	60000000	// ... more pixels than this aren't tried
#define MOST_WHOLE	(3u << 20)	// what one may take that can only be unpacked whole (a PNG that comes in passes)

typedef struct pic {
	struct content c;
	struct pic *older, *newer;	// of those that are unpacked
	struct bitmap *b;
	int w, h;			// its own size
	int bw, bh;			// what it is unpacked to
	uint8_t kind;
	bool clear, bad;		// something shows through it; it can't be unpacked
} pic_t;
static pic_t *oldest, *newest;
static size_t held;
static size_t hold = 4u << 20;

static void let_go(pic_t *p)
{
	if (!p->b)
		return;
	if (p->older)
		p->older->newer = p->newer;
	else
		oldest = p->newer;
	if (p->newer)
		p->newer->older = p->older;
	else
		newest = p->older;
	held -= (size_t)p->bw * (size_t)p->bh * 4;
	guit->bitmap->destroy(p->b);
	p->b = NULL;
	p->older = p->newer = NULL;
}
void pics_let_go(void)
{
	while (oldest)
		let_go(oldest);
}
static void take_in(pic_t *p)
{
	p->older = newest;
	p->newer = NULL;
	if (newest)
		newest->newer = p;
	else
		oldest = p;
	newest = p;
	held += (size_t)p->bw * (size_t)p->bh * 4;
}

// ---- Rows as they come, made into a smaller picture: each pixel of it the mean of all that it stands for ----------------------
typedef struct {
	uint8_t *out;			// red, green, blue and how solid, in a bitmap
	size_t line;
	int sw, sh, w, h, ch;		// from, to; bytes to a pixel: 3 or 4
	int y;				// the row that is being added up
	uint32_t left;			// how much of it is still to come, of sh (each row that comes is worth h)
	uint32_t *sum;			// w * 4
	bool same;			// nothing to be made smaller
} shrink_t;

static bool sh_begin(shrink_t *s, struct bitmap *b, int sw, int sh, int w, int h, int ch)
{
	*s = (shrink_t){ .out = guit->bitmap->get_buffer(b), .line = guit->bitmap->get_rowstride(b), .sw = sw, .sh = sh, .w = w, .h = h, .ch = ch,
			 .left = (uint32_t)sh, .same = sw == w && sh == h };
	if (!s->same)
		s->sum = calloc((size_t)w * 4, sizeof(uint32_t));
	return s->out && (s->same || s->sum);
}

// A share of the row in p (of sh parts) is added to the sums. Across: each pixel that comes is worth w, one of the row takes sw
static void sh_add(shrink_t *s, const uint8_t *p, uint32_t share)
{
	const int ch = s->ch;
	const uint32_t w = (uint32_t)s->w, sw = (uint32_t)s->sw;
	const uint32_t k = (share << 10) / (uint32_t)s->sh * 1u;	// (in 1024ths of a whole row, so that nothing runs over)
	uint32_t *o = s->sum, room = sw;
	uint32_t r = 0, g = 0, b = 0, a = 0;
	for (uint32_t x = 0; x < sw; x++, p += ch) {
		const uint32_t al = ch == 4 ? p[3] : 255;
		uint32_t m = w;
		const uint32_t pr = ch == 4 ? p[0] * al / 255 : p[0], pg = ch == 4 ? p[1] * al / 255 : p[1], pb = ch == 4 ? p[2] * al / 255 : p[2];
		while (m >= room) {		// it fills this one
			r += pr * room;
			g += pg * room;
			b += pb * room;
			a += al * room;
			o[0] += (r / sw * k) + ((r % sw) * k) / sw;
			o[1] += (g / sw * k) + ((g % sw) * k) / sw;
			o[2] += (b / sw * k) + ((b % sw) * k) / sw;
			o[3] += (a / sw * k) + ((a % sw) * k) / sw;
			o += 4;
			r = g = b = a = 0;
			m -= room;
			room = sw;
			if (o == s->sum + s->w * 4)
				return;
		}
		r += pr * m;
		g += pg * m;
		b += pb * m;
		a += al * m;
		room -= m;
	}
}

static void sh_row(shrink_t *s, const uint8_t *p)
{
	if (s->y >= s->h)
		return;
	if (s->same) {
		uint8_t *o = s->out + s->line * (size_t)s->y++;
		if (s->ch == 4) {
			memcpy(o, p, (size_t)s->w * 4);
		} else {
			for (int x = 0; x < s->w; x++, o += 4, p += 3) {
				o[0] = p[0];
				o[1] = p[1];
				o[2] = p[2];
				o[3] = 255;
			}
		}
		return;
	}
	uint32_t worth = (uint32_t)s->h;
	while (worth && s->y < s->h) {
		const uint32_t take = worth < s->left ? worth : s->left;
		sh_add(s, p, take);
		worth -= take;
		s->left -= take;
		if (s->left)
			break;
		uint8_t *o = s->out + s->line * (size_t)s->y++;
		for (int x = 0; x < s->w; x++, o += 4) {
			uint32_t *q = s->sum + x * 4;
			const uint32_t a = (q[3] + 512) >> 10;
			if (a >= 254) {
				o[0] = (uint8_t)((q[0] + 512) >> 10 > 255 ? 255 : (q[0] + 512) >> 10);
				o[1] = (uint8_t)((q[1] + 512) >> 10 > 255 ? 255 : (q[1] + 512) >> 10);
				o[2] = (uint8_t)((q[2] + 512) >> 10 > 255 ? 255 : (q[2] + 512) >> 10);
				o[3] = 255;
			} else if (a) {
				for (int i = 0; i < 3; i++) {
					const uint32_t v = q[i] / 1024 * 255 / a;
					o[i] = (uint8_t)(v > 255 ? 255 : v);
				}
				o[3] = (uint8_t)a;
			} else {
				memset(o, 0, 4);
			}
			memset(q, 0, 16);
		}
		s->left = (uint32_t)s->sh;
	}
}
static void sh_end(shrink_t *s)
{
	for (; s->y < s->h && s->y > 0; s->y++)		// (one that was cut short: its last row down to the foot)
		memcpy(s->out + s->line * (size_t)s->y, s->out + s->line * (size_t)(s->y - 1), (size_t)s->w * 4);
	free(s->sum);
	s->sum = NULL;
}

// ---- JPEG ------------------------------------------------------------------------------------------------------------------
typedef struct {
	struct jpeg_error_mgr e;
	jmp_buf out;
} j_err_t;
static void j_exit(j_common_ptr c) { longjmp(((j_err_t *)c->err)->out, 1); }
static void j_quiet(j_common_ptr c, int l) { (void)c; (void)l; }
static void j_say(j_common_ptr c) { (void)c; }

static bool jpeg_head(const uint8_t *d, size_t n, int *w, int *h)
{
	struct jpeg_decompress_struct c;
	j_err_t e;
	c.err = jpeg_std_error(&e.e);
	e.e.error_exit = j_exit;
	e.e.emit_message = j_quiet;
	e.e.output_message = j_say;
	if (setjmp(e.out)) {
		jpeg_destroy_decompress(&c);
		return false;
	}
	jpeg_create_decompress(&c);
	jpeg_mem_src(&c, d, (unsigned long)n);
	(void)jpeg_read_header(&c, TRUE);
	*w = (int)c.image_width;
	*h = (int)c.image_height;
	jpeg_destroy_decompress(&c);
	return true;
}

static bool jpeg_open(const uint8_t *d, size_t n, struct bitmap *b, int w, int h)
{
	struct jpeg_decompress_struct c;
	j_err_t e;
	shrink_t *volatile s = calloc(1, sizeof(*s));
	uint8_t *volatile row = NULL;
	volatile bool begun = false;
	if (!s)
		return false;
	c.err = jpeg_std_error(&e.e);
	e.e.error_exit = j_exit;
	e.e.emit_message = j_quiet;
	e.e.output_message = j_say;
	if (setjmp(e.out)) {
		jpeg_destroy_decompress(&c);
		const bool some = begun && s->y > 0;	// (most of one is better than none of it)
		sh_end(s);
		free(s);
		free(row);
		return some;
	}
	jpeg_create_decompress(&c);
	jpeg_mem_src(&c, d, (unsigned long)n);
	(void)jpeg_read_header(&c, TRUE);
	int k = 8;			// eighths: the smallest that isn't smaller than what is wanted
	while (k > 1 && (int)(c.image_width * (unsigned)(k - 1) / 8) >= w && (int)(c.image_height * (unsigned)(k - 1) / 8) >= h)
		k--;
	c.scale_num = (unsigned)k;
	c.scale_denom = 8;
	c.dct_method = JDCT_ISLOW;
	c.do_fancy_upsampling = k == 8;
	const bool four = c.jpeg_color_space == JCS_CMYK || c.jpeg_color_space == JCS_YCCK;
	c.out_color_space = four ? JCS_CMYK : JCS_RGB;
	(void)jpeg_start_decompress(&c);
	const int sw = (int)c.output_width, sh = (int)c.output_height;
	row = malloc((size_t)sw * 4);
	if (!row || !sh_begin(s, b, sw, sh, w, h, 3))
		longjmp(e.out, 1);
	begun = true;
	while (c.output_scanline < c.output_height) {
		JSAMPROW r = row;
		(void)jpeg_read_scanlines(&c, &r, 1);
		if (four)		// (Adobe's: they are turned round)
			for (int x = 0; x < sw; x++) {
				const int kk = row[x * 4 + 3], c0 = row[x * 4] * kk / 255, c1 = row[x * 4 + 1] * kk / 255, c2 = row[x * 4 + 2] * kk / 255;
				row[x * 3] = (uint8_t)c0;
				row[x * 3 + 1] = (uint8_t)c1;
				row[x * 3 + 2] = (uint8_t)c2;
			}
		sh_row(s, row);
	}
	jpeg_abort_decompress(&c);
	jpeg_destroy_decompress(&c);
	sh_end(s);
	free(s);
	free(row);
	return true;
}

// ---- PNG -------------------------------------------------------------------------------------------------------------------
typedef struct { const uint8_t *p; size_t n; } p_src_t;
static void p_read(png_structp png, png_bytep b, size_t n)
{
	p_src_t *s = png_get_io_ptr(png);
	if (n > s->n)
		png_error(png, "short");
	memcpy(b, s->p, n);
	s->p += n;
	s->n -= n;
}
static void p_err(png_structp png, png_const_charp m) { (void)m; png_longjmp(png, 1); }
static void p_warn(png_structp png, png_const_charp m) { (void)png; (void)m; }

static bool png_open(const uint8_t *d, size_t n, struct bitmap *b, int w, int h)
{
	p_src_t src = { d, n };
	shrink_t *volatile s = calloc(1, sizeof(*s));
	uint8_t *volatile row = NULL;
	uint8_t **volatile rows = NULL;
	png_infop volatile info = NULL;
	png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, p_err, p_warn);
	volatile bool begun = false;
	if (!png || !s) {
		free(s);
		if (png)
			png_destroy_read_struct(&png, NULL, NULL);
		return false;
	}
	if (setjmp(png_jmpbuf(png))) {
		png_infop i = info;
		png_destroy_read_struct(&png, &i, NULL);
		const bool some = begun && s->y > 0;
		sh_end(s);
		free(s);
		free(row);
		free(rows);
		return some;
	}
	info = png_create_info_struct(png);
	if (!info)
		png_longjmp(png, 1);
	png_set_user_limits(png, MOST_SIDE, MOST_SIDE);
	png_set_chunk_malloc_max(png, 1u << 20);
	png_set_read_fn(png, &src, p_read);
	png_read_info(png, info);
	png_set_expand(png);
	png_set_scale_16(png);
	png_set_gray_to_rgb(png);
	const int passes = png_set_interlace_handling(png);
	png_read_update_info(png, info);
	const int sw = (int)png_get_image_width(png, info), sh = (int)png_get_image_height(png, info), ch = png_get_channels(png, info);
	const size_t line = png_get_rowbytes(png, info);
	if ((ch != 3 && ch != 4) || line != (size_t)sw * (size_t)ch || !sh_begin(s, b, sw, sh, w, h, ch))
		png_longjmp(png, 1);
	if (passes > 1) {
		if (line * (size_t)sh > MOST_WHOLE)
			png_longjmp(png, 1);
		row = calloc((size_t)sh, line);
		rows = malloc((size_t)sh * sizeof(*rows));
		if (!row || !rows)
			png_longjmp(png, 1);
		for (int y = 0; y < sh; y++)
			rows[y] = row + line * (size_t)y;
		png_read_image(png, (uint8_t **)rows);
		begun = true;
		for (int y = 0; y < sh; y++)
			sh_row(s, rows[y]);
	} else {
		row = malloc(line);
		if (!row)
			png_longjmp(png, 1);
		begun = true;
		for (int y = 0; y < sh; y++) {
			png_read_row(png, row, NULL);
			sh_row(s, row);
		}
	}
	png_infop i = info;
	png_destroy_read_struct(&png, &i, NULL);
	sh_end(s);
	free(s);
	free(row);
	free(rows);
	return true;
}

static bool png_head(const uint8_t *d, size_t n, int *w, int *h, bool *clear)
{
	if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16))
		return false;
	*w = (int)(((uint32_t)d[16] & 0x7F) << 24 | (uint32_t)d[17] << 16 | (uint32_t)d[18] << 8 | d[19]);
	*h = (int)(((uint32_t)d[20] & 0x7F) << 24 | (uint32_t)d[21] << 16 | (uint32_t)d[22] << 8 | d[23]);
	*clear = d[25] & 4;
	for (size_t i = 33; !*clear && i + 12 <= n; ) {		// (a color of its table, or one of all, that isn't solid)
		const uint32_t len = (uint32_t)d[i] << 24 | (uint32_t)d[i + 1] << 16 | (uint32_t)d[i + 2] << 8 | d[i + 3];
		if (!memcmp(d + i + 4, "IDAT", 4))
			break;
		if (!memcmp(d + i + 4, "tRNS", 4))
			*clear = true;
		if (len > n - i - 12)
			break;
		i += 12 + len;
	}
	return true;
}

// ---- WebP ------------------------------------------------------------------------------------------------------------------
static bool webp_open(const uint8_t *d, size_t n, struct bitmap *b, int w, int h, int fw, int fh)
{
	WebPDecoderConfig c;
	if (!WebPInitDecoderConfig(&c))
		return false;
	c.options.use_scaling = w != fw || h != fh;
	c.options.scaled_width = w;
	c.options.scaled_height = h;
	c.output.colorspace = MODE_RGBA;
	c.output.is_external_memory = 1;
	c.output.u.RGBA.rgba = guit->bitmap->get_buffer(b);
	c.output.u.RGBA.stride = (int)guit->bitmap->get_rowstride(b);
	c.output.u.RGBA.size = (size_t)c.output.u.RGBA.stride * (size_t)h;
	const VP8StatusCode k = WebPDecode(d, n, &c);
	WebPFreeDecBuffer(&c.output);
	return k == VP8_STATUS_OK || k == VP8_STATUS_NOT_ENOUGH_DATA;
}

// ---- One of any kind ---------------------------------------------------------------------------------------------------------
static bool unpack(pic_t *p, int w, int h)
{
	const int fw = p->w, fh = p->h;
	if (p->bad || fw <= 0 || fh <= 0)
		return false;
	w = w < 1 ? 1 : w;
	h = h < 1 ? 1 : h;
	// It is made bigger here too, up to twice its size, where that doesn't take too much: the drawing would only repeat its pixels
	if (w > fw * 2 || h > fh * 2 || (size_t)w * (size_t)h * 4 > hold / 2) {
		w = w > fw ? fw : w;
		h = h > fh ? fh : h;
	}
	while ((size_t)w * (size_t)h * 4 > hold) {
		w = w > 1 ? w * 3 / 4 : 1;
		h = h > 1 ? h * 3 / 4 : 1;
	}
	if (p->b && p->bw == w && p->bh == h) {
		if (newest != p) {			// (used now: the last to go)
			struct bitmap *b = p->b;
			if (p->older)
				p->older->newer = p->newer;
			else
				oldest = p->newer;
			p->newer->older = p->older;
			held -= (size_t)w * (size_t)h * 4;
			p->b = b;
			take_in(p);
		}
		return true;
	}
	let_go(p);
	const size_t need = (size_t)w * (size_t)h * 4;
	while (oldest && held + need > hold)
		let_go(oldest);
	size_t n;
	const uint8_t *d = content__get_source_data(&p->c, &n);
	struct bitmap *b = guit->bitmap->create(w, h, p->clear ? BITMAP_CLEAR : BITMAP_OPAQUE);
	while (!b && oldest) {
		let_go(oldest);
		b = guit->bitmap->create(w, h, p->clear ? BITMAP_CLEAR : BITMAP_OPAQUE);
	}
	if (!b || !d || !guit->bitmap->get_buffer(b))
		goto no;
	const bool ok = p->kind == P_JPEG ? jpeg_open(d, n, b, w, h) : p->kind == P_PNG ? png_open(d, n, b, w, h) : webp_open(d, n, b, w, h, fw, fh);
	if (!ok) {
		p->bad = !oldest;		// (it may have been for want of room)
		goto no;
	}
	p->b = b;
	p->bw = w;
	p->bh = h;
	take_in(p);
	return true;
no:
	if (b)
		guit->bitmap->destroy(b);
	return false;
}

static nserror p_create(const content_handler *handler, lwc_string *mime, const struct http_parameter *params, llcache_handle *llcache,
			const char *charset, bool quirks, struct content **c)
{
	pic_t *p = calloc(1, sizeof(*p));
	if (!p)
		return NSERROR_NOMEM;
	const nserror e = content__init(&p->c, handler, mime, params, llcache, charset, quirks);
	if (e != NSERROR_OK) {
		free(p);
		return e;
	}
	*c = &p->c;
	return NSERROR_OK;
}

static bool p_convert(struct content *c)
{
	pic_t *p = (pic_t *)c;
	size_t n;
	const uint8_t *d = content__get_source_data(c, &n);
	int w = 0, h = 0;
	bool ok = false;
	// (what it is, by what is in it: sites often say one kind and send another)
	if (d && n > 3 && d[0] == 0xFF && d[1] == 0xD8) {
		p->kind = P_JPEG;
		ok = jpeg_head(d, n, &w, &h);
	} else if (d && n > 16 && !memcmp(d, "\x89PNG", 4)) {
		p->kind = P_PNG;
		ok = png_head(d, n, &w, &h, &p->clear);
	} else if (d && n > 16 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) {
		WebPBitstreamFeatures f;
		p->kind = P_WEBP;
		ok = WebPGetFeatures(d, n, &f) == VP8_STATUS_OK && !f.has_animation;
		w = f.width;
		h = f.height;
		p->clear = f.has_alpha;
	}
	if (!ok || w <= 0 || h <= 0 || w > MOST_SIDE || h > MOST_SIDE || (int64_t)w * h > MOST_ALL) {
		union content_msg_data m = { .errordata = { .errorcode = NSERROR_INVALID } };
		content_broadcast(c, CONTENT_MSG_ERROR, &m);
		return false;
	}
	p->w = w;
	p->h = h;
	c->width = web_dots(w);		// (its own size is in the web's pixels)
	c->height = web_dots(h);
	c->size += sizeof(*p);
	content_set_ready(c);
	content_set_done(c);
	return true;
}

static void p_destroy(struct content *c) { let_go((pic_t *)c); }

static bool p_redraw(struct content *c, struct content_redraw_data *data, const struct rect *clip, const struct redraw_context *ctx)
{
	pic_t *p = (pic_t *)c;
	if (data->width <= 0 || data->height <= 0)
		return true;
	if (!data->repeat_x && !data->repeat_y && (data->x >= clip->x1 || data->y >= clip->y1 || data->x + data->width <= clip->x0 ||
						   data->y + data->height <= clip->y0))
		return true;
	if (!unpack(p, data->width, data->height))
		return true;		// (the page goes on without it)
	return image_bitmap_plot(p->b, data, clip, ctx);
}

static nserror p_clone(const struct content *old, struct content **new_c)
{
	pic_t *p = calloc(1, sizeof(*p));
	if (!p)
		return NSERROR_NOMEM;
	const nserror e = content__clone(old, &p->c);
	if (e != NSERROR_OK) {
		content_destroy(&p->c);
		return e;
	}
	if ((old->status == CONTENT_STATUS_READY || old->status == CONTENT_STATUS_DONE) && !p_convert(&p->c)) {
		content_destroy(&p->c);
		return NSERROR_CLONE_FAILED;
	}
	*new_c = &p->c;
	return NSERROR_OK;
}

static void *p_internal(const struct content *c, void *context)
{
	(void)context;
	pic_t *p = (pic_t *)c;
	return p->b || unpack(p, c->width, c->height) ? p->b : NULL;
}
static content_type p_type(void) { return CONTENT_IMAGE; }
static bool p_opaque(struct content *c) { return !((pic_t *)c)->clear; }

static const content_handler p_handler = {
	.create = p_create, .data_complete = p_convert, .destroy = p_destroy, .redraw = p_redraw, .clone = p_clone, .get_internal = p_internal,
	.type = p_type, .is_opaque = p_opaque, .no_share = false,
};
static const char *p_types[] = { "image/jpeg", "image/jpg", "image/pjpeg", "image/png", "image/x-png", "image/webp" };
static CONTENT_FACTORY_REGISTER_TYPES(pics, p_types, p_handler);

// ---- In place of NetSurf's image.c and image_cache.c ---------------------------------------------------------------------------
nserror image_init(void)
{
	nserror e = pics_init();
#ifdef WITH_GIF
	if (e == NSERROR_OK)
		e = nsgif_init();
#endif
#ifdef WITH_NS_SVG
	if (e == NSERROR_OK)
		e = svg_init();
#endif
	return e;
}

nserror image_cache_init(const struct image_cache_parameters *p) { (void)p; return NSERROR_OK; }
nserror image_cache_fini(void) { while (oldest) let_go(oldest); return NSERROR_OK; }
int image_cache_snsummaryf(char *s, size_t n, const char *f) { (void)f; return snprintf(s, n, "%u", (unsigned)held); }
int image_cache_snentryf(char *s, size_t n, unsigned int i, const char *f) { (void)s; (void)n; (void)i; (void)f; return -1; }

static colour pixel(const uint8_t *p) { return (colour)(p[0] | p[1] << 8 | p[2] << 16) | (colour)(255 - p[3]) << 24; }

bool image_bitmap_plot(struct bitmap *b, struct content_redraw_data *data, const struct rect *clip, const struct redraw_context *ctx)
{
	if (guit->bitmap->get_width(b) == 1 && guit->bitmap->get_height(b) == 1) {	// one pixel, to fill something with or to keep a place
		const uint8_t *p = guit->bitmap->get_buffer(b);
		plot_style_t s = { .fill_type = PLOT_OP_TYPE_SOLID, .stroke_type = PLOT_OP_TYPE_NONE, .fill_colour = pixel(p) };
		struct rect a = *clip;
		if (guit->bitmap->get_opaque(b))
			s.fill_colour &= 0xFFFFFF;
		else if (!p[3])
			return true;
		if (!data->repeat_x) {
			a.x0 = data->x;
			a.x1 = data->x + data->width;
		}
		if (!data->repeat_y) {
			a.y0 = data->y;
			a.y1 = data->y + data->height;
		}
		return ctx->plot->rectangle(ctx, &s, &a) == NSERROR_OK;
	}
	return ctx->plot->bitmap(ctx, b, data->x, data->y, data->width, data->height, data->background_colour,
				 (data->repeat_x ? BITMAPF_REPEAT_X : 0) | (data->repeat_y ? BITMAPF_REPEAT_Y : 0)) == NSERROR_OK;
}
