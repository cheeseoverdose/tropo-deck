# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
# zlib, for the files and the mail that go through a DM-32UV packed (main/p4/pack.c). What unpacks is the browser's copy of it
# (browser/dec/zlib); what packs is here, from the same release
set(z ${CMAKE_CURRENT_LIST_DIR}/../../browser/dec/zlib)
idf_component_register(SRCS deflate.c trees.c ${z}/inflate.c ${z}/inftrees.c ${z}/inffast.c ${z}/adler32.c ${z}/crc32.c ${z}/zutil.c
                       INCLUDE_DIRS ${z} PRIV_INCLUDE_DIRS ${CMAKE_CURRENT_LIST_DIR})
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -w)
