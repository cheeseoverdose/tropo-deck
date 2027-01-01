// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Kerchunk Deck Authors
// Copyright (c) 2026 The Tropo Deck Authors
//
// The SX1262 and the radio task. The driver is written from Semtech's SX1261/2 datasheet (command set, the TX clamp
// and IQ notes in its errata section); register numbers were checked against RadioLib (MIT). All the boards' modules
// have a TCXO on DIO3 and switch to transmit on DIO2:
//   T-Deck: CS 9, BUSY 13, RESET 17, DIO1 45, on the bus it shares with the display and the microSD.
//   T-Beam 1W: CS 15, BUSY 38, RESET 3, DIO1 1, on the bus it shares with the microSD. DIO2 switches in its 1 W
//   amplifier, which LilyGO says needs more than 800 us to settle (the ramp here is 1.7 ms) and is damaged if driven
//   before the switch is over; the board's GPIO 21 runs its LNA, on only to receive (hw_rf_mode). LilyGO's own
//   firmware drives it with the SX1262 at 22 dBm, the most this driver sets, for its 32 dBm out.
//   T-Beam Supreme: CS 10, BUSY 4, RESET 5, DIO1 1, on a bus of its own. The chip by itself: 22 dBm at most.
//   T-Display P4: CS 24, BUSY 6, alone on its bus. RESET and DIO1 are on the board's I/O expander, across a slow I2C
//   bus, so there the chip is asked for its events over SPI instead of waiting for the pin (event_wait).
//
// The task is the link's PHY (docs/air-link.md): it listens on the calling level, hands each header to tl_link,
// switches to the level a header announces for its blocks, and sends what tl_link_poll gives it after listening
// first. Nothing stays keyed past the owner's limit (APP_AIR_MAX_MS, 2 min 30 s): each burst is under 10 s and a
// guard stops any transmission that reaches it.
#include "app.h"
#include "cw.h"
#include "hw_bus.h"
#if KD_TDP4
#include "p4/sstv.h"
#endif
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"

static const char *TAG = "radio";
#if KD_SUPREME
#define PIN_CS 10
#define PIN_BUSY 4
#define PIN_RST 5
#define PIN_DIO1 1
#define PA_RAMP 0x04	// 200 us
#elif KD_TBEAM1W
#define PIN_CS 15
#define PIN_BUSY 38
#define PIN_RST 3
#define PIN_DIO1 1
#define PA_RAMP 0x06	// 1700 us: the amplifier settles before the drive is up
#elif KD_TDP4
#define PIN_CS 24
#define PIN_BUSY 6
#define PA_RAMP 0x04	// 200 us
#define RADIO_STACK 8192	// a file that comes is written to the card from here, through a bigger driver than the others'
#else
#define PIN_CS 9
#define PIN_BUSY 13
#define PIN_RST 17
#define PIN_DIO1 45
#define PA_RAMP 0x04	// 200 us
#endif

#ifndef RADIO_STACK
#define RADIO_STACK 6144
#endif
#if KD_TDP4
#define BUSY(on) hw_busy(on)	// its processor may slow down while it waits
#else
#define BUSY(on) ((void)0)
#endif

radio_state_t R;
tl_link_t LINK;
static spi_device_handle_t sx;
static TaskHandle_t task;
static uint8_t cur_type = 0xFF;	// packet type set now

// ---- SPI ----------------------------------------------------------------------------------------------------------
static bool wait_busy(uint32_t ms)
{
	uint32_t t0 = hw_ms();
	while (gpio_get_level(PIN_BUSY)) {
		if (hw_ms() - t0 > ms)
			return false;
		ets_delay_us(20);
	}
	return true;
}

static bool xfer(const uint8_t *tx, uint8_t *rx, int n)
{
	if (!wait_busy(50))
		return false;
	spi_transaction_t t = { .length = (size_t)n * 8, .tx_buffer = tx, .rx_buffer = rx };
	return spi_device_polling_transmit(sx, &t) == ESP_OK;
}

static bool cmd(uint8_t op, const uint8_t *p, int n)
{
	uint8_t b[264];
	b[0] = op;
	if (n)
		memcpy(b + 1, p, (size_t)n);
	return xfer(b, NULL, n + 1);
}

static bool cmd_read(uint8_t op, uint8_t *out, int n)
{
	uint8_t tx[16] = { op }, rx[16];
	if (!xfer(tx, rx, n + 2)) {
		memset(out, 0, (size_t)n);	// the chip didn't answer: nothing, not whatever was in the buffer
		return false;
	}
	memcpy(out, rx + 2, (size_t)n);
	return true;
}

static void reg_write(uint16_t a, const uint8_t *d, int n)
{
	uint8_t b[16] = { (uint8_t)(a >> 8), (uint8_t)a };
	memcpy(b + 2, d, (size_t)n);
	cmd(0x0D, b, n + 2);
}

static uint8_t reg_read(uint16_t a)
{
	uint8_t tx[5] = { 0x1D, (uint8_t)(a >> 8), (uint8_t)a, 0, 0 }, rx[5] = { 0 };
	xfer(tx, rx, 5);
	return rx[4];
}

static void buf_write(const uint8_t *d, int n)
{
	uint8_t b[260] = { 0x0E, 0x00 };
	memcpy(b + 2, d, (size_t)n);
	xfer(b, NULL, n + 2);
}

static void buf_read(uint8_t off, uint8_t *d, int n)
{
	static uint8_t tx[260], rx[260];
	memset(tx, 0, sizeof(tx));
	tx[0] = 0x1E;
	tx[1] = off;
	xfer(tx, rx, n + 3);
	memcpy(d, rx + 3, (size_t)n);
}

static uint16_t irq_get(void)
{
	uint8_t b[2] = { 0, 0 };
	cmd_read(0x12, b, 2);
	return (uint16_t)((b[0] << 8) | b[1]);
}

static void irq_clear(void)
{
	static const uint8_t all[2] = { 0x43, 0xFF };
	cmd(0x02, all, 2);
}

static void standby(void)
{
	static const uint8_t xosc[1] = { 0x01 };
	cmd(0x80, xosc, 1);
}

// ---- Waiting for the chip: sent, received, timed out, a bad CRC or header ------------------------------------------
#if KD_TDP4
#define IRQ_DIO1 0x0263	// what sx_init puts on DIO1
#define IRQ_COMING 0x0014	// a preamble, or a LoRa header, has been heard
// Asking takes the processor out of its rest, so it isn't done more often than it has to be. What it must not be late for
// is the end of a header, for the blocks follow TL_GAP_US behind it. But the chip says when a preamble comes in. From
// then on it is asked every millisecond; until then (poll_ms) it is enough to look a few times in the time a header
// takes. Should it ever hand over a packet that it hadn't announced so, this isn't relied on any more
static uint32_t poll_ms = 1, coming_ms;	// (when it announced one; 0: it hasn't)
static bool unannounced;
static void poll_set(void)			// it has just begun to listen on the calling level
{
	coming_ms = 0;
	const tl_level_t *l = &tl_levels[S.calling];
	uint32_t us = l->mod == TL_MOD_LORA ? tl_hdr_airtime_us(S.calling) / 2u :
		TL_HDR_LEN * (l->mod == TL_MOD_MANCH ? 16u : 8u) * 1000000u / l->rate, p = us / 4000u;
	poll_ms = unannounced || p < 1 ? 1 : p > 10 ? 10 : p;
}

