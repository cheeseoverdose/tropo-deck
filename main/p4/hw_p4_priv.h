// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the T-Display P4's hardware files share among themselves
#ifndef HW_P4_PRIV_H
#define HW_P4_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "p4.h"

// The I/O expander's pins (an XL9535 at 0x20): 0 to 7, and 10 to 17 as LilyGO numbers its second port
enum {
	XL_POWER_N = 0,			// the peripherals' 3.3 V: low is on, and it stays on (see hw_init)
	XL_ANTENNA = 1,			// the antenna switch: high the one inside, low the MMCX1 socket
	XL_LCD_RST_N = 2,
	XL_TOUCH_RST_N = 3,
	XL_TOUCH_INT = 4,
	XL_ETH_RST_N = 5,		// the Ethernet chip, held in reset: not used
	XL_AUDIO = 6,			// the speaker's amplifier and the microphone's supply
	XL_MOTION_INT = 7,
	XL_USB_PHY = 10,
	XL_GPS_WAKE = 11,		// high: the GPS runs
	XL_CLOCK_INT = 12,
	XL_C6_WAKE = 13,
	XL_C6_EN = 14,
	XL_SD_N = 15,			// the card's supply: low is on
	XL_RADIO_RST_N = 16,
	XL_RADIO_DIO1 = 17,
};
bool xl_set(int pin, bool high);

extern i2c_master_bus_handle_t p4_i2c1, p4_i2c2;	// GPIO 7 and 8; GPIO 20 and 21
i2c_master_dev_handle_t p4_i2c_add(i2c_master_bus_handle_t bus, uint8_t addr, uint32_t hz);	// NULL: it doesn't answer
bool p4_reg_write(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v);
bool p4_reg_read(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n);
typedef struct { uint8_t reg, val; } p4_regval_t;
bool p4_regs(i2c_master_dev_handle_t d, const p4_regval_t *t, int n);

void p4_power_init(void);		// once the settings can be read
// The card's slot (hw_p4_sd.c). p4_sd_off: its lines low while its supply is off, as soon as the expander answers;
// p4_sd_init: the card started and looked at, and its drive given to the file system
void p4_sd_off(void);
void p4_sd_stop(void);		// before the whole radio is switched off
void p4_sd_init(void);
// The SDMMC host has the card's slot and the C6's: only one task at a time turns either on or off (hw_p4_c6.c)
void p4_sdmmc_lock(void);
void p4_sdmmc_unlock(void);

// Each says whether its part answered
bool p4_lcd_init(void);
void *p4_lcd_calloc(size_t n, size_t size, uint32_t caps);	// asked by the screen's driver for its frames' memory
void p4_lcd_free(void *p);
bool p4_touch_init(void);
bool p4_audio_init(void);
void p4_audio_stop(void);		// likewise
bool p4_motion_init(void);
void p4_touch_poll(void);		// from the input task
void p4_touch_sleep(bool on);		// ... held in reset, or started again
bool p4_touch_held(void);		// a finger was on the glass the last time
bool p4_touch_asleep(void);
// LilyGO's keyboard board (hw_p4_kb.c): looked for, before the radio starts; from the input task, every few milliseconds
void p4_kb_init(void);
void p4_kb_poll(void);
bool p4_kb_quick(void);			// it is to be looked at more often than that
bool p4_kb_on_header(void);		// it is on, or has just been pushed on: what is on the header is its own
void p4_kb_report(char *t, size_t n, bool *ok);
// A clock on one of the sockets beside the header, whose pins are the keyboard's (hw_p4_kb.c): from the input task too
void p4_fine_poll(void);
void p4_fine_report(char *t, size_t n, bool *ok);
bool p4_cam_init(void);			// finds the camera's supply, and turns it off
void p4_cam_report(char *t, size_t n, bool *ok);
const char *p4_motion_name(void);
uint16_t p4_lcd_id(void);

#endif
