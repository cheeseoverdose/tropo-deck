# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
cmake_minimum_required(VERSION 3.16)
# The T-Display P4's Wi-Fi and Bluetooth are in a chip of their own: Espressif's parts for that
# (components_p4/README.md) are for its build alone, which names its chip: -D IDF_TARGET=esp32p4 (README.md, Build it)
if("${IDF_TARGET}" STREQUAL "esp32p4")
    set(EXTRA_COMPONENT_DIRS components_p4)
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tropo_deck)