static bool event_wait(uint32_t ms)
{
	uint32_t t0 = hw_ms();
	for (;;) {
		uint16_t irq = irq_get();
		uint32_t now = hw_ms();
		if (irq & IRQ_DIO1) {
			if ((irq & 0x0002) && !(irq & IRQ_COMING) && !unannounced) {
				ESP_LOGW(TAG, "a packet it didn't announce (%04x)", irq);
				unannounced = true;
				poll_set();
			}
			coming_ms = 0;
			return true;
		}
		bool coming = irq & IRQ_COMING;
		if (!coming) {
			coming_ms = 0;
		} else if (!coming_ms) {
			coming_ms = now ? now : 1;
		} else if (now - coming_ms > tl_hdr_airtime_us(S.calling) / 1000u + 500u) {	// nothing came of it: noise
			static const uint8_t bits[2] = { 0x00, IRQ_COMING };
			cmd(0x02, bits, 2);
			coming_ms = 0;
		}
		uint32_t gone = now - t0, step = coming ? 1 : poll_ms;
		if (gone >= ms)
			return false;
		vTaskDelay(pdMS_TO_TICKS(step < ms - gone ? step : ms - gone));
	}
}
static void event_clear(void) {}

// The end of a packet that takes air_us, looked for closely round when it is due: one being sent, so the next follows
// at once, or one coming in, so it is read out before the next, some 0.6 ms behind it, is written over it. from: when
// it started, or the one before it ended
static bool packet_wait(int64_t from, uint32_t air_us, uint32_t ms)
{
	int64_t t0 = esp_timer_get_time(), now = t0, close = from + (int64_t)air_us - 2500;
	if (close - now > 1500)
		vTaskDelay(pdMS_TO_TICKS((uint32_t)((close - now) / 1000)));
	while ((now = esp_timer_get_time()) - t0 < (int64_t)ms * 1000) {
		if (irq_get() & IRQ_DIO1)
			return true;
		if (now < close + 7500)
			ets_delay_us(60);
		else
			vTaskDelay(1);
	}
	return false;
}
#else
static void IRAM_ATTR dio1_isr(void *arg)
{
	(void)arg;
	BaseType_t hp = pdFALSE;
	if (task)
		vTaskNotifyGiveFromISR(task, &hp);
	portYIELD_FROM_ISR(hp);
}
static bool event_wait(uint32_t ms) { return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms)) != 0; }
static void event_clear(void) { ulTaskNotifyTake(pdTRUE, 0); }
static bool packet_wait(int64_t from, uint32_t air_us, uint32_t ms) { (void)from; (void)air_us; return event_wait(ms); }
#endif

// ---- Setup --------------------------------------------------------------------------------------------------------
// DIO1: TX done, RX done, timeout, CRC error, header error. Kept in the status as well, without the pin: a preamble
// detected and a valid LoRa header, which say a packet is arriving (lora_arriving)
static const uint8_t irq_usual[8] = { 0x02, 0x77, 0x02, 0x63, 0, 0, 0, 0 };

#if KD_TDP4
// ---- Off, and off the antenna ---------------------------------------------------------------------------------------
// With the radio off its receiver needn't be on the antenna, and is better off it: a transmitter close by on the same
// band (a 5 W handheld on its programming cable, an arm's length away) can put more into the receiver than the +10 dBm
// it is made to stand. The radio module's own switch between sending and receiving follows DIO2, which the chip raises
// while it sends, and rests on receiving. So DIO2 is raised with nothing sent: it is made an interrupt line, and given
// an interrupt that isn't cleared (a receive that times out at once). The antenna then leads to the transmitter's
// output, which is made for power. hw_rf_mode(HW_RF_OFF) turns the antenna switch after it to the port not in use
// as well. All of it holds only while the radio has power, and how the module is wired inside is taken from how such
// modules are made, not from a drawing of this one: where it is otherwise, this changes nothing
static volatile bool parked;		// held off whatever the setting says (the DM-32UV's app)
static volatile bool guarded;
static volatile uint8_t sleeps;		// 1: it is to, for good; 2: it does
void radio_park(bool on) { parked = on; }
void radio_sleep(void)			// before the whole radio is switched off: the chip too, and nothing wakes it from here
{
	if (!sleeps)
		sleeps = 1;
	parked = true;
}
bool radio_asleep(void) { return sleeps == 2; }
bool radio_parked(void) { return parked; }
bool radio_guarded(void) { return guarded; }
#define RADIO_ON() (S.radio_on && !parked)

// The chip's own word for what it is doing: 2 standby on its RC oscillator, 3 on its crystal, 4 synthesizer, 5 receiving,
// 6 sending
static int chip_mode(void)
{
	uint8_t tx[2] = { 0xC0, 0 }, rx[2] = { 0, 0 };
	xfer(tx, rx, 2);
	return rx[1] >> 4 & 7;
}

static void guard(bool on)
{
	static const uint8_t rc[1] = { 0x00 }, line[1] = { 0x00 }, sw[1] = { 0x01 };
	if (!on) {
		irq_clear();
		cmd(0x08, irq_usual, 8);
		cmd(0x9D, sw, 1);	// DIO2 the chip's own again: up while it sends
		guarded = false;
		return;
	}
	cmd(0x80, rc, 1);		// standby, its oscillator off as well
	cmd(0x9D, line, 1);
	irq_clear();
	static const uint8_t only[8] = { 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00 };	// the timeout alone, on DIO2 alone
	cmd(0x08, only, 8);
	bool up = false;
	for (int i = 0; i < 2 && !up; i++) {
		static const uint8_t brief[3] = { 0x00, 0x00, 0x01 };	// a receive of 15.6 us
		cmd(0x82, brief, 3);
		hw_delay_ms(15);	// (its oscillator takes 5 ms to start)
		up = (irq_get() & 0x0200) != 0;
	}
	cmd(0x80, rc, 1);		// where the timeout left it, unless the receive never began
	guarded = up && chip_mode() == 2;
}

