// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#pragma once
#include "freertos/task.h"
void nimble_port_freertos_init(TaskFunction_t f);
void nimble_port_freertos_deinit(void);
