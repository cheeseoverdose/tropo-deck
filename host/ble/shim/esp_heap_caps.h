// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_SPIRAM 4
#define MALLOC_CAP_DMA 8
#define MALLOC_CAP_DEFAULT 16
#define MALLOC_CAP_32BIT 32
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_calloc(a, n, c) calloc(a, n)
#define heap_caps_realloc(p, n, c) realloc(p, n)
#define heap_caps_malloc_prefer(n, k, ...) malloc(n)
#define heap_caps_calloc_prefer(a, n, k, ...) calloc(a, n)
#define heap_caps_free free