// While it is off: the chip is in standby, nothing else, and DIO2 is still held up. Once a second. A chip found in any
// other mode is put back in standby, and one found sending, which nothing here can ask of it while it is off, has its
// switch let go as well; one that lost the held interrupt (a reset of its own) is given it again
static void guard_check(void)
{
	static const uint8_t rc[1] = { 0x00 };
	int mode = chip_mode();
	if (mode != 2) {
		cmd(0x80, rc, 1);
		if (mode == 6) {
			ESP_LOGE(TAG, "the radio was sending while off: stopped");
			guard(false);
			cmd(0x80, rc, 1);
			return;
		}
	}
	if (!(irq_get() & 0x0200) || !guarded)
		guard(true);
}
#else
#define RADIO_ON() (S.radio_on)
#endif

static void set_freq(void)
{
	uint32_t f = S.freq_hz;
	int64_t corr = (int64_t)f * S.trim_cppm / 100000000LL;
	f = (uint32_t)((int64_t)f - corr);
	uint8_t img[2];
	if (f < 446000000u) { img[0] = 0x6B; img[1] = 0x6F; }
	else if (f < 520000000u) { img[0] = 0x75; img[1] = 0x81; }
	else if (f < 800000000u) { img[0] = 0xC1; img[1] = 0xC5; }
	else if (f < 890000000u) { img[0] = 0xD7; img[1] = 0xDB; }
	else { img[0] = 0xE1; img[1] = 0xE9; }
	standby();
	cmd(0x98, img, 2);
	uint32_t frf = (uint32_t)(((uint64_t)f << 25) / 32000000u);
	uint8_t b[4] = { (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf };
	cmd(0x86, b, 4);
	int8_t p = app_bench() ? -9 : hw_rf_drive_dbm(S.power_dbm);
	if (p > 22)
		p = 22;
	if (p < -9)
		p = -9;
	uint8_t tp[2] = { (uint8_t)p, PA_RAMP };
	cmd(0x8E, tp, 2);
}

static bool sx_init(void)
{
	gpio_set_direction(PIN_BUSY, GPIO_MODE_INPUT);
#if KD_TDP4
	hw_radio_reset(false);
	hw_delay_ms(5);
	hw_radio_reset(true);
#else
	gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);
	gpio_set_level(PIN_RST, 0);
	hw_delay_ms(2);
	gpio_set_level(PIN_RST, 1);
#endif
	hw_delay_ms(10);
	if (!wait_busy(100))
		return false;
	static const uint8_t rc[1] = { 0x00 };
	cmd(0x80, rc, 1);
	uint8_t tcxo[4] = { 0x02, 0x00, 0x01, 0x40 };	// 1.8 V, 5 ms
#if KD_TDP4
	tcxo[0] = 0x00;		// 1.6 V, as LilyGO's own driver for this board has it
#endif
	static const uint8_t cal[1] = { 0x7F };
	uint8_t err[2] = { 0, 0 };
	for (;;) {
		cmd(0x97, tcxo, 4);
		cmd(0x89, cal, 1);
		hw_delay_ms(5);
		cmd_read(0x17, err, 2);
		if (!(err[1] & 0x20) || tcxo[0] == 0x02)
			break;
		static const uint8_t none[2] = { 0, 0 };	// it didn't start on that: once more at 1.8 V
		cmd(0x07, none, 2);
		tcxo[0] = 0x02;
	}
	if (err[1] & 0x20) {	// XOSC start error: no TCXO answered
		ESP_LOGW(TAG, "TCXO did not start (errors %02x%02x)", err[0], err[1]);
		snprintf(R.err, sizeof(R.err), "TCXO error %02x%02x", err[0], err[1]);
	}
	static const uint8_t clr[2] = { 0, 0 };
	cmd(0x07, clr, 2);
	static const uint8_t dcdc[1] = { 0x01 }, rfsw[1] = { 0x01 }, base[2] = { 0, 0 }, pa[4] = { 0x04, 0x07, 0x00, 0x01 };
	cmd(0x96, dcdc, 1);
	cmd(0x9D, rfsw, 1);
	cmd(0x8F, base, 2);
	cmd(0x95, pa, 4);
	uint8_t clamp = reg_read(0x08D8) | 0x1E;	// datasheet errata: PA clamping with antenna mismatch
	reg_write(0x08D8, &clamp, 1);
	static const uint8_t ocp[1] = { 0x38 }, gain[1] = { 0x96 };
	reg_write(0x08E7, ocp, 1);	// 140 mA
	reg_write(0x08AC, gain, 1);	// boosted receive gain
	cmd(0x08, irq_usual, 8);
	set_freq();
	uint8_t tx[2] = { 0xC0, 0 }, rx[2];
	xfer(tx, rx, 2);
	return rx[1] != 0x00 && rx[1] != 0xFF;
}

// One packet's settings: the level, and how long (bytes the chip moves, after Manchester); hdr: the header's sync
// The preamble before a header we send on the shared level: the usual, or the longer one the link asks for (an ACK
// to an FM radio, tl_tx_t.hdr_pre). Receiving needs none of it: the chip finds the sync by itself
static uint16_t tx_hdr_pre;
static uint16_t hdr_pre_chips(void) { return tx_hdr_pre ? tx_hdr_pre : TL_HDR_PREAMBLE; }

