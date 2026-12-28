// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// What the encoder would call for a picture with see-through parts, for one packed without loss, and for its slowest way with colours:
// photos have neither of the first, and don't need the last, so that half of libwebp is left out
#include "src/enc/vp8i_enc.h"
#include "src/enc/vp8li_enc.h"
#include "sharpyuv/sharpyuv.h"
#include "sharpyuv/sharpyuv_csp.h"

void VP8EncInitAlpha(VP8Encoder *const enc)
{
	enc->has_alpha = 0;
	enc->alpha_data = NULL;
	enc->alpha_data_size = 0;
}
int VP8EncStartAlpha(VP8Encoder *const enc) { (void)enc; return 1; }
int VP8EncFinishAlpha(VP8Encoder *const enc) { (void)enc; return 1; }
int VP8EncDeleteAlpha(VP8Encoder *const enc) { (void)enc; return 1; }
void WebPCleanupTransparentArea(WebPPicture *pic) { (void)pic; }
void WebPReplaceTransparentPixels(WebPPicture *const pic, uint32_t color) { (void)pic, (void)color; }
int VP8LEncodeImage(const WebPConfig *const config, const WebPPicture *const picture)
{
	(void)config;
	return WebPEncodingSetError(picture, VP8_ENC_ERROR_INVALID_CONFIGURATION);
}

void SharpYuvInit(VP8CPUInfo cpu_info_func) { (void)cpu_info_func; }
const SharpYuvConversionMatrix *SharpYuvGetConversionMatrix(SharpYuvMatrixType matrix_type)
{
	(void)matrix_type;
	return NULL;
}
int SharpYuvConvert(const void *r, const void *g, const void *b, int rgb_step, int rgb_stride, int rgb_bit_depth, void *y, int y_stride, void *u,
		    int u_stride, void *v, int v_stride, int yuv_bit_depth, int width, int height, const SharpYuvConversionMatrix *yuv_matrix)
{
	(void)r, (void)g, (void)b, (void)rgb_step, (void)rgb_stride, (void)rgb_bit_depth, (void)y, (void)y_stride, (void)u, (void)u_stride, (void)v;
	(void)v_stride, (void)yuv_bit_depth, (void)width, (void)height, (void)yuv_matrix;
	return 0;
}
