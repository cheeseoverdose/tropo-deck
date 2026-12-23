// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The colors of the T-Display P4's camera: from what its sensor (an OV2710) says of the light, how the ESP32-P4's image
// processor is to be set. The sensor finds the exposure and the white balance by itself; what is left is that its red,
// green and blue aren't the screen's, by an amount that goes with the light, and that a picture is stored brighter in
// the dark parts than light is. Plain arithmetic: nothing here knows of either chip, and it runs in the host tests.
//
// The figures (the light's color from the sensor's averages, a matrix for each, the curve, the noise filter and the
// sharpening by gain) are Espressif's own tuning for this sensor, from ov2710_default.json in esp-video-components,
// Apache-2.0 (see camtune.c).
#ifndef CAMTUNE_H
#define CAMTUNE_H

#include <stdbool.h>
#include <stdint.h>

// The light's color, in kelvin, from the sensor's averages of the whole picture before it balances them. 0: too dark, or
// too odd, to tell
int cam_kelvin(int r, int g, int b);
// The sensor's red, green and blue (balanced) to the screen's. luma: how bright the picture is, 0 to 255, for in the
// dark the matrix would only make the noise colored
void cam_matrix(int kelvin, int luma, float m[3][3]);
// The curve from light to a stored value, as the 16 points the image processor takes: x[15] is 255
void cam_curve(int luma, uint8_t x[16], uint8_t y[16]);

// How much noise is taken off and how much is sharpened, by how far the sensor has turned itself up (1: not at all)
typedef struct {
	uint16_t gain;			// from this gain up
	uint8_t noise, noise_w[9];	// the noise filter's strength, 2 to 20, and its weights
	uint8_t hi, lo;			// the sharpener: an edge over hi is a strong one, under lo it is noise
	uint8_t strong32, weak32;	// ... and how much is added for a strong and a weak one, in 1/32
	uint8_t edge_w[9];
} cam_detail_t;
const cam_detail_t *cam_detail(int gain);

#endif
