// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Photos as WebP (webp.h)
#include "webp.h"
#include "webp/decode.h"
#include "webp/encode.h"
#include <stdlib.h>
#include <string.h>

static uint32_t g24(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
static uint32_t g32(const uint8_t *p) { return g24(p) | (uint32_t)p[3] << 24; }
static uint8_t *p32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> 8 * i);
	return p + 4;
}

bool webp_head(const uint8_t *b, size_t n, int *w, int *h)
{
	if (n < WEBP_HEAD || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WEBPVP8", 7))
		return false;
	*w = *h = 0;
	if (b[15] == ' ' && b[23] == 0x9D && b[24] == 1 && b[25] == 0x2A) {	// 14 bits each after its start code
		*w = (int)(g24(b + 26) & 0x3FFF);
		*h = (int)(g24(b + 26) >> 16 | (uint32_t)b[29] << 8) & 0x3FFF;
	} else if (b[15] == 'L' && b[20] == 0x2F) {	// without loss: each less one
		*w = (int)(g32(b + 21) & 0x3FFF) + 1;
		*h = (int)(g32(b + 21) >> 14 & 0x3FFF) + 1;
	} else if (b[15] == 'X') {			// with more beside the picture: 24 bits, each less one
		*w = (int)g24(b + 24) + 1;
		*h = (int)g24(b + 27) + 1;
	}
	return *w > 0 && *h > 0 && *w <= PIC_SIDE_MAX && *h <= PIC_SIDE_MAX;
}

bool webp_exif(pic_read_t read, void *ctx, uint32_t *at, uint32_t *n)
{
	uint8_t b[8];
	uint32_t p = 12;
	if (read(ctx, p, b, 8) != 8 || memcmp(b, "VP8X", 4))
		return false;
	for (int i = 0; i < 40 && read(ctx, p, b, 8) == 8; i++) {	// a piece at a time
		const uint32_t len = g32(b + 4);
		if (len > (8u << 20))
			return false;
		if (!memcmp(b, "EXIF", 4)) {
			uint8_t e[6];
			*at = p + 8;
			*n = len;
			if (len > 6 && read(ctx, p + 8, e, 6) == 6 && !memcmp(e, "Exif\0\0", 6)) {	// (some write it with that before it)
				*at += 6;
				*n -= 6;
			}
			return *n > 8;
		}
		p += 8 + len + (len & 1);
	}
	return false;
}

bool webp_draw(const uint8_t *b, size_t n, const pic_to_t *to, int nto)
{
	WebPDecoderConfig c;
	pic_scale_t *s[PIC_TO_MAX] = { NULL };
	if (nto < 1 || nto > PIC_TO_MAX || !WebPInitDecoderConfig(&c) || WebPGetFeatures(b, n, &c.input) != VP8_STATUS_OK || c.input.has_animation ||
	    c.input.width > PIC_SIDE_MAX || c.input.height > PIC_SIDE_MAX)
		return false;
	int w = 1, h = 1;			// no bigger than the biggest that is wanted: a large one is never here whole
	for (int k = 0; k < nto; k++) {
		const int tw = to[k].turn & 1 ? to[k].h : to[k].w, th = to[k].turn & 1 ? to[k].w : to[k].h;
		w = tw > w ? tw : w;
		h = th > h ? th : h;
	}
	w = w < c.input.width ? w : c.input.width;
	h = h < c.input.height ? h : c.input.height;
	uint8_t *rgb = malloc((size_t)w * (size_t)h * 3);
	bool ok = rgb != NULL;
	for (int k = 0; k < nto && ok; k++)
		ok = (s[k] = pic_scale_new(w, h, &to[k])) != NULL;
	c.options.use_scaling = w != c.input.width || h != c.input.height;
	c.options.scaled_width = w;
	c.options.scaled_height = h;
	c.output.colorspace = MODE_RGB;
	c.output.is_external_memory = 1;
	c.output.u.RGBA.rgba = rgb;
	c.output.u.RGBA.stride = w * 3;
	c.output.u.RGBA.size = (size_t)w * (size_t)h * 3;
	ok = ok && WebPDecode(b, n, &c) == VP8_STATUS_OK;
	for (int y = 0; y < h && ok; y++)
		for (int k = 0; k < nto; k++)
			pic_scale_row(s[k], rgb + (size_t)y * (size_t)w * 3);
	WebPFreeDecBuffer(&c.output);
	for (int k = 0; k < nto; k++)
		pic_scale_free(s[k]);
	free(rgb);
	return ok;
}

uint8_t *webp_pack(const uint8_t *rgb, int w, int h, int quality, bool hard, const uint8_t *exif, size_t nexif, size_t *n)
{
	WebPConfig c;
	WebPPicture p;
	WebPMemoryWriter out;
	uint8_t *got = NULL;
	*n = 0;
	if (!WebPConfigInit(&c) || !WebPPictureInit(&p))
		return NULL;
	c.quality = (float)quality;
	c.method = hard ? 6 : 4;
	p.width = w;
	p.height = h;
	WebPMemoryWriterInit(&out);
	p.writer = WebPMemoryWrite;
	p.custom_ptr = &out;
	if (WebPPictureImportRGB(&p, rgb, w * 3) && WebPEncode(&c, &p) && out.size > 20) {
		if (exif && nexif) {		// a file with more in it than the picture: its size said first, the EXIF after it
			const size_t pic = out.size - 12, odd = nexif & 1;
			got = malloc(30 + pic + 8 + nexif + odd);
			if (got) {
				uint8_t *q = got;
				memcpy(q, "RIFF", 4);
				q = p32(q + 4, (uint32_t)(22 + pic + 8 + nexif + odd));
				memcpy(q, "WEBPVP8X", 8);
				q = p32(p32(q + 8, 10), 8);	// (8: it has EXIF)
				q = p32(q, (uint32_t)(w - 1) | (uint32_t)(h - 1) << 24);
				*q++ = (uint8_t)((h - 1) >> 8);
				*q++ = (uint8_t)((h - 1) >> 16);
				memcpy(q, out.mem + 12, pic);
				memcpy(q + pic, "EXIF", 4);
				q = p32(q + pic + 4, (uint32_t)nexif);
				memcpy(q, exif, nexif);
				if (odd)
					q[nexif] = 0;
				*n = (size_t)(q - got) + nexif + odd;
			}
		} else {
			got = malloc(out.size);
			if (got) {
				memcpy(got, out.mem, out.size);
				*n = out.size;
			}
		}
	}
	WebPPictureFree(&p);
	WebPMemoryWriterClear(&out);
	return got;
}
