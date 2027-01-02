# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
#
# One firmware for each board (main/Kconfig.projbuild): the services, the radio and the link are shared; each board has
# its own hardware layer and screens. The requirements go by the chip, as ESP-IDF reads them before it reads the board
# choice: the ESP32-S3 of the T-Deck and the T-Beams, or the ESP32-P4 of the T-Display P4.
# web.c and companion.c: the radio's own Wi-Fi and the companion app's page on it (docs/companion.md), on both
# wspr.c and wspr_svc.c: the WSPR beacon (docs/wspr.md); cw.c: CW (docs/cw.md)
# voice.c: voice memos (docs/voice.md) on the boards with a microphone and a speaker, the T-Deck and the T-Display P4;
# components/codec2 is the speech codec they are packed with
set(shared radio.c tnb_glue.c app_common.c gps.c aprs_svc.c inbox.c companion.c web.c wspr.c wspr_svc.c cw.c)
if(CONFIG_KD_BOARD_TBEAM1W)
    # The T-Beam 1W: the 128 x 64 OLED and two buttons, a breadcrumb map, settings on the buttons or over its own Wi-Fi
    set(board tbeam/tb_main.c tbeam/hw_tbeam1w.c tbeam/sh1106.c tbeam/oled.c tbeam/tb_ui.c tbeam/tb_screens.c tbeam/tb_edit.c
              tbeam/tb_settings.c tbeam/tb_json.c tbeam/tb_web.c)
    set(embed tbeam/settings.html companion.html)
    set(board_def KD_TBEAM1W=1)
elseif(CONFIG_KD_BOARD_TDP4)
    # The T-Display P4: the 540 x 1168 touch screen (p4/), a map moved with a finger, a keyboard on the screen or LilyGO's
    # own (p4/kbd.c), and what the T-Deck has: voice memos, the Kestrel, the phone app. And its camera, and the sea floor in
    # 3D (p4/deep.c, the page p4/sea3d.c, and what draws the ground, p4/relief.c). Its apps (p4/launch.c): the complete one,
    # and one each for the radio inside, for where you are, and for a DM-32UV on its USB socket (dm32*.c, p4/dmscr.c).
    # And one for the web (p4/web*.c, p4/httpc.c): the program that makes the pages is not in this one (browser/README.md)
    set(board p4/p4_main.c p4/hw_p4.c p4/hw_p4_lcd.c p4/hw_p4_touch.c p4/hw_p4_audio.c p4/hw_p4_motion.c p4/hw_p4_c6.c p4/hw_p4_wifi.c
              p4/hw_p4_cam.c p4/hw_p4_power.c p4/hw_p4_sd.c p4/sdcard.c
              p4/draw.c p4/ui.c p4/keys.c p4/home.c p4/map.c p4/tcache.c p4/nav.c p4/compass.c p4/msgs.c p4/stations.c
              p4/settings.c p4/cwscr.c p4/keyer.c p4/apps.c p4/wifi.c p4/phone.c p4/qr.c p4/battery.c
              p4/camscr.c p4/sstvscr.c p4/photo.c p4/picture.c p4/jpgenc.c p4/jpgdec.c p4/camtune.c p4/sstv.c p4/webp.c p4/pack.c
              p4/launch.c p4/dmscr.c p4/dmair.c p4/tvcard.c p4/dmkeep.c p4/dmtrk.c p4/dmdays.c p4/dmsat.c p4/dmpkt.c p4/kiss.c p4/dmheard.c p4/dmmemo.c p4/dmdata.c p4/dmmail.c p4/dmmailscr.c p4/dmcps.c p4/dmcpsscr.c p4/dmfw.c p4/dmfwscr.c p4/dmtopo.c p4/sha256.c p4/cplug.c p4/hrcodec.c p4/maillink.c p4/mailfmt.c p4/json.c p4/ddbox.c p4/dmrdata.c p4/linkdata.c p4/pkt.c p4/pkmemo.c p4/sats.c p4/satcalc.c p4/tides.c p4/tidecalc.c p4/tvrx.c p4/hw_p4_usb.c
              dm32.c dm32_tv.c dm32_say.c dm32_trk.c dm32_sat.c dm32_pkt.c dm32_dgram.c dm32_70cm.c dm32_power.c dm32_cps.c dm32_topo.c dm32_fw.c dm32_boot.c dm32_link.c
              p4/deep.c p4/sea3d.c p4/relief.c p4/rows.c p4/rows_p4.S p4/squares.c p4/sqpack.c p4/held.c
              sky.c p4/gpsscr.c
              p4/kbd.c p4/hw_p4_kb.c p4/ds3231.c
              p4/starfix.c p4/starscr.c
              cable.c p4/tablet.c p4/hw_p4_cable.c
              p4/chatscr.c chat.c chatnet.c
              p4/webscr.c p4/webtask.c p4/webkeep.c p4/webload.c p4/webnet.c p4/webwire.c p4/httpc.c ../browser/api/webfix.c
              tiles.c names.c kestrel.c kestrel_parse.c kestrel_nimble.c voice.c)
    set(embed companion.html)
    set(board_def KD_TBEAM1W=0 KD_TDP4=1)
    set(board_include ../browser/api)
    set(board_memory p4/memory.lf)	# what of it is kept outside the chip
