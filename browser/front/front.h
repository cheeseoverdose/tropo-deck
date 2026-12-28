// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
// What the P4's side of NetSurf shares
#ifndef FRONT_H
#define FRONT_H

#include "webapi.h"
#include "room.h"
#include <libnsfb.h>
#include "utils/errors.h"
#include "netsurf/types.h"

struct redraw_context;
struct plot_font_style;
extern const web_host_t *H;
extern web_setup_t W;

// framebuffer.c: what is drawn into now
nsfb_t *framebuffer_current_surface(void);
nsfb_t *framebuffer_set_surface(nsfb_t *s);
extern const struct plotter_table fb_plotters;
bool framebuffer_bitmap_get_opaque(void *bitmap);
extern struct gui_bitmap_table *framebuffer_bitmap_table;

bool text_start(const void *pack, size_t n);
struct gui_layout_table *text_layout(void);
nserror text_plot(const struct redraw_context *ctx, const struct plot_font_style *s, int x, int y, const char *t, size_t n);

nserror net_register(void);		// net.c: http and https, by the P4
bool net_busy(void);

extern bool front_found;		// (front.c)

bool ads_from(const char *host);	// ads.c: one of those who show advertisements, or see who goes where
void pics_let_go(void);			// pics.c: all that are unpacked, till they are drawn again

nserror front_schedule(int t, void (*cb)(void *p), void *p);
bool front_run(uint32_t *wait);		// what is due. True: something was

// So many of the web's pixels, in the screen's
static inline int web_dots(int w) { const int n = (int)((long long)w * W.scale / 100); return n > 0 ? n : w > 0 ? 1 : 0; }

#endif
