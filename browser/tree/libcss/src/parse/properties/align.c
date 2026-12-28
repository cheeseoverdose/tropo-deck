/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright (c) 2026 The Tropo Deck Authors
 * Instead of four files that properties.gen makes: with all the words that these properties have now,
 * "start", "end", "normal", "safe center" and "last baseline" among them.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

struct word {
	const char *name;
	uint16_t value;
};

static css_error parse_words(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result,
		enum css_properties_e prop, const struct word *words)
{
	const int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag;
	css_error error;
	bool first = true;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	flag = get_css_flag_value(c, token);
	if (flag != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag, prop);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}
	for (;;) {
		const char *s = lwc_string_data(token->idata);
		const size_t n = lwc_string_length(token->idata);
#define IS(w) (n == sizeof(w) - 1 && strncasecmp(s, w, sizeof(w) - 1) == 0)
		if (first && (IS("safe") || IS("unsafe") || IS("first") || IS("last"))) {
			/* (what comes after it is what counts) */
			first = false;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || token->type != CSS_TOKEN_IDENT)
				break;
			continue;
		}
#undef IS
		for (; words->name != NULL; words++) {
			if (strlen(words->name) == n && strncasecmp(s, words->name, n) == 0) {
				error = css__stylesheet_style_appendOPV(result, prop, 0, words->value);
				if (error != CSS_OK)
					*ctx = orig_ctx;
				return error;
			}
		}
		break;
	}
	*ctx = orig_ctx;
	return CSS_INVALID;
}

css_error css__parse_justify_content(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	static const struct word words[] = {
		{ "normal", JUSTIFY_CONTENT_FLEX_START }, { "start", JUSTIFY_CONTENT_FLEX_START }, { "left", JUSTIFY_CONTENT_FLEX_START },
		{ "flex-start", JUSTIFY_CONTENT_FLEX_START }, { "stretch", JUSTIFY_CONTENT_FLEX_START },
		{ "end", JUSTIFY_CONTENT_FLEX_END }, { "right", JUSTIFY_CONTENT_FLEX_END }, { "flex-end", JUSTIFY_CONTENT_FLEX_END },
		{ "center", JUSTIFY_CONTENT_CENTER }, { "space-between", JUSTIFY_CONTENT_SPACE_BETWEEN },
		{ "space-around", JUSTIFY_CONTENT_SPACE_AROUND }, { "space-evenly", JUSTIFY_CONTENT_SPACE_EVENLY }, { NULL, 0 }
	};
	return parse_words(c, vector, ctx, result, CSS_PROP_JUSTIFY_CONTENT, words);
}

css_error css__parse_align_content(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	static const struct word words[] = {
		{ "normal", ALIGN_CONTENT_STRETCH }, { "stretch", ALIGN_CONTENT_STRETCH }, { "start", ALIGN_CONTENT_FLEX_START },
		{ "flex-start", ALIGN_CONTENT_FLEX_START }, { "baseline", ALIGN_CONTENT_FLEX_START },
		{ "end", ALIGN_CONTENT_FLEX_END }, { "flex-end", ALIGN_CONTENT_FLEX_END }, { "center", ALIGN_CONTENT_CENTER },
		{ "space-between", ALIGN_CONTENT_SPACE_BETWEEN }, { "space-around", ALIGN_CONTENT_SPACE_AROUND },
		{ "space-evenly", ALIGN_CONTENT_SPACE_EVENLY }, { NULL, 0 }
	};
	return parse_words(c, vector, ctx, result, CSS_PROP_ALIGN_CONTENT, words);
}

css_error css__parse_align_items(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	static const struct word words[] = {
		{ "normal", ALIGN_ITEMS_STRETCH }, { "stretch", ALIGN_ITEMS_STRETCH }, { "start", ALIGN_ITEMS_FLEX_START },
		{ "self-start", ALIGN_ITEMS_FLEX_START }, { "flex-start", ALIGN_ITEMS_FLEX_START }, { "end", ALIGN_ITEMS_FLEX_END },
		{ "self-end", ALIGN_ITEMS_FLEX_END }, { "flex-end", ALIGN_ITEMS_FLEX_END }, { "center", ALIGN_ITEMS_CENTER },
		{ "baseline", ALIGN_ITEMS_BASELINE }, { NULL, 0 }
	};
	return parse_words(c, vector, ctx, result, CSS_PROP_ALIGN_ITEMS, words);
}

css_error css__parse_align_self(css_language *c, const parserutils_vector *vector, int32_t *ctx, css_style *result)
{
	static const struct word words[] = {
		{ "auto", ALIGN_SELF_AUTO }, { "normal", ALIGN_SELF_STRETCH }, { "stretch", ALIGN_SELF_STRETCH },
		{ "start", ALIGN_SELF_FLEX_START }, { "self-start", ALIGN_SELF_FLEX_START }, { "flex-start", ALIGN_SELF_FLEX_START },
		{ "end", ALIGN_SELF_FLEX_END }, { "self-end", ALIGN_SELF_FLEX_END }, { "flex-end", ALIGN_SELF_FLEX_END },
		{ "center", ALIGN_SELF_CENTER }, { "baseline", ALIGN_SELF_BASELINE }, { NULL, 0 }
	};
	return parse_words(c, vector, ctx, result, CSS_PROP_ALIGN_SELF, words);
}
