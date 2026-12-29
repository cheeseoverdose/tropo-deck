// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#pragma once
#include "freertos/FreeRTOS.h"
typedef struct sbuf *StreamBufferHandle_t;
StreamBufferHandle_t xStreamBufferCreate(size_t n, size_t trigger);
size_t xStreamBufferSend(StreamBufferHandle_t s, const void *p, size_t n, TickType_t t);
size_t xStreamBufferReceive(StreamBufferHandle_t s, void *p, size_t n, TickType_t t);
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t s);
