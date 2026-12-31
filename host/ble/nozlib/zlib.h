/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 The Tropo Deck Authors */
/* As much of zlib as main/tiles.c names on a computer, for the T-Deck in the Bluetooth simulator (build.sh): that is a 32-bit program, has no
   maps, and so needs no 32-bit zlib. uncompress() is in ../../cable_sim.c, and unpacks nothing. */
#ifndef ZLIB_H
#define ZLIB_H
typedef unsigned char Bytef;
typedef unsigned long uLong, uLongf;
#define Z_OK 0
#define Z_DATA_ERROR (-3)
int uncompress(Bytef *to, uLongf *n, const Bytef *from, uLong len);
#endif