static void configure(uint8_t level, bool hdr, unsigned len)
{
	const tl_level_t *l = &tl_levels[level];
	standby();
	uint8_t type = l->mod == TL_MOD_LORA ? 1 : 0;
	if (type != cur_type) {
		cmd(0x8A, &type, 1);
		cur_type = type;
	}
	if (type == 1) {
		uint8_t ldro = (((1u << l->sf) * 1000u) / (l->rate / 1000u)) > 16000u ? 1 : 0;
		uint8_t lbw = l->rate < 15000u ? 0x08 /* 10.4 kHz: the narrow level */ : 0x09 /* 20.8 kHz */;
		uint8_t mp[4] = { l->sf, lbw, 0x01 /* 4/5 */, ldro };
		cmd(0x8B, mp, 4);
		uint16_t pre = hdr ? 8 : l->preamble;
		uint8_t pp[6] = { (uint8_t)(pre >> 8), (uint8_t)pre, 0x00 /* explicit */, (uint8_t)len, 0x01 /* CRC */, 0x00 };
		cmd(0x8C, pp, 6);
		static const uint8_t sw[2] = { 0x14, 0x24 };	// sync word 0x12
		reg_write(0x0740, sw, 2);
		uint8_t iq = reg_read(0x0736) | 0x04;	// standard IQ (datasheet errata)
		reg_write(0x0736, &iq, 1);
		return;
	}
	uint32_t br = (uint32_t)((32ull * 32000000u) / l->rate);
	uint32_t fd = (uint32_t)(((uint64_t)l->fdev << 25) / 32000000u);
	uint8_t bw;
	switch (level) {
	case TL_L_FSK4K8: bw = 0x16; break;	// 11.7 kHz
	case TL_L_FSK9K6: bw = 0x1D; break;	// 19.5 kHz
	case TL_L_FSK15K: bw = 0x15; break;	// 23.4 kHz
	case TL_L_FSK38K: bw = 0x1B; break;	// 78.2 kHz (+-9.6 kHz at 38.4 kbit/s is 57.6 kHz, and the drift)
	case TL_L_FSK100K: bw = 0x12; break;	// 187.2 kHz (+-25 kHz at 100 kbit/s is 150 kHz, and the drift)
	case TL_L_FSK300K: bw = 0x09; break;	// 467 kHz, the chip's widest (+-75 kHz at 300 kbit/s is 450 kHz)
	default: bw = 0x0E; break;		// 14.6 kHz: the shared level (+-4 kHz at 2000 chips/s, with drift)
	}
	uint8_t mp[8] = { (uint8_t)(br >> 16), (uint8_t)(br >> 8), (uint8_t)br, 0x09 /* BT 0.5 */, bw,
			  (uint8_t)(fd >> 16), (uint8_t)(fd >> 8), (uint8_t)fd };
	cmd(0x8B, mp, 8);
	bool man = l->mod == TL_MOD_MANCH;
	uint16_t pre = man ? (hdr ? hdr_pre_chips() : TL_MANCH_GAP_CHIPS) : l->preamble;
	uint8_t pp[9] = { (uint8_t)(pre >> 8), (uint8_t)pre, 0x05 /* detect 16 bits */, 32, 0x00, 0x00 /* fixed */,
			  (uint8_t)len, 0x01 /* no CRC: ours is inside */, man ? 0x00 : 0x01 /* whitening */ };
	cmd(0x8C, pp, 9);
	uint32_t sync = man ? tl_man_word16(hdr ? TL_SYNC_HDR_WORD : TL_SYNC_BLK_WORD) : hdr ? TL_SYNC_FSK_HDR : TL_SYNC_FSK;
	uint8_t sw[4] = { (uint8_t)(sync >> 24), (uint8_t)(sync >> 16), (uint8_t)(sync >> 8), (uint8_t)sync };
	reg_write(0x06C0, sw, 4);
}

static unsigned hdr_len(void) { return tl_levels[S.calling].mod == TL_MOD_MANCH ? 2 * TL_HDR_LEN : TL_HDR_LEN; }

static void rx_start(void)
{
	hw_rf_mode(HW_RF_RX);
	irq_clear();
	static const uint8_t cont[3] = { 0xFF, 0xFF, 0xFF };
	cmd(0x82, cont, 3);
	R.state = RADIO_IDLE;
}

static void listen_calling(void)
{
	configure(S.calling, true, hdr_len());
	rx_start();
#if KD_TDP4
	poll_set();
#endif
}

static bool read_packet(uint8_t *buf, unsigned *len, int *rssi)
{
	uint8_t st[2];
	cmd_read(0x13, st, 2);
	*len = st[0];
	buf_read(st[1], buf, st[0]);
	uint8_t ps[3];
	cmd_read(0x14, ps, 3);
	*rssi = cur_type == 1 ? -(int)ps[0] / 2 : -(int)ps[2] / 2;
	return true;
}

// ---- Sending ------------------------------------------------------------------------------------------------------
static bool tx_one(uint8_t level, bool hdr, const uint8_t *data, unsigned n)
{
	uint8_t chips[255];
	const uint8_t *out = data;
	unsigned len = n;
	if (tl_levels[level].mod == TL_MOD_MANCH) {
		tl_man_encode(data, n, chips);
		out = chips;
		len = 2 * n;
	}
	configure(level, hdr, len);
	buf_write(out, (int)len);
	irq_clear();
	// the header's preamble: the shared level's chips, a LoRa level's 8 symbols; an FSK level's own bits, as a block's
	uint32_t air = tl_airtime_us(level, n, !hdr ? 0 : tl_levels[level].mod == TL_MOD_MANCH ? hdr_pre_chips() :
				     tl_levels[level].mod == TL_MOD_LORA ? 8 : 0);
	uint32_t to = (air * 3 / 2 + 200000u) / 16u;	// units of 15.625 us (x 1/16 is a little longer: safe)
	if (to > 0xFFFFFF)
		to = 0xFFFFFF;
	uint8_t t[3] = { (uint8_t)(to >> 16), (uint8_t)(to >> 8), (uint8_t)to };
	event_clear();
	hw_rf_mode(HW_RF_TX);	// the LNA off before DIO2 switches the amplifier in
	cmd(0x83, t, 3);
	R.state = RADIO_TX;
	uint32_t limit = air / 1000u + 400u;
	int64_t t0 = esp_timer_get_time();
	for (;;) {
		if (!packet_wait(t0, air, limit))
			break;
		uint16_t irq = irq_get();
		if (irq & 0x0001)
			return true;
		if (irq & 0x0200)
			break;
	}
	standby();
	return false;
}

static bool channel_busy(void)
{
	uint8_t r = 0;
	cmd_read(0x15, &r, 1);
	int rssi = -(int)r / 2;
	return R.noise && rssi > R.noise + 10;
}

// A LoRa packet is on its way in on the calling level: its preamble has been detected and it isn't over yet. A LoRa
// signal can be under the noise, where the strength reading says nothing, and on the weak-signal levels a header
// alone takes seconds: this is what keeps us from sending over one. A detection with no packet after it is forgotten
// once a header's time has passed
static uint32_t lora_seen_ms;
static bool lora_arriving(void)
{
	if (tl_levels[S.calling].mod != TL_MOD_LORA)
		return false;
	if (!(irq_get() & 0x0014)) {
		lora_seen_ms = 0;
		return false;
	}
	uint32_t now = hw_ms();
	if (lora_seen_ms == 0)
		lora_seen_ms = now ? now : 1;
	if (now - lora_seen_ms > tl_hdr_airtime_us(S.calling) / 1000u + 500u) {
		static const uint8_t seen[2] = { 0x00, 0x14 };
		cmd(0x02, seen, 2);
		lora_seen_ms = 0;
		return false;
	}
	return true;
}

static void do_tx(const tl_tx_t *tx)
{
	uint32_t t0 = hw_ms();
	BUSY(true);
	R.keyed_ms = 0;
	tx_hdr_pre = tx->hdr_pre;
	bool ok = tx_one(tx->calling, true, tx->hdr, TL_HDR_LEN);
	tx_hdr_pre = 0;	// listening again uses the usual header settings
	if (ok && tx->nblk) {
		ets_delay_us(TL_GAP_US);
		for (unsigned i = 0; i < tx->nblk && ok; i++) {
			ok = tx_one(tx->level, false, tx->blk[i], tx->blen);
			R.keyed_ms = hw_ms() - t0;
			if (R.keyed_ms > APP_AIR_MAX_MS) {	// the owner's limit, whatever happens
				standby();
				break;
			}
		}
	}
	R.tx_count++;
	R.air_ms += hw_ms() - t0;
	R.last_level = tx->nblk ? tx->level : tx->calling;
	if (!ok)
		snprintf(R.err, sizeof(R.err), "TX timeout");
	BUSY(false);
}

