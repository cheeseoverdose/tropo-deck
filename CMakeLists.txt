# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
cmake_minimum_required(VERSION 3.16)
# The T-Deck's card has its maps on it, and one of 64 GB and up is sold formatted exFAT. That takes a copy of ESP-IDF's FAT component with
# exFAT switched on, and made to get over a write that was cut short: tools/fatfs_exfat.cmake says what and why. The copy is made in the
# build folder from the ESP-IDF being built with, and a component of the same name there takes the place of ESP-IDF's. (The T-Beams and the
# relay keep no maps on a card, and are built with ESP-IDF's own)
if(NOT "${SDKCONFIG_DEFAULTS}" MATCHES "tbeam1w|supreme|relay")
    include(${CMAKE_CURRENT_LIST_DIR}/tools/fatfs_exfat.cmake)
    set(tropo_parts ${CMAKE_BINARY_DIR}/tropo_parts)
    tropo_fatfs($ENV{IDF_PATH}/components/fatfs ${tropo_parts})
    set(EXTRA_COMPONENT_DIRS ${tropo_parts})
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tropo_deck)
