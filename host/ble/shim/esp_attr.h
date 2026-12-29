// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#pragma once
#include <assert.h>
#define IRAM_ATTR
#define DRAM_ATTR
#define EXT_RAM_BSS_ATTR
#define RTC_NOINIT_ATTR __attribute__((section("rtc_noinit")))		// (port.c keeps it)
#ifndef BIT
#define BIT(n) (1UL << (n))
#endif
