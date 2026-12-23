<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# ESP-Hosted, for the T-Display P4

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
