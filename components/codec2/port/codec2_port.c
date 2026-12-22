// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Codec2's memory, as its embedded build asks for it (src/debug_alloc.h with __EMBEDDED__): the codec's states are a
// few tens of kilobytes each, so on the radio they go to the PSRAM where there is some, and to the ordinary heap on
// a computer.
#include <stddef.h>
#include <stdlib.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

void *codec2_malloc(size_t size)
{
#ifdef ESP_PLATFORM
	return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT);
#else
	return malloc(size);
#endif
}

void *codec2_calloc(size_t nmemb, size_t size)
{
#ifdef ESP_PLATFORM
	return heap_caps_calloc_prefer(nmemb, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT);
#else
	return calloc(nmemb, size);
#endif
}

void codec2_free(void *ptr)
{
	free(ptr);
}
