/* Changed for the web browser of Tropo P4 by the Tropo Deck Authors, December 2026: browser/README.md says how */
/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Written for Tropo in 2026, instead of overflow.c and two files that properties.gen makes: overflow has one value or two now, across
 * and down, and there are "clip" and "overlay" among them.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool overflow_word(const css_token *token, uint16_t *value)
{
	static const struct { const char *name; uint16_t value; } words[] = {
		{ "visible", OVERFLOW_VISIBLE }, { "hidden", OVERFLOW_HIDDEN }, { "scroll", OVERFLOW_SCROLL }, { "auto", OVERFLOW_AUTO },
		{ "clip", OVERFLOW_HIDDEN }, { "overlay", OVERFLOW_AUTO }, { "-moz-hidden-unscrollable", OVERFLOW_HIDDEN },
	};

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return false;
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		if (strlen(words[i].name) == lwc_string_length(token->idata) &&
		    strncasecmp(lwc_string_data(token->idata), words[i].name, lwc_string_length(token->idata)) == 0) {
			*value = words[i].value;
			return true;
		}
	}
	return false;
}

static css_error overflow_one(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result, enum css_properties_e prop)
{
	const int32_t orig_ctx = *ctx;
	const css_token *token = parserutils_vector_iterate(vector, ctx);
	enum flag_value flag;
	css_error error = CSS_INVALID;
	uint16_t value;

	if (token != NULL && token->type == CSS_TOKEN_IDENT) {
		flag = get_css_flag_value(c, token);
		if (flag != FLAG_VALUE__NONE)
			error = css_stylesheet_style_flag_value(result, flag, prop);
		else if (overflow_word(token, &value))
			error = css__stylesheet_style_appendOPV(result, prop, 0, value);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

css_error css__parse_overflow_x(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	return overflow_one(c, vector, ctx, result, CSS_PROP_OVERFLOW_X);
}

css_error css__parse_overflow_y(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	return overflow_one(c, vector, ctx, result, CSS_PROP_OVERFLOW_Y);
}

css_error css__parse_overflow(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	const int32_t orig_ctx = *ctx;
	const css_token *token = parserutils_vector_iterate(vector, ctx);
	enum flag_value flag;
	css_error error;
	uint16_t across, down;

	if (token == NULL || token->type != CSS_TOKEN_IDENT) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	flag = get_css_flag_value(c, token);
	if (flag != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag, CSS_PROP_OVERFLOW_X);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result, flag, CSS_PROP_OVERFLOW_Y);
	} else if (overflow_word(token, &across)) {
		down = across;
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (overflow_word(token, &down))
			parserutils_vector_iterate(vector, ctx);
		error = css__stylesheet_style_appendOPV(result, CSS_PROP_OVERFLOW_X, 0, across);
		if (error == CSS_OK)
			error = css__stylesheet_style_appendOPV(result, CSS_PROP_OVERFLOW_Y, 0, down);
	} else {
		error = CSS_INVALID;
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
