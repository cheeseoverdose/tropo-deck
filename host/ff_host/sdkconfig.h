// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// ESP-IDF's FatFs built on a computer, for host/test_card.c: what the T-Display P4's build sets of it
// (sdkconfig.defaults.tdp4, and ESP-IDF's own defaults for the rest), so that the tests read and write cards with
// the code and the settings the radio has. The Makefile takes FatFs from the ESP-IDF at IDF_PATH and makes the copy
// of it the firmware is built with (../tools/fatfs_exfat.cmake).
#ifndef SDKCONFIG_H
#define SDKCONFIG_H

#define CONFIG_FATFS_VOLUME_COUNT 2
#define CONFIG_FATFS_LFN_HEAP 1
#define CONFIG_FATFS_SECTOR_4096 1
#define CONFIG_FATFS_CODEPAGE_437 1
#define CONFIG_FATFS_CODEPAGE 437
#define CONFIG_FATFS_MAX_LFN 255
#define CONFIG_FATFS_API_ENCODING_ANSI_OEM 1
#define CONFIG_FATFS_FS_LOCK 0
#define CONFIG_FATFS_TIMEOUT_MS 10000
#define CONFIG_FATFS_PER_FILE_CACHE 1
#define CONFIG_FATFS_USE_FASTSEEK 1
#define CONFIG_FATFS_USE_STRFUNC_NONE 1
#define CONFIG_FATFS_FAST_SEEK_BUFFER_SIZE 64
#define CONFIG_FATFS_USE_LABEL 1
#define CONFIG_FATFS_DONT_TRUST_FREE_CLUSTER_CNT 0
#define CONFIG_FATFS_DONT_TRUST_LAST_ALLOC 0
#define CONFIG_WL_SECTOR_SIZE 4096

#endif
