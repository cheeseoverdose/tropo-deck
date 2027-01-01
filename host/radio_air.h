// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The air between the radios of cable_sim.c (radio_air.c)
#ifndef RADIO_AIR_H
#define RADIO_AIR_H
#include <stdbool.h>
int air_open(int port, const int *to, int n);	// this one's port, and those of the radios that hear it
void air_step(void);				// what has come, what goes
extern double air_loss;				// the share of blocks lost
extern bool air_trace;				// each burst that it sends is said
#endif