// ---- Receiving ----------------------------------------------------------------------------------------------------
static void rx_blocks(const tl_rxplan_t *p)
{
	bool man = tl_levels[p->level].mod == TL_MOD_MANCH;
	BUSY(true);
	configure(p->level, false, man ? 2u * p->blen : p->blen);
	rx_start();
	R.state = RADIO_RX;
	unsigned got = 0;
	uint32_t air = tl_airtime_us(p->level, p->blen, 0);
	int64_t from = esp_timer_get_time();
	while (got < p->nblk) {
		int32_t left = (int32_t)(p->until_ms - hw_ms());
		if (left <= 0)
			break;
		if (!packet_wait(from, air, (uint32_t)left))
			break;
		from = esp_timer_get_time();
		uint16_t irq = irq_get();
		irq_clear();
		if (irq & 0x0002) {
			uint8_t raw[255], data[255], bad[255];
			unsigned len;
			int rssi;
			read_packet(raw, &len, &rssi);
			if (cur_type == 1 && len != p->blen) {	// someone else's LoRa packet: not one of this burst's
				R.bad_count++;
				continue;
			}
			got++;
			R.rx_count++;
			R.last_rssi = (int16_t)rssi;
			if (irq & 0x0040) {	// LoRa CRC error
				R.bad_count++;
				continue;
			}
			const uint8_t *bf = NULL;
			if (man) {
				tl_man_decode(raw, p->blen, data, bad);
				bf = bad;
			} else {
				memcpy(data, raw, p->blen);
			}
			app_lock();
			tl_link_rx_block(&LINK, data, bf, rssi, hw_ms());
			app_unlock();
		}
	}
	BUSY(false);
	app_lock();
	tl_link_rx_end(&LINK, hw_ms());
	app_unlock();
	listen_calling();
}

static void on_header_irq(void)
{
	uint16_t irq = irq_get();
	irq_clear();
	if (!(irq & 0x0002))
		return;
	uint8_t raw[255], data[TL_HDR_LEN], bad[TL_HDR_LEN];
	unsigned len;
	int rssi;
	read_packet(raw, &len, &rssi);
	R.last_rssi = (int16_t)rssi;
	R.last_rx_ms = hw_ms() ? hw_ms() : 1;
	if (irq & 0x0040)
		return;
	if (cur_type == 1 && len != TL_HDR_LEN) {	// someone else's LoRa packet (the sync word is a common one)
		R.bad_count++;
		return;
	}
	const uint8_t *bf = NULL;
	if (tl_levels[S.calling].mod == TL_MOD_MANCH) {
		tl_man_decode(raw, TL_HDR_LEN, data, bad);
		bf = bad;
	} else {
		memcpy(data, raw, TL_HDR_LEN);
	}
	tl_rxplan_t plan;
	app_lock();
	bool more = tl_link_rx_header(&LINK, data, bf, rssi, hw_ms(), &plan);
	app_unlock();
	R.rx_count++;
	if (more)
		rx_blocks(&plan);
}

// ---- WSPR: a bare carrier stepped through the message's tones (wspr.h, docs/wspr.md) ------------------------------
// The chip's synthesizer moves in steps of 32 MHz / 2^25 = 0.954 Hz, so the four tones, 1.465 Hz apart, sit on the
// nearest steps (0, 2, 3 and 5 above the lowest: within 0.26 Hz of true, which the reference decoder takes with
// about 1 dB lost). Each symbol is a new frequency and the carrier command again, as RadioLib does it for its
// direct modes. The oscillator's drift while it sends can be corrected by a setting: whole steps added evenly
// from the first symbol to the last.
#define SX_STEP_UHZ 953674u	// 32 MHz / 2^25, in microhertz
static wspr_job_t wjob;
static volatile bool wjob_pending, wjob_cancel;

bool radio_wspr(const wspr_job_t *job)
{
	if (wjob_pending || R.wspr_sym || !R.present)
		return false;
	wjob = *job;
	wjob_cancel = false;
	wjob_pending = true;
	return true;
}

void radio_wspr_cancel(void)
{
	wjob_pending = false;
	wjob_cancel = true;
}

static void sleep_until_us(int64_t at)
{
	int64_t left = at - esp_timer_get_time();
	if (left > 3000)
		vTaskDelay(pdMS_TO_TICKS((uint32_t)((left - 1500) / 1000)));
	while (esp_timer_get_time() < at)
		ets_delay_us(50);
}

