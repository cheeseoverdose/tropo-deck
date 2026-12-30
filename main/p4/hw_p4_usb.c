// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The T-Display P4's USB socket (the wide one, USB-A) as a host port for one USB serial cable: the DM-32UV's
// programming cable (p4.h). The socket's two data lines go to the ESP32-P4's high speed USB pins, which the USB-C
// socket beside it shares, and its 5 V comes through a switch that is on whenever the board has 5 V: that is, whenever
// it is fed through a USB-C socket. On the battery connector's cell alone there is no 5 V, the cable's chip has no
// power, and nothing is seen here.
//
// ESP-IDF's USB host library runs the port. Espressif's serial drivers (components_p4/usb_host_*) open the cable: one
// that follows the USB serial class by the book (CDC-ACM), or one with a CH340 / CH341, a CP210x or an FT232 / FT231X
// in it, which are what such cables are made with. A PL2303 of the older kind is set up here, the way Linux's driver
// does it. The cable is set to 115200 baud, 8 bits, no parity, one stop bit, with DTR and RTS raised as a computer's
// serial port has them when a program opens it (some cables take their power from those lines).
//
// The port runs only while it is wanted (hw_usb_start, hw_usb_stop). Not wanted, the cable is let go, the drivers and
// the library are taken down the way Espressif's own examples take them down, and with them the clocks of the port's
// electronics. The socket's 5 V isn't the P4's to switch: a cable left in keeps its power.
//
// None of this has been tried on the board: it is written from the board's drawing and the drivers' own interfaces,
// and run on a computer against a made-up host port with each kind of cable in it, pulled out at every moment, and
// stopped and started at every moment.
#include "hw_p4_priv.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "usb";

#define RX_BYTES 4096			// what has come and hasn't been read: four of the radio's longest answers
enum { N_CAME = 1, N_GONE = 2, N_WANT = 4, N_LIB = 8 };	// what the port's task is told
enum { L_UP = 1 };			// ... and the library's

static StreamBufferHandle_t rx;		// written by the driver's task, read by whoever talks down the cable: no one else
static SemaphoreHandle_t gate;		// the cable's handle: held through a write, and through the closing of it
static SemaphoreHandle_t facts;		// what is said of the port and of what came last: held to copy, never longer
static TaskHandle_t task, lib;
static volatile bool wanted;		// the port is to run
static volatile uint32_t asked;		// ... and how many times that has been asked
static bool lib_up;			// the library is installed (the library's task's own)
static volatile bool lib_stop;		// the library's task is to take it down
static volatile esp_err_t lib_err;	// how its starting went
static cdc_acm_dev_hdl_t dev;
static hw_usb_t st;
static esp_pm_lock_handle_t awake;
static struct {
	uint16_t vid, pid;
	uint8_t dev_class, intf_class;
} came;					// the device that came last, as it described itself

// ---- What the drivers call ----------------------------------------------------------------------------------------
static bool on_data(const uint8_t *data, size_t len, void *arg)
{
	(void)arg;
	if (len)
		xStreamBufferSend(rx, data, len, 0);	// (with no room for it the oldest is kept, and the answer's check fails)
	return true;
}

static void on_event(const cdc_acm_host_dev_event_data_t *e, void *arg)
{
	(void)arg;
	if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED)
		xTaskNotify(task, N_GONE, eSetBits);
	else if (e->type == CDC_ACM_HOST_ERROR)
		ESP_LOGW(TAG, "the cable: error %d", e->data.error);
}

// Something was put in: what it says it is, for the task to open or to pass by
static void on_new(usb_device_handle_t d)
{
	const usb_device_desc_t *desc;
	const usb_config_desc_t *cfg;
	if (usb_host_get_device_descriptor(d, &desc) != ESP_OK)
		return;
	uint8_t intf_class = 0;
	if (usb_host_get_active_config_descriptor(d, &cfg) == ESP_OK) {
		int at = 0;
		const usb_intf_desc_t *i = usb_parse_interface_descriptor(cfg, 0, 0, &at);
		if (i)
			intf_class = i->bInterfaceClass;
	}
	xSemaphoreTake(facts, portMAX_DELAY);
	came.vid = desc->idVendor;
	came.pid = desc->idProduct;
	came.dev_class = desc->bDeviceClass;
	came.intf_class = intf_class;
	xSemaphoreGive(facts);
	xTaskNotify(task, N_CAME, eSetBits);
}

// ---- A PL2303 of the older kind (0x067B:0x2303): what Linux's pl2303.c sends one before it is used -------------------
static esp_err_t pl_read(cdc_acm_dev_hdl_t h, uint16_t value)
{
	uint8_t b[1] = { 0 };
	return cdc_acm_host_send_custom_request(h, 0xC0, 0x01, value, 0, 1, b);
}

