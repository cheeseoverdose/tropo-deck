<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Others' parts for the T-Display P4: ESP-Hosted, USB serial cables, WebP and zlib

## ESP-Hosted

The T-Display P4's ESP32-P4 has no Wi-Fi and no Bluetooth: they are in an ESP32-C6 beside it, which runs Espressif's
ESP-Hosted firmware (LilyGO calls it the network adapter; `docs/t-display-p4.md`). These two components are this
side of that. With them `main/web.c` and `main/kestrel_nimble.c` use the same ESP-IDF calls as on the ESP32-S3
boards. Only the T-Display P4's build sees this folder (`CMakeLists.txt`).

They are kept here so that the build needs nothing from the component registry, like the rest of the project.

| Folder | What | From |
|---|---|---|
| `esp_hosted/` | the link to the C6 over SDIO, Wi-Fi's commands over it, and Bluetooth's (HCI) for NimBLE | [Llgok/esp-hosted-mcu](https://github.com/Llgok/esp-hosted-mcu), commit `e823b6035e1855d6b4cdfaa4ba4794eb55e0fa33`: the fork LilyGO's own firmware for this board uses, of Espressif's [esp-hosted-mcu](https://github.com/espressif/esp-hosted-mcu) |
| `esp_wifi_remote/` | ESP-IDF's Wi-Fi interface for a chip without Wi-Fi | Espressif's [esp-wifi-remote](https://github.com/espressif/esp-wifi-remote) 1.6.5, commit `896c12e` |

Both are Apache-2.0 (`LICENSES/Apache-2.0.txt`; each folder has its own copy too).

## What is taken, and what is changed

- `esp_hosted/`: the host's half only (`host/`, `common/`, the build files, the license). The firmware for the other
  chip, the examples, the tools and the pages of documentation are left out, and so is `idf_component.yml`, which
  asks the registry for things.
- `esp_hosted/CMakeLists.txt`: protobuf-c comes from ESP-IDF's own component instead of a copy in the tree.
- `esp_wifi_remote/`: only the files for ESP-IDF 5.5, without its documentation and its `idf_component.yml`.
- Nothing else in them is touched.

To take a newer one: copy the same folders from the new commit, make the one change above, and put the commit here.
The C6's firmware should be of the same version as this side, which is 2.12.3
(`esp_hosted/host/esp_hosted_host_fw_ver.h`); Settings > Hardware on the radio shows what the C6 has.

## USB serial cables

The T-Display P4's wide USB socket is a host port, and what goes into it is a DM-32UV's programming cable: a USB
serial cable (`main/p4/hw_p4_usb.c`, `docs/t-display-p4.md`). ESP-IDF has the host side of USB; the drivers that open
a serial cable on it are Espressif's, from [esp-usb](https://github.com/espressif/esp-usb), commit
`0a9b6faa043c1112df9ae6ef72c7234c3ff9f932`, folder `host/class/cdc/`:

| Folder | What | Version |
|---|---|---|
| `usb_host_cdc_acm/` | a cable that follows the USB serial class (CDC-ACM), and the transfers under the other three | 2.5.0 |
| `usb_host_ch34x_vcp/` | CH340 and CH341 | 2.2.1 |
| `usb_host_cp210x_vcp/` | CP210x | 2.2.0 |
| `usb_host_ftdi_vcp/` | FT232 and FT231X | 2.1.1 |

All four are Apache-2.0 (each folder has its copy of the license).

- Taken: the `.c` files, `include/`, `usb_host_cdc_acm`'s `interface/` and `private_include/`, the build file and the
  license. Left out: the tests, the examples, the change logs and `idf_component.yml`, which asks the registry for
  things.
- Changed: the three cable chips' `CMakeLists.txt` name `usb_host_cdc_acm` as what they need, which their own copies
  leave to the component manager.
- Changed: `usb_host_cdc_acm/cdc_acm_host.c`, in two places (marked "Tropo Deck"):
  - `cdc_acm_start()`, and the small `cdc_acm_release_idle()` above it. A cable pulled out in the instant between its
    interface being claimed and its first read being asked for made Espressif's code restart the chip
    (`ESP_ERROR_CHECK`). Here it is an error like any other: what had started is cancelled and called back, the
    interface is let go, and opening the cable fails.
  - `usb_event_cb()`. Something put in or pulled out while the driver was being shut down was handled through a pointer
    that was no longer there. Here the pointer is read once, and with no driver left the event is dropped.
- Nothing else in them is touched.

## WebP and zlib

What goes through a DM-32UV as data is small: photos are made into WebP for it (`main/p4/webp.c`), and files are packed with
DEFLATE (`main/p4/pack.c`). The half of each library that reads is the web browser's own copy, in `browser/dec/`, which these two
take from there and build again with the firmware; only the half that writes is here, from the same releases:

| Folder | What | From | License |
|---|---|---|---|
| `webp/` | libwebp's encoder: `src/enc/`, `src/dsp/`, `src/utils/`, and two headers of its `sharpyuv/` | [libwebp](https://github.com/webmproject/libwebp) 1.6.0 | BSD-3-Clause (`webp/COPYING`, and Google's `PATENTS`) |
| `zlib/` | zlib's `deflate.c` and `trees.c`, with their headers | [zlib](https://github.com/madler/zlib) 1.4, commit `99623ef70973` | Zlib (`zlib/LICENSE`) |

Nothing in them is touched. Of libwebp's encoder, what packs without loss, what packs see-through parts and its slow way with
colors are left out: photos need none of them, and `webp/own.c` answers for those in their place. `webp/src/webp/config.h` is
empty, so that a computer's tests run the same plain C as the P4.