static void wspr_tx(void)
{
	int steps[4];
	wspr_tone_steps(SX_STEP_UHZ, steps, NULL);
	// the middle of the tones, with the board's frequency correction, in synthesizer steps
	uint32_t f = wjob.hz;
	f = (uint32_t)((int64_t)f - (int64_t)f * S.trim_cppm / 100000000LL);
	int32_t mid = (int32_t)(((uint64_t)f << 25) / 32000000u);
	int32_t low = mid - (steps[0] + steps[1] + steps[2] + steps[3] + 2) / 4;
	int8_t p = app_bench() ? -9 : hw_rf_drive_dbm(wjob.power_dbm);
	if (p > 22)
		p = 22;
	if (p < -9)
		p = -9;
	uint8_t tp[2] = { (uint8_t)p, PA_RAMP };
	// when the first symbol starts, on the microsecond clock
	int64_t t0 = esp_timer_get_time() + (int64_t)(int32_t)(wjob.start_ms - hw_ms()) * 1000;
	standby();
	cmd(0x8E, tp, 2);
	hw_rf_mode(HW_RF_TX);	// the LNA off before DIO2 switches the amplifier in
	uint32_t began = hw_ms();
	int k = 0;
	bool hot = false;
	for (; k < WSPR_SYMBOLS && !wjob_cancel && RADIO_ON(); k++) {	// stopped from its screen, or the radio switched off
		sleep_until_us(t0 + (int64_t)k * 8192 * 1000000 / 12000);
		if (!hw_rf_tx_ok()) {
			hot = true;
			break;
		}
		// the drift correction so far, to the nearest step
		int64_t corr_uhz = (int64_t)wjob.drift_hz * 1000000 * k / WSPR_SYMBOLS;
		int32_t corr = (int32_t)((corr_uhz + (corr_uhz >= 0 ? SX_STEP_UHZ / 2 : -(int64_t)(SX_STEP_UHZ / 2))) / SX_STEP_UHZ);
		uint32_t frf = (uint32_t)(low + steps[wjob.sym[k] & 3] + corr);
		uint8_t b[4] = { (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf };
		cmd(0x86, b, 4);
		cmd(0xD1, NULL, 0);	// SetTxContinuousWave
		R.state = RADIO_TX;
		R.wspr_sym = (uint8_t)(k + 1);
		R.keyed_ms = hw_ms() - began;
		if (k % 8 == 0)
			ui_dirty_from_task();
	}
	if (k == WSPR_SYMBOLS)
		sleep_until_us(t0 + (int64_t)WSPR_SYMBOLS * 8192 * 1000000 / 12000);	// the last symbol's own time
	standby();
	R.air_ms += hw_ms() - began;
	R.tx_count++;
	if (k == WSPR_SYMBOLS)
		R.wspr_count++;
	else
		snprintf(R.err, sizeof(R.err), "%s", hot ? "WSPR stopped: too hot" : "WSPR stopped");
	R.wspr_sym = 0;
	R.keyed_ms = 0;
	event_clear();
	set_freq();	// the link's frequency and power again
	ui_dirty_from_task();
}

// ---- Slow scan TV: the carrier stepped through a picture's tones (p4/sstv.h) ---------------------------------------
// As WSPR, but some 2300 steps a second, each a pixel of 0.28 to 0.53 ms, for up to two minutes. A pause as long as a
// tick would take three pixels with it, so a timer wakes the task for each, and the last few microseconds are waited
// out. Every tone's time is counted from the picture's start: one that is late doesn't make the next one late.
// Nobody has yet measured how clean the chip's carrier stays while it is stepped so fast (docs/t-display-p4.md)
#if KD_TDP4
static sstv_job_t sjob;
static volatile bool sjob_pending, sjob_cancel;
static esp_timer_handle_t tone_timer;
static void tone_due(void *arg)
{
	(void)arg;
	xTaskNotifyGive(task);
}

bool radio_sstv(const sstv_job_t *job)
{
	if (sjob_pending || R.tv == TV_WAITING || R.tv == TV_SENDING || wjob_pending || R.wspr_sym || !R.present)
		return false;
	sjob = *job;
	sjob_cancel = false;
	R.tv_line = 0;
	R.tv = TV_WAITING;
	sjob_pending = true;
	return true;
}

void radio_sstv_cancel(void)
{
	sjob_cancel = true;
	if (sjob_pending) {
		sjob_pending = false;
		R.tv = TV_STOPPED;
	}
}

static void tone_wait(int64_t at)
{
	// The timer's word for the tone before can have come after it was given up on. Left there it would end this wait at
	// once, this one's own would end the next, and so on to the picture's end: every wait spent turning the core, and
	// nothing else on it getting a turn
	ulTaskNotifyTake(pdTRUE, 0);
	int64_t left = at - esp_timer_get_time();
	if (left > 90) {
		esp_timer_stop(tone_timer);	// (nor is it still running for that one)
		if (esp_timer_start_once(tone_timer, (uint64_t)(left - 30)) == ESP_OK)
			ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((uint32_t)(left / 1000) + 5));
	}
	while (esp_timer_get_time() < at)
		ets_delay_us(3);
}