static esp_err_t pl_write(cdc_acm_dev_hdl_t h, uint16_t value, uint16_t index)
{
	return cdc_acm_host_send_custom_request(h, 0x40, 0x01, value, index, 0, NULL);
}

static esp_err_t pl2303_start(cdc_acm_dev_hdl_t h)
{
	esp_err_t e = pl_read(h, 0x8484);
	if (e == ESP_OK) e = pl_write(h, 0x0404, 0);
	if (e == ESP_OK) e = pl_read(h, 0x8484);
	if (e == ESP_OK) e = pl_read(h, 0x8383);
	if (e == ESP_OK) e = pl_read(h, 0x8484);
	if (e == ESP_OK) e = pl_write(h, 0x0404, 1);
	if (e == ESP_OK) e = pl_read(h, 0x8484);
	if (e == ESP_OK) e = pl_read(h, 0x8383);
	if (e == ESP_OK) e = pl_write(h, 0, 1);
	if (e == ESP_OK) e = pl_write(h, 1, 0);
	if (e == ESP_OK) e = pl_write(h, 2, 0x44);
	if (e != ESP_OK)
		return e;
	uint8_t coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0, 0, 8 };	// 115200 baud, one stop bit, no parity, 8 bits
	e = cdc_acm_host_send_custom_request(h, 0x21, 0x20, 0, 0, sizeof(coding), coding);
	if (e == ESP_OK)
		e = cdc_acm_host_send_custom_request(h, 0x21, 0x22, 0x0003, 0, 0, NULL);	// DTR and RTS
	return e;
}

// ---- The cable that came ------------------------------------------------------------------------------------------
static void say(int state, const char *chip, const char *why)
{
	xSemaphoreTake(facts, portMAX_DELAY);
	st.state = (uint8_t)state;
	st.vid = came.vid;
	st.pid = came.pid;
	snprintf(st.chip, sizeof(st.chip), "%s", chip);
	snprintf(st.why, sizeof(st.why), "%s", why);
	if (state != USB_NONE)
		st.plugs++;
	xSemaphoreGive(facts);
}

static void open_it(void)
{
	if (dev)			// one cable at a time (and the port takes no hub)
		return;
	xSemaphoreTake(facts, portMAX_DELAY);
	uint16_t vid = came.vid, pid = came.pid;
	bool cdc = came.dev_class == 0x02 || came.intf_class == 0x02 || came.intf_class == 0x0A;
	xSemaphoreGive(facts);
	const cdc_acm_host_device_config_t cfg = { .connection_timeout_ms = 1000, .out_buffer_size = 256, .in_buffer_size = 512,
						   .event_cb = on_event, .data_cb = on_data };
	cdc_acm_dev_hdl_t h = NULL;
	const char *chip = "";
	esp_err_t e = ESP_ERR_NOT_SUPPORTED;
	bool pl = false;
	if (vid == NANJING_QINHENG_MICROE_VID && (pid == CH340_PID || pid == CH340_PID_1 || pid == CH341_PID)) {
		chip = pid == CH341_PID ? "CH341" : "CH340";
		e = ch34x_vcp_open(pid, 0, &cfg, &h);
	} else if (vid == SILICON_LABS_VID && (pid == CP210X_PID || pid == CP2105_PID || pid == CP2108_PID)) {
		chip = "CP210x";
		e = cp210x_vcp_open(pid, 0, &cfg, &h);
	} else if (vid == FTDI_VID && (pid == FT232_PID || pid == FT231_PID)) {
		chip = "FTDI";
		e = ftdi_vcp_open(pid, 0, &cfg, &h);
	} else if (vid == 0x067B && pid == 0x2303) {
		chip = "PL2303";
		pl = true;
		e = cdc_acm_host_open(vid, pid, 0, &cfg, &h);
	} else if (cdc) {		// by the book: a CH9102 or CH343, a board with USB of its own
		chip = "CDC";
		e = cdc_acm_host_open(vid, pid, 0, &cfg, &h);
	} else {
		char why[sizeof(st.why)];
		snprintf(why, sizeof(why), "Not a serial cable this knows (USB %04X:%04X)", vid, pid);
		say(USB_OTHER, "", why);
		ESP_LOGW(TAG, "%s", why);
		return;
	}
	if (e == ESP_OK && pl) {
		e = pl2303_start(h);
	} else if (e == ESP_OK) {
		const cdc_acm_line_coding_t coding = { .dwDTERate = 115200, .bCharFormat = 0, .bParityType = 0, .bDataBits = 8 };
		e = cdc_acm_host_line_coding_set(h, &coding);
		if (e == ESP_OK)
			e = cdc_acm_host_set_control_line_state(h, true, true);
	}
	if (e != ESP_OK) {
		char why[sizeof(st.why)];
		snprintf(why, sizeof(why), "The cable's %s wouldn't start (%s)", chip, esp_err_to_name(e));
		if (h)
			cdc_acm_host_close(h);
		say(USB_OTHER, chip, why);
		ESP_LOGW(TAG, "%s", why);
		return;
	}
	if (awake)
		esp_pm_lock_acquire(awake);	// the port's clock isn't slowed under a cable that is talking
	xSemaphoreTake(gate, portMAX_DELAY);	// (what an earlier cable left unread, its reader throws away before it asks)
	dev = h;
	xSemaphoreGive(gate);
	say(USB_SERIAL, chip, "");
	ESP_LOGI(TAG, "a %s cable (USB %04X:%04X)", chip, vid, pid);
}

