# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
cmake_minimum_required(VERSION 3.16)
# The T-Display P4's Wi-Fi and Bluetooth are in a chip of their own: Espressif's parts for that
# (components_p4/README.md) are for its build alone, which names its chip: -D IDF_TARGET=esp32p4 (README.md, Build it)
if("${IDF_TARGET}" STREQUAL "esp32p4")
    # ... and its card may be an SDXC one, 64 GB and up, which is sold formatted exFAT. That takes a copy of ESP-IDF's
    # FAT component with exFAT switched on, and made to get over a write that was cut short: tools/fatfs_exfat.cmake
    # says what and why. The copy is made in the build folder from the ESP-IDF being built with, and a component of the
    # same name there takes the place of ESP-IDF's
    include(${CMAKE_CURRENT_LIST_DIR}/tools/fatfs_exfat.cmake)
    set(tropo_parts ${CMAKE_BINARY_DIR}/tropo_parts)
    tropo_fatfs($ENV{IDF_PATH}/components/fatfs ${tropo_parts})
    set(EXTRA_COMPONENT_DIRS components_p4 ${tropo_parts})
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tropo_deck)
if("${IDF_TARGET}" STREQUAL "esp32p4")
    # A program that can't start isn't made: whether it can is a matter of what is left of the chip's own memory
    idf_build_get_property(tropo_elf EXECUTABLE)
    idf_build_get_property(tropo_python PYTHON)
    idf_build_get_property(tropo_conf SDKCONFIG)
    add_custom_command(TARGET ${tropo_elf} POST_BUILD VERBATIM
        COMMAND ${tropo_python} ${CMAKE_CURRENT_LIST_DIR}/tools/p4_memory.py $<TARGET_FILE:${tropo_elf}> ${tropo_conf})
    # The web browser's engine is a program of its own, under another license: made with this one, and flashed with it into
    # a partition of its own (browser/README.md)
    include(${CMAKE_CURRENT_LIST_DIR}/browser/browser.cmake)
endif()
