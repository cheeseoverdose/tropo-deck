# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
# WebP, for the photos that go through a DM-32UV as data and come that way (main/p4/webp.c). What reads a picture is the browser's
# copy of libwebp (browser/dec/libwebp); what makes one is here, from the same release
set(dec ${CMAKE_CURRENT_LIST_DIR}/../../browser/dec/libwebp)
file(GLOB enc ${CMAKE_CURRENT_LIST_DIR}/src/*/*.c)
set(read)
foreach(f dec/alpha_dec dec/buffer_dec dec/frame_dec dec/idec_dec dec/io_dec dec/quant_dec dec/tree_dec dec/vp8_dec dec/vp8l_dec dec/webp_dec
          dsp/alpha_processing dsp/cpu dsp/dec dsp/dec_clip_tables dsp/filters dsp/lossless dsp/rescaler dsp/upsampling dsp/yuv
          utils/bit_reader_utils utils/color_cache_utils utils/filters_utils utils/huffman_utils utils/palette
          utils/quant_levels_dec_utils utils/random_utils utils/rescaler_utils utils/thread_utils utils/utils)
    list(APPEND read ${dec}/src/${f}.c)
endforeach()
idf_component_register(SRCS ${enc} ${read} own.c INCLUDE_DIRS ${dec}/src PRIV_INCLUDE_DIRS ${CMAKE_CURRENT_LIST_DIR} ${dec})
target_compile_definitions(${COMPONENT_LIB} PRIVATE HAVE_CONFIG_H WEBP_DISABLE_STATS)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -w)