static void close_it(void)
{
	xSemaphoreTake(gate, portMAX_DELAY);	// no write is under way, and none begins with this handle
	cdc_acm_dev_hdl_t h = dev;
	dev = NULL;
	if (h)
		cdc_acm_host_close(h);
	xSemaphoreGive(gate);
	if (h && awake)
		esp_pm_lock_release(awake);
	say(USB_NONE, "", "");
	ESP_LOGI(TAG, "the cable is out");
}

// ---- The port's two tasks: the library's own events, and the cable ------------------------------------------------
static void why(const char *what, esp_err_t e)
{
	ESP_LOGE(TAG, "%s wouldn't start: %s", what, esp_err_to_name(e));
	xSemaphoreTake(facts, portMAX_DELAY);
	snprintf(st.why, sizeof(st.why), "%s wouldn't start (%s)", what, esp_err_to_name(e));
	xSemaphoreGive(facts);
}

// The library: brought up when the port's task asks, its events handled while it is up, and taken down when asked:
// every device freed first, then the library, as Espressif's examples do it. Something put in at that very moment is
// freed like the rest, on the next turn
static void lib_task(void *arg)
{
	(void)arg;
	for (;;) {
		uint32_t what = 0;
		xTaskNotifyWait(0, 0xFFFFFFFFu, &what, portMAX_DELAY);
		if (!(what & L_UP))
			continue;
		const usb_host_config_t cfg = { .skip_phy_setup = false, .intr_flags = ESP_INTR_FLAG_LEVEL1 };
		lib_stop = false;
		lib_err = lib_up ? ESP_OK : usb_host_install(&cfg);	// (still up: it wouldn't shut down, below)
		lib_up = lib_err == ESP_OK;
		xTaskNotify(task, N_LIB, eSetBits);
		if (!lib_up)
			continue;
		while (!lib_stop) {
			uint32_t flags;
			usb_host_lib_handle_events(portMAX_DELAY, &flags);
		}
		bool down = false;
		for (int i = 0; i < 200 && !down; i++) {	// (ten seconds and more, should a device never let go: the
			uint32_t flags;				// library then stays as it is, and is used so the next time)
			down = usb_host_device_free_all() == ESP_OK && usb_host_uninstall() == ESP_OK;
			if (!down)
				usb_host_lib_handle_events(pdMS_TO_TICKS(50), &flags);
		}
		if (down)
			lib_up = false;
		else
			ESP_LOGE(TAG, "the USB port wouldn't shut down");
		xTaskNotify(task, N_LIB, eSetBits);
	}
}

// Waits for the library's task to say it has done what was asked
static void lib_wait(void)
{
	uint32_t what = 0;
	while (!(what & N_LIB))
		xTaskNotifyWait(0, N_LIB, &what, portMAX_DELAY);
}

// Something wouldn't start, and has been said: it stays so until the port is no longer wanted, or is asked for again,
// which tries again
static void wait_asked(void)
{
	uint32_t a = asked, what;
	while (wanted && asked == a)
		xTaskNotifyWait(0, 0xFFFFFFFFu, &what, portMAX_DELAY);
	xSemaphoreTake(facts, portMAX_DELAY);
	st.why[0] = 0;
	xSemaphoreGive(facts);
}

