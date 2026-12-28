// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Words from phones, computers and other radios (UTF-8) as these radios' screens can draw them: a byte a letter. The T-Deck's
// have the accents of western Europe, the T-Beam's plain letters only; what neither has is put as near as they come
#ifndef LETTERS_H
#define LETTERS_H

#include <stddef.h>

// At most max - 1 letters of utf8 into out, new lines kept. Returns how many
size_t text_show(char *out, size_t max, const char *utf8);

#endif
