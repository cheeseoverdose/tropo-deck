# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
#
# One firmware for each board (main/Kconfig.projbuild): the services, the radio and the link are shared; each board has
# its own hardware layer and screens. The requirements are the same for all, as ESP-IDF reads them before it reads
# the board choice.
# web.c and companion.c: the radio's own Wi-Fi and the companion app's page on it (docs/companion.md), on both
# labels.c: the names over the map, off the card (docs/maps.md)
# print.c: the topo map's words and lines made to be read on a small screen
# sky.c: the satellites that the GPS hears, for the page of them
# still.c: whether the radio goes anywhere, as a GPS that sits still says that it does
# wspr.c and wspr_svc.c: the WSPR beacon (docs/wspr.md); cw.c: CW (docs/cw.md)
# net.c and net_sta.c: a Wi-Fi that is there already, for Tropo Chat (docs/chat.md): chat.c is its board, chatnet.c its sockets, and
# chatting.c and letters.c what the screens say of it
# hw_prog.c: the flash's room for a second program; renew.c: new firmware from a tablet goes there (docs/cable.md)
# voice.c: voice memos (docs/voice.md) on the board with a microphone and a speaker, the T-Deck; components/codec2
# is the speech codec they are packed with
set(shared radio.c tnb_glue.c app_common.c gps.c sky.c still.c aprs_svc.c inbox.c companion.c web.c wspr.c wspr_svc.c cw.c
           net.c net_sta.c chat.c chatnet.c chatting.c letters.c hw_prog.c)
if(CONFIG_KD_BOARD_TBEAM1W)
    # The T-Beam 1W: the 128 x 64 OLED and two buttons, a breadcrumb map, settings on the buttons or over its own Wi-Fi
    set(board tbeam/tb_main.c tbeam/hw_tbeam1w.c tbeam/sh1106.c tbeam/oled.c tbeam/tb_ui.c tbeam/tb_screens.c tbeam/tb_gps.c tbeam/tb_edit.c
              tbeam/tb_settings.c tbeam/tb_json.c tbeam/tb_web.c tbeam/tb_chat.c)
    set(embed tbeam/settings.html companion.html)
    set(board_def KD_TBEAM1W=1)
elseif(CONFIG_KD_BOARD_SUPREME)
    # The T-Beam Supreme with the 868/915 MHz radio: the 1W's screens on another board. cable.c: what a tablet or a
    # computer on its USB socket asks of it, or a tablet by Bluetooth (docs/cable.md)
    set(board cable.c cable_usb.c cable_ble.c bt.c renew.c tbeam/tb_main.c tbeam/hw_supreme.c tbeam/ublox.c tbeam/sh1106.c tbeam/oled.c tbeam/tb_ui.c tbeam/tb_screens.c tbeam/tb_gps.c
              tbeam/tb_edit.c tbeam/tb_settings.c tbeam/tb_json.c tbeam/tb_web.c tbeam/tb_chat.c)
    set(embed tbeam/settings.html companion.html)
    set(board_def KD_TBEAM1W=1 KD_SUPREME=1)
elseif(CONFIG_KD_BOARD_RELAY)
    # The T3-S3 with the 868/915 MHz radio, as a relay (docs/t3-s3-relay.md): a T-Beam's small screen and settings, pages of its own for its
    # one button, and a Wi-Fi of its own that stays on, beside the one it may be on (relay/). It has no phone app, WSPR, GPS or Bluetooth
    list(REMOVE_ITEM shared web.c wspr_svc.c chatting.c)
    set(board cable.c cable_usb.c renew.c tbeam/oled.c tbeam/sh1106.c tbeam/tb_settings.c tbeam/tb_json.c relay/hw_t3s3.c relay/relay.c
              relay/rl_main.c relay/rl_screens.c relay/rl_wifi.c)
    set(embed relay/relay.html)
    set(board_def KD_TBEAM1W=1 KD_RELAY=1)
    # (Tropo Chat's packets for everybody go out on both networks: relay/rl_wifi.c)
    set_source_files_properties(chatnet.c PROPERTIES COMPILE_DEFINITIONS "lwip_sendto=relay_sendto")
else()
    # kestrel*.c: a Kestrel DROP over Bluetooth (docs/bluetooth.md). bt.c: the one Bluetooth stack under that and under cable_ble.c
    # scr_chat.c: Tropo Chat's pages; pics.c, picture.c and jpg*.c: the photos on it
    # cable.c, cable_usb.c, cable_ble.c, scr_tablet.c, json.c: what a tablet or a computer on its USB socket asks of it, or a tablet by
    # Bluetooth (docs/cable.md)
    set(board app_main.c hw_tdeck.c cardkind.c tiles.c print.c labels.c scr_map.c scr_main.c scr_extra.c kestrel.c kestrel_parse.c kestrel_nimble.c
              scr_gps.c scr_chat.c pics.c picture.c jpgdec.c jpgenc.c voice.c cable.c cable_usb.c cable_ble.c bt.c renew.c scr_tablet.c json.c ui/gfx.c ui/ui.c)
    set(embed companion.html)
    set(board_def KD_TBEAM1W=0)
endif()

idf_component_register(
    SRCS ${shared} ${board}
    INCLUDE_DIRS . ui tbeam relay
    EMBED_TXTFILES ${embed}
    REQUIRES tlink tnb esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_uart esp_driver_i2s
             esp_driver_sdspi esp_adc esp_timer fatfs nvs_flash sdmmc esp_partition app_update spi_flash esp_rom vfs log wear_levelling
             bt esp_hw_support esp_driver_usb_serial_jtag esp_app_format esp_wifi esp_netif esp_event esp_http_server lwip json tjpgd codec2)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation)
target_compile_definitions(${COMPONENT_LIB} PRIVATE ${board_def})
