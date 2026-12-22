# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# Codec2 (README.md here): the speech codec of the T-Deck's voice memos (docs/voice.md). Its sources are unchanged
# and under their own licences (COPYING: LGPL 2.1; the FFT: BSD); this file and port/ are Tropo Deck's build of
# them. Three of its modes are built: 3200, 1300 and 700C.
set(c2 src/codec2.c src/codec2_fft.c src/interp.c src/kiss_fft.c src/kiss_fftr.c src/lpc.c src/lsp.c src/mbest.c
       src/newamp1.c src/nlp.c src/pack.c src/phase.c src/postfilter.c src/quantise.c src/sine.c
       src/codebook.c src/codebookd.c src/codebookge.c src/codebookjmv.c src/codebooknewamp1.c
       src/codebooknewamp1_energy.c)
idf_component_register(SRCS ${c2} port/codec2_port.c INCLUDE_DIRS include PRIV_INCLUDE_DIRS src include/codec2)
# __EMBEDDED__: the codebooks stay in flash and the codec's memory comes from port/codec2_port.c
target_compile_definitions(${COMPONENT_LIB} PRIVATE __EMBEDDED__ CODEC2_MODE_EN_DEFAULT=0 CODEC2_MODE_3200_EN=1
                           CODEC2_MODE_1300_EN=1 CODEC2_MODE_700C_EN=1 "GIT_HASH=\"e39d3f9\"")
# Somebody else's code, built as it is: what the compiler remarks on in it is not Tropo Deck's to change
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-parameter)