// Somebody on the frequency already? Listened to for half a second, in the middle of where the picture would be
static bool tv_taken(uint32_t hz)
{
	uint32_t frf = (uint32_t)(((uint64_t)hz << 25) / 32000000u);
	uint8_t b[4] = { (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf }, type = 0;
	uint32_t br = (uint32_t)((32ull * 32000000u) / 600u);
	const uint8_t mp[8] = { (uint8_t)(br >> 16), (uint8_t)(br >> 8), (uint8_t)br, 0x00, 0x1E, 0x00, 0x02, 0x75 };	// 9.7 kHz
	static const uint8_t pp[9] = { 0x00, 0x20, 0x05, 32, 0x00, 0x00, 16, 0x01, 0x00 };
	int loud = 0, n = 0;
	standby();
	cmd(0x86, b, 4);
	cmd(0x8A, &type, 1);
	cur_type = 0;
	cmd(0x8B, mp, 8);
	cmd(0x8C, pp, 9);
	rx_start();
	vTaskDelay(pdMS_TO_TICKS(20));
	for (; n < 100 && !sjob_cancel; n++) {
		uint8_t r = 0;
		cmd_read(0x15, &r, 1);
		loud += R.noise && -(int)r / 2 > R.noise + 12;
		vTaskDelay(pdMS_TO_TICKS(5));
	}
	return loud * 2 > n;
}

static void sstv_tx(void)
{
	static const esp_timer_create_args_t ta = { .callback = tone_due, .name = "sstv" };
	uint32_t f = sjob.dial_hz;
	f = (uint32_t)((int64_t)f - (int64_t)f * S.trim_cppm / 100000000LL);
	if (!tone_timer && esp_timer_create(&ta, &tone_timer) != ESP_OK) {
		R.tv = TV_STOPPED;
		return;
	}
	if (tv_taken(f + 1700u) || sjob_cancel) {
		R.tv = sjob_cancel ? TV_STOPPED : TV_TAKEN;
		event_clear();
		set_freq();
		ui_dirty_from_task();
		return;
	}
	int8_t p = app_bench() ? -9 : hw_rf_drive_dbm(sjob.power_dbm);
	if (p > 22)
		p = 22;
	if (p < -9)
		p = -9;
	const uint8_t tp[2] = { (uint8_t)p, 0x03 };	// up in 80 us: the usual 200 is half a pixel
	standby();
	cmd(0x8E, tp, 2);
	hw_rf_mode(HW_RF_TX);
	BUSY(true);
	sstv_t s;
	uint16_t dhz;
	uint64_t end = 0, start;
	uint32_t was = 0, began = hw_ms();
	bool whole = true;
	sstv_begin(&s, sjob.mode, sjob.rgb, sjob.call);
	ulTaskNotifyTake(pdTRUE, 0);
	int64_t t0 = esp_timer_get_time() + 2000;
	R.tv = TV_SENDING;
	R.state = RADIO_TX;
	for (;;) {
		start = end;
		if (!sstv_next(&s, &dhz, &end))
			break;
		if (sjob_cancel || !RADIO_ON() || !hw_rf_tx_ok() || hw_ms() - began > APP_AIR_MAX_MS) {
			whole = false;
			break;
		}
		uint32_t frf = (uint32_t)((((uint64_t)f * 10u + dhz) << 25) / 320000000u);
		tone_wait(t0 + (int64_t)(start / 1000u));
		if (frf != was) {		// (a run of pixels alike is one tone)
			const uint8_t b[4] = { (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf };
			cmd(0x86, b, 4);
			cmd(0xD1, NULL, 0);	// SetTxContinuousWave
			was = frf;
		}
		int line = sstv_line(&s);
		if (line != R.tv_line) {
			R.tv_line = (uint16_t)line;
			R.keyed_ms = hw_ms() - began;
			if (line % 8 == 0)
				ui_dirty_from_task();
		}
	}
	if (whole)
		tone_wait(t0 + (int64_t)(end / 1000u));	// the last one's own time
	standby();
	BUSY(false);
	esp_timer_stop(tone_timer);
	ulTaskNotifyTake(pdTRUE, 0);
	R.air_ms += hw_ms() - began;
	R.tx_count++;
	R.keyed_ms = 0;
	R.tv = whole ? TV_SENT : TV_STOPPED;
	set_freq();	// the link's frequency and power again
	ui_dirty_from_task();
}
#endif

// ---- CW (cw.h, docs/cw.md): the carrier keyed, and a carrier heard by its strength ---------------------------------
// Listening, the chip is an FSK receiver in its 9.7 kHz filter (room for two radios' oscillators a couple of
// kilohertz apart) and nothing is demodulated: the signal-strength reading is taken every 4 ms and cw.c makes
// keying of it. Sending is the bare carrier while the key (a hand key on the board's button pin, or text being
// keyed) is down. The radio is off the link for as long as CW mode is on.
static void cw_tune(void)
{
	uint32_t f = CW.hz;
	f = (uint32_t)((int64_t)f - (int64_t)f * S.trim_cppm / 100000000LL);
	uint32_t frf = (uint32_t)(((uint64_t)f << 25) / 32000000u);
	uint8_t b[4] = { (uint8_t)(frf >> 24), (uint8_t)(frf >> 16), (uint8_t)(frf >> 8), (uint8_t)frf };
	int8_t p = app_bench() ? -9 : hw_rf_drive_dbm(CW.power_dbm);
	if (p > 22)
		p = 22;
	if (p < -9)
		p = -9;
	uint8_t tp[2] = { (uint8_t)p, PA_RAMP };
	standby();
	cmd(0x86, b, 4);
	cmd(0x8E, tp, 2);
	uint8_t type = 0;
	if (cur_type != 0) {
		cmd(0x8A, &type, 1);
		cur_type = 0;
	}
	// 600 bit/s, no shaping, the 9.7 kHz receive filter, 600 Hz deviation: only the filter matters here
	uint32_t br = (uint32_t)((32ull * 32000000u) / 600u);
	uint8_t mp[8] = { (uint8_t)(br >> 16), (uint8_t)(br >> 8), (uint8_t)br, 0x00, 0x1E, 0x00, 0x02, 0x75 };
	cmd(0x8B, mp, 8);
	// a packet format for the receiver to run on, whatever the calling level left set (a LoRa one leaves none for
	// FSK): a 32-bit sync it will hardly ever see in noise, fixed length. Nothing is ever read out
	static const uint8_t pp[9] = { 0x00, 0x20, 0x05, 32, 0x00, 0x00, 16, 0x01, 0x00 };
	cmd(0x8C, pp, 9);
	static const uint8_t sw[4] = { 0x93, 0x0B, 0x51, 0xDE };
	reg_write(0x06C0, sw, 4);
}

static void cw_run(void)
{
	uint32_t hz = CW.hz, began = 0, unkey_ms = hw_ms(), cleared = hw_ms();
	int8_t pw = CW.power_dbm;
	bool keyed = false, sent = false;
	cw_tune();
	rx_start();
	while (cw_on() && RADIO_ON()) {
		uint32_t now = hw_ms();
		if (!keyed && (hz != CW.hz || pw != CW.power_dbm)) {	// a setting changed: tuned again
			hz = CW.hz;
			pw = CW.power_dbm;
			cw_tune();
			rx_start();
			unkey_ms = now;
		}
		bool want = cw_tx_key(now, hw_cw_key());
		if (want && !keyed) {
			if (!hw_rf_tx_ok()) {
				cw_tx_refused("Too hot to send");
			} else {
				standby();
				hw_rf_mode(HW_RF_TX);	// the LNA off before DIO2 switches the amplifier in
				cmd(0xD1, NULL, 0);	// SetTxContinuousWave
				keyed = true;
				sent = true;
				began = now;
				R.state = RADIO_TX;
			}
		} else if (!want && keyed) {
			standby();
			keyed = false;
			R.air_ms += now - began;
			R.keyed_ms = 0;
			unkey_ms = now;
			rx_start();
		}
		if (keyed) {
			R.keyed_ms = now - began;
		} else if (now - unkey_ms >= 12u) {	// the receiver has settled after our own carrier
			uint8_t r = 0;
			cmd_read(0x15, &r, 1);
			cw_rx_sample(now, -(int)r / 2);
		}
#if KD_TBEAM1W
		hw_led(keyed || cw_carrier());	// no speaker on the T-Beam: its LED is the sounder
#elif KD_TDP4
		hw_cw_tone(keyed || cw_carrier() ? HW_TONE_DOWN : HW_TONE_UP);
#endif
		if (now - cleared > 1000u) {	// whatever the packet engine thought it saw in the noise
			irq_clear();
			cleared = now;
			ui_dirty_from_task();
		}
		vTaskDelay(pdMS_TO_TICKS(4));
	}
	standby();
#if KD_TBEAM1W
	hw_led(false);
#elif KD_TDP4
	hw_cw_tone(HW_TONE_OFF);
#endif
	if (keyed)
		R.air_ms += hw_ms() - began;
	R.keyed_ms = 0;
	if (sent)
		R.tx_count++;
	event_clear();
	set_freq();	// the link's frequency and power again
}

// ---- The task -----------------------------------------------------------------------------------------------------
static void deliver_cb(void *ctx, const char *src, const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len,
		       uint8_t level, int rssi)
{
	(void)ctx;
	aprs_on_deliver(src, dst, ptype, data, len, level, rssi);
}

static void status_cb(void *ctx, int handle, int state, uint32_t done, uint32_t total, uint8_t level)
{
	(void)ctx;
	aprs_on_status(handle, state, done, total, level);
}

static uint32_t rand_cb(void *ctx) { (void)ctx; return hw_rand(); }

void radio_reconfigure(void)
{
	char call[TL_CALL_LEN];
	app_mycall(call);
	app_lock();
	tl_link_set_call(&LINK, call[0] ? call : "NOCALL");
	tl_link_set_levels(&LINK, S.calling, S.top);
	app_unlock();
	// the radio task sees the new frequency, power and calling level itself (cfg_seen)
}

static void radio_task(void *arg)
{
	(void)arg;
	int noise_min = 0;
	uint32_t noise_t = hw_ms(), cfg_seen = 0;
	bool was_off = false;
	listen_calling();
	for (;;) {
		uint32_t now = hw_ms();
		app_lock();
		uint32_t wait = tl_link_next_ms(&LINK, now, 50);
		app_unlock();
#if KD_TDP4
		BaseType_t got = event_wait(wait ? wait : 1) ? pdTRUE : pdFALSE;
#else
		uint32_t bits = 0;
		BaseType_t got = xTaskNotifyWait(0, 0xFFFFFFFFu, &bits, pdMS_TO_TICKS(wait ? wait : 1));
#endif
		if (cfg_seen != S.freq_hz + (uint32_t)S.calling + (uint32_t)S.power_dbm + (uint32_t)S.trim_cppm) {
			cfg_seen = S.freq_hz + (uint32_t)S.calling + (uint32_t)S.power_dbm + (uint32_t)S.trim_cppm;
			set_freq();
#if KD_TDP4
			if (was_off) {	// off, it stays off the antenna and in standby: it listens again when it is turned on
				static const uint8_t rc[1] = { 0x00 };
				cmd(0x80, rc, 1);
			} else
#endif
				listen_calling();
		}
		if (!RADIO_ON()) {
			wjob_pending = false;
#if KD_TDP4
			if (sjob_pending)
				radio_sstv_cancel();
			static uint32_t looked;
			if (!was_off) {
				guard(true);	// off, and its receiver off the antenna
				looked = hw_ms();
			} else if (hw_ms() - looked >= 1000u) {
				looked = hw_ms();
				guard_check();
			}
			if (sleeps) {
				static const uint8_t cold[1] = { 0x00 };
				cmd(0x84, cold, 1);
				sleeps = 2;
				for (;;)
					hw_delay_ms(1000);	// (a word to the chip would wake it)
			}
#else
			standby();
#endif
			hw_rf_mode(HW_RF_OFF);
			R.state = RADIO_OFF;
			was_off = true;
			hw_delay_ms(200);
			continue;
		}
		if (was_off) {	// turned back on: listening again
			was_off = false;
#if KD_TDP4
			guard(false);
#endif
			listen_calling();
		}
#if KD_TDP4
		if (got == pdTRUE)
#else
		if (got == pdTRUE || gpio_get_level(PIN_DIO1))
#endif
			on_header_irq();
		if (cw_on()) {	// CW mode: off the link until it ends
			cw_run();
			listen_calling();
			continue;
		}
		// A WSPR transmission whose slot has come: it goes when the link isn't in the middle of something, or is
		// passed up when that takes more than two seconds (a receiver still decodes one that late)
		if (wjob_pending) {
			int32_t in = (int32_t)(wjob.start_ms - hw_ms());
			if (in < -2000) {
				wjob_pending = false;
				snprintf(R.err, sizeof(R.err), "WSPR passed up: link busy");
			} else if (in < 150) {
				app_lock();
				bool quiet = !LINK.rx.active && !LINK.ack.due && !LINK.wait.active && LINK.tx_what == TL_TX_NONE;
				app_unlock();
				if (quiet) {
					wjob_pending = false;
					wspr_tx();
					listen_calling();
					continue;
				}
			}
		}
#if KD_TDP4
		if (sjob_pending) {		// a picture: when the link isn't in the middle of something
			app_lock();
			bool quiet = !LINK.rx.active && !LINK.ack.due && !LINK.wait.active && LINK.tx_what == TL_TX_NONE;
			app_unlock();
			if (quiet && !lora_arriving()) {
				sjob_pending = false;
				sstv_tx();
				listen_calling();
				continue;
			}
		}
#endif
		// the idle noise, as the lowest reading over 5 s
		uint8_t r = 0;
		cmd_read(0x15, &r, 1);
		int rssi = -(int)r / 2;
		if (noise_min == 0 || rssi < noise_min)
			noise_min = rssi;
		if (hw_ms() - noise_t > 5000) {
			R.noise = (int16_t)noise_min;
			app_lock();
			tl_link_set_noise(&LINK, noise_min);
			app_unlock();
			noise_min = 0;
			noise_t = hw_ms();
		}
		tl_tx_t *tx = NULL;
		app_lock();
		bool go = tl_link_poll(&LINK, hw_ms(), &tx);
		app_unlock();
		if (go) {
			if (!hw_rf_tx_ok()) {	// the amplifier too hot: the link tries again later
				snprintf(R.err, sizeof(R.err), "Too hot to send");
				app_lock();
				tl_link_tx_deferred(&LINK, hw_ms());
				app_unlock();
			} else if (channel_busy() || lora_arriving()) {
				app_lock();
				tl_link_tx_deferred(&LINK, hw_ms());
				app_unlock();
			} else {
				do_tx(tx);
				app_lock();
				tl_link_tx_done(&LINK, hw_ms());
				app_unlock();
			}
			listen_calling();
		}
	}
}

int radio_send(const char *dst, uint8_t ptype, const uint8_t *data, uint32_t len, bool reliable)
{
	// No wake-up: the radio task looks at the queue at least every 50 ms, and a notification here would end a
	// transmission or a block reception that is waiting on its own (DIO1) notification
	app_lock();
	int h = tl_link_send(&LINK, dst, ptype, data, len, reliable, hw_ms());
	app_unlock();
	return h;
}

void radio_start(void)
{
	memset(&R, 0, sizeof(R));
	tl_cfg_t c = { .top = S.top, .calling = S.calling, .deliver = deliver_cb, .status = status_cb, .rand32 = rand_cb };
	char call[TL_CALL_LEN];
	app_mycall(call);
	snprintf(c.mycall, sizeof(c.mycall), "%s", call[0] ? call : "NOCALL");
	tl_link_init(&LINK, &c);
	spi_device_interface_config_t dev = { .clock_speed_hz = 8000000, .mode = 0, .spics_io_num = PIN_CS, .queue_size = 2 };
	if (spi_bus_add_device(hw_spi_host, &dev, &sx) != ESP_OK)
		return;
#if !KD_TDP4
	gpio_config_t io = { .pin_bit_mask = 1ULL << PIN_DIO1, .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_POSEDGE };
	gpio_config(&io);
#endif
	R.present = sx_init();
	ESP_LOGI(TAG, "SX1262: %s", R.present ? "ready" : "not found");
	if (!R.present) {
		snprintf(R.err, sizeof(R.err), "No radio chip");
		return;
	}
	xTaskCreatePinnedToCore(radio_task, "radio", RADIO_STACK, NULL, 10, &task, 1);
#if !KD_TDP4
	gpio_isr_handler_add(PIN_DIO1, dio1_isr, NULL);
#endif
}

#if KD_TDP4
// For the Hardware page
bool radio_chip_ok(char *t, size_t n)
{
	snprintf(t, n, "%s", !R.present ? "SX1262 doesn't answer: another radio on this board?" : R.err[0] ? R.err : "SX1262");
	return R.present;
}
#endif
