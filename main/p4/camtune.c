// SPDX-License-Identifier: MIT AND Apache-2.0
// Copyright (c) 2026 The Tropo Deck Authors
// SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
//
// The numbers in the three tables and the polynomial are from Espressif's tuning of this sensor
// (github.com/espressif/esp-video-components, esp_cam_sensor/sensors/ov2710/cfg/ov2710_default.json), Apache-2.0.
// Changed from the original: written down as C, and the matrix fades into none in the dark instead of being dropped.
#include "camtune.h"
#include <math.h>

int cam_kelvin(int r, int g, int b)
{
	if (g < 4 || r < 1 || b < 1)
		return 0;
	float d = (float)b / (float)g - 0.1858f;
	if (d < 0.02f)			// hardly any blue: a candle, or a red lamp
		return 2300;
	float n = ((float)r / (float)g - 0.332f) / d;
	n = n < 0.3f ? 0.3f : n > 4.2f ? 4.2f : n;	// past what it was measured for the polynomial goes its own way
	float k = ((-386.34032f * n + 3152.04601f) * n - 8724.64758f) * n + 11215.40517f;
	return (int)(k < 2000 ? 2000 : k > 9000 ? 9000 : k);
}

static const struct { int k; float m[9]; } light[] = {
	{ 2314, { 2.2436f, -0.3347f, -0.9089f, -0.4129f, 1.3144f, 0.0985f, -0.5103f, -2.4895f, 3.9999f } },
	{ 2882, { 2.3116f, -0.4091f, -0.9025f, -0.3807f, 1.5882f, -0.2075f, -0.3175f, -1.8562f, 3.1736f } },
	{ 3372, { 2.0406f, -0.7137f, -0.3269f, -0.3717f, 1.4262f, -0.0544f, -0.4584f, -1.3831f, 2.8415f } },
	{ 3880, { 2.0664f, -0.7524f, -0.3140f, -0.3392f, 1.4362f, -0.0970f, -0.3873f, -1.1604f, 2.5478f } },
	{ 4310, { 2.0606f, -0.7608f, -0.2998f, -0.3150f, 1.4163f, -0.1012f, -0.3664f, -0.9836f, 2.3500f } },
	{ 4679, { 2.1112f, -0.8504f, -0.2608f, -0.2974f, 1.4012f, -0.1038f, -0.3648f, -0.9099f, 2.2747f } },
	{ 5097, { 2.1120f, -0.8299f, -0.2821f, -0.2857f, 1.3992f, -0.1135f, -0.3546f, -0.8452f, 2.1998f } },
	{ 5470, { 2.1563f, -0.8270f, -0.3293f, -0.1982f, 1.3561f, -0.1579f, -0.2078f, -0.9811f, 2.1889f } },
	{ 5780, { 2.0701f, -0.7070f, -0.3631f, -0.2310f, 1.4467f, -0.2157f, -0.2794f, -0.7587f, 2.0380f } },
	{ 6086, { 2.0971f, -0.7310f, -0.3661f, -0.2285f, 1.4374f, -0.2090f, -0.2716f, -0.7361f, 2.0077f } },
	{ 6670, { 2.0822f, -0.5657f, -0.5165f, -0.2036f, 1.4696f, -0.2661f, -0.1613f, -0.8585f, 2.0198f } },
	{ 7200, { 2.0217f, -0.4805f, -0.5412f, -0.2007f, 1.5016f, -0.3009f, -0.1587f, -0.7368f, 1.8955f } },
	{ 7847, { 2.0876f, -0.5671f, -0.5205f, -0.1967f, 1.4737f, -0.2770f, -0.1638f, -0.7154f, 1.8792f } },
};
#define LIGHTS ((int)(sizeof(light) / sizeof(light[0])))
#define DARK 28				// the brightness under which the tuning uses no matrix

void cam_matrix(int k, int luma, float m[3][3])
{
	if (!k)
		k = 5500;		// daylight
	int i = 0;
	while (i < LIGHTS - 2 && k > light[i + 1].k)
		i++;
	float f = (float)(k - light[i].k) / (float)(light[i + 1].k - light[i].k);
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	float full = luma >= DARK + 8 ? 1.0f : luma <= DARK - 8 ? 0.0f : (float)(luma - DARK + 8) / 16.0f;
	for (int j = 0; j < 9; j++) {
		float v = light[i].m[j] + (light[i + 1].m[j] - light[i].m[j]) * f, none = j % 4 == 0 ? 1.0f : 0.0f;
		v = none + (v - none) * full;
		m[j / 3][j % 3] = v > 3.99f ? 3.99f : v < -3.99f ? -3.99f : v;	// what the image processor can hold
	}
}

void cam_curve(int luma, uint8_t x[16], uint8_t y[16])
{
	// 0.51 in the dark, 0.56 in the light. The points stand closer where the curve bends, each a power of two after the
	// one before, as the image processor wants them
	static const uint8_t at[16] = { 8, 16, 24, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 255 };
	float g = luma <= 31 ? 0.51f : luma >= 132 ? 0.56f : luma <= 75 ? 0.51f + 0.02f * (float)(luma - 31) / 44.0f :
		0.53f + 0.03f * (float)(luma - 75) / 57.0f;
	for (int i = 0; i < 16; i++) {
		x[i] = at[i];
		y[i] = (uint8_t)(255.0f * powf((float)at[i] / 255.0f, g) + 0.5f);
	}
}

const cam_detail_t *cam_detail(int gain)
{
	static const cam_detail_t t[] = {
		{ 1, 3, { 1, 3, 1, 3, 5, 3, 1, 3, 1 }, 16, 3, 85, 94, { 1, 2, 1, 2, 2, 2, 1, 2, 1 } },
		{ 17, 3, { 1, 2, 1, 2, 4, 2, 1, 2, 1 }, 15, 4, 85, 78, { 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
		{ 49, 4, { 1, 2, 1, 2, 4, 2, 1, 2, 1 }, 15, 4, 62, 69, { 1, 2, 1, 2, 1, 2, 1, 2, 1 } },
		{ 560, 6, { 1, 3, 1, 3, 4, 3, 1, 3, 1 }, 10, 3, 62, 53, { 1, 1, 1, 1, 2, 1, 1, 1, 1 } },
	};
	int i = 3;
	while (i > 0 && gain < t[i].gain)
		i--;
	return &t[i];
}