elseif(CONFIG_KD_BOARD_SUPREME)
    # The T-Beam Supreme with the 868/915 MHz radio: the 1W's screens on another board. cable.c: what a tablet or a
    # computer on its USB socket asks of it (docs/cable.md)
    set(board cable.c cable_usb.c tbeam/tb_main.c tbeam/hw_supreme.c tbeam/ublox.c tbeam/sh1106.c tbeam/oled.c tbeam/tb_ui.c tbeam/tb_screens.c
              tbeam/tb_edit.c tbeam/tb_settings.c tbeam/tb_json.c tbeam/tb_web.c)
    set(embed tbeam/settings.html companion.html)
    set(board_def KD_TBEAM1W=1 KD_SUPREME=1)
else()
    # kestrel*.c: a Kestrel DROP over Bluetooth (docs/bluetooth.md), the T-Deck's only Bluetooth device
    set(board app_main.c hw_tdeck.c tiles.c names.c scr_map.c scr_main.c scr_extra.c kestrel.c kestrel_parse.c
              kestrel_nimble.c voice.c ui/gfx.c ui/ui.c)
    set(embed companion.html)
    set(board_def KD_TBEAM1W=0)
endif()

idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp32p4")
    set(chip_requires esp_driver_sdmmc esp_driver_ledc esp_lcd esp_psram esp_hosted
                      esp_driver_cam esp_driver_isp esp_driver_ppa esp_pm esp_mm mbedtls
                      usb usb_host_cdc_acm usb_host_ch34x_vcp usb_host_cp210x_vcp usb_host_ftdi_vcp webp zlib)
else()
    set(chip_requires esp_driver_sdspi esp_driver_usb_serial_jtag)
endif()

idf_component_register(
    SRCS ${shared} ${board}
    INCLUDE_DIRS . ui tbeam ${board_include}
    EMBED_TXTFILES ${embed}
    LDFRAGMENTS ${board_memory}
    REQUIRES tlink tnb esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_uart esp_driver_i2s
             ${chip_requires} esp_adc esp_timer fatfs nvs_flash sdmmc esp_partition esp_rom vfs log wear_levelling
             bt esp_hw_support esp_app_format esp_wifi esp_netif esp_event esp_http_server lwip json tjpgd codec2)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation)
target_compile_definitions(${COMPONENT_LIB} PRIVATE ${board_def})
if(CONFIG_KD_BOARD_TDP4)
    # Star fix is built small: its pages have no hurry, and of its sums only some have (p4/starfix.c says which)
    set_source_files_properties(p4/starscr.c p4/starfix.c PROPERTIES COMPILE_OPTIONS -Os)
    # What the browser's engine does wrong in its own code is its own affair: it is closed, and the rest goes on (p4/webload.c)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xt_unhandled_exception")
    # The screen's driver has its frames' memory from the screen's own part of this program (p4/hw_p4_lcd.c), not from the heap
    idf_component_get_property(lcd_lib esp_lcd COMPONENT_LIB)
    target_compile_definitions(${lcd_lib} PRIVATE heap_caps_calloc=p4_lcd_calloc free=p4_lcd_free)
    # The number it says it is, on About and the start screen: its release's, where that is being built
    # (.github/workflows/build.yml)
    idf_build_get_property(project_dir PROJECT_DIR)
    if(EXISTS "${project_dir}/number.txt")
        file(STRINGS "${project_dir}/number.txt" number LIMIT_COUNT 1)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE "APP_VERSION=\"${number}\"")
    endif()
endif()