static void usb_task(void *arg)
{
	(void)arg;
	for (;;) {
		uint32_t what = 0;
		while (!wanted)
			xTaskNotifyWait(0, 0xFFFFFFFFu, &what, portMAX_DELAY);
		// ---- up ----
		xSemaphoreTake(facts, portMAX_DELAY);
		st.why[0] = 0;
		xSemaphoreGive(facts);
		xTaskNotifyWait(0, 0xFFFFFFFFu, &what, 0);	// (nothing said before now is of this run)
		xTaskNotify(lib, L_UP, eSetBits);
		lib_wait();
		if (lib_err != ESP_OK) {
			why("The USB port", lib_err);
			wait_asked();
			continue;
		}
		// The driver's task is above this one and the DM-32's, on the same processor: a transfer that ends has been
		// called back before either takes its next step, which the driver's own closing of a cable counts on. So
		// does its taking down: started here, the driver's task has taken the driver up before this one goes on
		const cdc_acm_host_driver_config_t drv = { .driver_task_stack_size = 4096, .driver_task_priority = 10,
							   .xCoreID = 0, .new_dev_cb = on_new };
		esp_err_t e = cdc_acm_host_install(&drv);
		if (e != ESP_OK) {
			why("The serial driver", e);
			wait_asked();
		}
		// ---- running ----
		xSemaphoreTake(facts, portMAX_DELAY);
		st.up = e == ESP_OK;
		xSemaphoreGive(facts);
		while (wanted && e == ESP_OK) {
			what = 0;
			xTaskNotifyWait(0, 0xFFFFFFFFu, &what, pdMS_TO_TICKS(1000));
			if (what & N_GONE)
				close_it();
			if ((what & N_CAME) && wanted)
				open_it();
			// something that wasn't opened leaves without a word: the port says when it is empty again
			xSemaphoreTake(facts, portMAX_DELAY);
			bool other = st.state == USB_OTHER;
			xSemaphoreGive(facts);
			usb_host_lib_info_t info;
			if (other && usb_host_lib_info(&info) == ESP_OK && info.num_devices == 0)
				say(USB_NONE, "", "");
		}
		// ---- down: the cable, the driver, then the library ----
		if (dev)
			close_it();
		// (the driver gives its own task a tenth of a second to end; asked again it says it isn't there, which will do)
		for (int i = 0; e == ESP_OK && i < 50 && cdc_acm_host_uninstall() == ESP_ERR_NOT_FINISHED; i++)
			vTaskDelay(pdMS_TO_TICKS(20));
		usb_host_lib_info_t info;
		for (int i = 0; i < 100 && usb_host_lib_info(&info) == ESP_OK && info.num_clients; i++)
			vTaskDelay(pdMS_TO_TICKS(10));
		xTaskNotifyWait(0, 0xFFFFFFFFu, &what, 0);
		lib_stop = true;
		usb_host_lib_unblock();
		lib_wait();
		xSemaphoreTake(facts, portMAX_DELAY);
		uint32_t plugs = st.plugs;
		memset(&st, 0, sizeof(st));
		st.plugs = plugs;
		xSemaphoreGive(facts);
		ESP_LOGI(TAG, "the USB port is off");
	}
}

// ---- For the rest (p4.h) ------------------------------------------------------------------------------------------
void hw_usb_start(void)
{
	// The first time: what the port needs, and its two tasks, which wait until they are asked
	if (!rx)
		rx = xStreamBufferCreate(RX_BYTES, 1);
	if (!gate)
		gate = xSemaphoreCreateMutex();
	if (!facts)
		facts = xSemaphoreCreateMutex();
	if (!rx || !gate || !facts) {
		ESP_LOGE(TAG, "no memory for the USB port");
		return;
	}
	if (!awake)
		esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "usb", &awake);
	if (!lib && xTaskCreatePinnedToCore(lib_task, "usb_lib", 4096, NULL, 11, &lib, 0) != pdPASS) {
		lib = NULL;
		return;
	}
	if (!task && xTaskCreatePinnedToCore(usb_task, "usb", 6144, NULL, 6, &task, 0) != pdPASS) {
		task = NULL;
		return;
	}
	asked++;
	wanted = true;
	xTaskNotify(task, N_WANT, eSetBits);
}

void hw_usb_stop(void)
{
	wanted = false;
	if (task)
		xTaskNotify(task, N_WANT, eSetBits);
}

void hw_usb_info(hw_usb_t *u)
{
	memset(u, 0, sizeof(*u));
	if (!facts)
		return;
	xSemaphoreTake(facts, portMAX_DELAY);
	*u = st;
	xSemaphoreGive(facts);
}

int hw_usb_read(uint8_t *b, int max, uint32_t wait_ms)
{
	if (!rx || !dev)		// (looked at, not used: no gate needed)
		return -1;
	size_t n = xStreamBufferReceive(rx, b, (size_t)max, pdMS_TO_TICKS(wait_ms));
	return n ? (int)n : dev ? 0 : -1;
}

bool hw_usb_write(const uint8_t *b, int n)
{
	if (!gate || n <= 0)
		return false;
	xSemaphoreTake(gate, portMAX_DELAY);
	cdc_acm_dev_hdl_t h = dev;
	// (a long one takes its time: some 11 bytes a millisecond)
	bool ok = h && cdc_acm_host_data_tx_blocking(h, b, (size_t)n, 300u + (uint32_t)n / 8u) == ESP_OK;
	xSemaphoreGive(gate);
	return ok;
}

void hw_usb_drop(void)
{
	uint8_t junk[64];
	while (rx && xStreamBufferReceive(rx, junk, sizeof(junk), 0) > 0)
		;
}
