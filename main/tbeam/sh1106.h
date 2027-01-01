// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Beams' screen: a 128 x 64 SH1106 OLED on I2C (132 columns of RAM, the panel's 128 from column 2). The T3-S3's is an
// SSD1306 (KD_RELAY), which has just the 128. The board's file says which bus it is on and at which address; the rest of
// hw_oled_* (hw.h) is here
#ifndef TB_SH1106_H
#define TB_SH1106_H
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
bool sh1106_start(i2c_master_bus_handle_t bus, uint8_t addr);	// false: none there, and hw_oled_* does nothing
#endif
