// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 The Tropo Deck Authors
//
// What of NetSurf and of the decoders isn't in this browser, where the rest of them asks for it: NetSurf's own lists of pages,
// its pages about itself, its saving of pages, and JPEG pictures of more than 8 bits
#include "front.h"
#include "utils/nsurl.h"
#include "netsurf/content.h"
#include "netsurf/cookie_db.h"
#include "javascript/js.h"
#include "content/fetchers/about/private.h"
#include "content/fetch.h"
#include "desktop/gui_table.h"
#include "utils/file.h"
#include <libcss/libcss.h>
#include <nsutils/time.h>
#include <stdio.h>
#include <string.h>
#include <jpeglib.h>
#include <jerror.h>

struct cookie_data;
struct bitmap;
struct settings;
struct printer;
bool cookie_manager_add(const struct cookie_data *d) { return true; }
void cookie_manager_remove(const struct cookie_data *d) {}
nserror global_history_add(nsurl *u) { return NSERROR_OK; }
void hotlist_update_url(nsurl *u) {}
nserror page_info_init(void) { return NSERROR_OK; }
nserror page_info_fini(void) { return NSERROR_OK; }
nserror search_web_finalise(void) { return NSERROR_OK; }
nserror save_pdf(const char *p) { return NSERROR_NOT_IMPLEMENTED; }
nserror nscss_dump_computed_style(FILE *f, const css_computed_style *s) { return NSERROR_OK; }

#define NOT(name) bool fetch_about_##name##_handler(struct fetch_about_context *c) \
{ \
	return fetch_about_srverror(c); \
}
NOT(websearch) NOT(testament) NOT(query_privacy) NOT(nscolours) NOT(imagecache) NOT(config) NOT(choices) NOT(chart) NOT(certificate)

#ifndef WITH_QUICKJS
bool js_exec_module(struct jsthread *t, const uint8_t *src, size_t n, const char *name) { return false; }
void js_set_importmap(jsthread *thread, const uint8_t *txt, size_t txtlen, const char *base) {}
#endif

// (NetSurf's files: there are none)
static nserror f_mkpath(char **str, size_t *size, size_t nelm, va_list ap) { return NSERROR_NOT_IMPLEMENTED; }
static nserror f_basename(const char *p, char **str, size_t *size) { return NSERROR_NOT_IMPLEMENTED; }
static nserror f_to_url(const char *p, struct nsurl **u) { return NSERROR_NOT_IMPLEMENTED; }
static nserror f_to_path(struct nsurl *u, char **p) { return NSERROR_NOT_IMPLEMENTED; }
static nserror f_mkdirs(const char *n) { return NSERROR_NOT_IMPLEMENTED; }
static struct gui_file_table files = { .mkpath = f_mkpath, .basename = f_basename, .nsurl_to_path = f_to_path, .path_to_nsurl = f_to_url, .mkdir_all = f_mkdirs };
struct gui_file_table *default_file_table = &files;

static void no(j_decompress_ptr c) { ERREXIT1(c, JERR_BAD_PRECISION, c->data_precision); }
#define N1(f) void f(j_decompress_ptr c) { no(c); }
#define N2(f) void f(j_decompress_ptr c, boolean b) { no(c); }
N1(jinit_lossless_decompressor) N1(jinit_lhuff_decoder) N2(jinit_d_diff_controller)
N1(j16init_upsampler) N1(j16init_lossless_decompressor) N2(j16init_d_post_controller) N2(j16init_d_main_controller) N2(j16init_d_diff_controller)
N1(j16init_color_deconverter)
N1(j12init_upsampler) N1(j12init_merged_upsampler) N1(j12init_lossless_decompressor) N1(j12init_inverse_dct) N2(j12init_d_post_controller)
N2(j12init_d_main_controller) N2(j12init_d_diff_controller) N2(j12init_d_coef_controller) N1(j12init_color_deconverter)
N1(j12init_2pass_quantizer) N1(j12init_1pass_quantizer)
