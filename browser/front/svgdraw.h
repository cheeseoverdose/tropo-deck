// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
// Drawings (SVG): what the page asks of them, and what their reader (dec/plutosvg) asks of the engine
#ifndef SVGDRAW_H
#define SVGDRAW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct svg_doc svg_doc_t;
svg_doc_t *svg_open(const char *s, size_t n);	// (s has to stay where it is until it is closed.) NULL: it can't be read
void svg_close(svg_doc_t *d);
void svg_size(const svg_doc_t *d, float *w, float *h);	// its own size, in the web's pixels
// Draws it w by h big at x, y, as much of it as is in the clip. scale: the screen's pixels to one of the web's
bool svg_draw(svg_doc_t *d, int x, int y, int w, int h, float scale);
// The same as pixels (red first, and how much there is of it last), for as much of it as cw by ch from x0, y0 on. To be freed
uint32_t *svg_pixels(svg_doc_t *d, int x, int y, int w, int h, float scale, int x0, int y0, int cw, int ch);

// ---- For its reader --------------------------------------------------------------------------------------------------
typedef struct { bool mono, bold, italic; } svg_face_t;
typedef struct {
	void (*move)(void *p, float x, float y);
	void (*line)(void *p, float x, float y);
	void (*curve)(void *p, float x1, float y1, float x, float y);
	void (*end)(void *p);
} svg_pen_t;
// A letter's outline at x, y (its baseline), wide and tall as given. How far it goes on, in parts of the size
float svg_letter(svg_face_t f, uint32_t c, const svg_pen_t *pen, void *p, float x, float y, float wide, float tall);
#endif
