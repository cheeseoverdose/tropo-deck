/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * Private interfaces for the about scheme fetcher.
 */

#ifndef NETSURF_CONTENT_FETCHERS_ABOUT_PRIVATE_H
#define NETSURF_CONTENT_FETCHERS_ABOUT_PRIVATE_H

struct fetch_about_context;
struct fetch_multipart_data;

/**
 * set http response code on about response
 */
bool fetch_about_set_http_code(struct fetch_about_context *ctx, long code);

/**
 * Send a header on the about response
 *
 * \param ctx The about fetch context
 * \param fmt The format specifier of the header
 * \return true if the fetch has been aborted else false
 */
bool fetch_about_send_header(struct fetch_about_context *ctx, const char *fmt, ...);

/**
 * send data on the about response
 */
nserror fetch_about_senddata(struct fetch_about_context *ctx, const uint8_t *data, size_t data_len);

/**
 * send formatted data on the about response
 */
nserror fetch_about_ssenddataf(struct fetch_about_context *ctx, const char *fmt, ...);

/**
 * complete the about fetch response
 */
bool fetch_about_send_finished(struct fetch_about_context *ctx);

/**
 * Generate a 500 server error respnse
 *
 * \param ctx The fetcher context.
 * \return true if handled false if aborted.
 */
bool fetch_about_srverror(struct fetch_about_context *ctx);

/**
 * get the fetch url
 */
struct nsurl *fetch_about_get_url(struct fetch_about_context *ctx);

/**
 * get multipart fetch data
 */
const struct fetch_multipart_data *fetch_about_get_multipart(struct fetch_about_context *ctx);


/**
 * A text of someone else's as it is to be put into a page: none of it is taken for a tag (added for Tropo: a site chooses what it
 * calls itself when it asks for a password)
 *
 * \return the text, good for as long as the fetch is
 */
const char *fetch_about_plain(struct fetch_about_context *ctx, const char *text);

/**
 * cause a 302 redirect to target
 */
bool fetch_about_redirect(struct fetch_about_context *ctx, const char *target);

#endif
