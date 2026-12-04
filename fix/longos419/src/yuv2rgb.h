/* yuv2rgb — planar YUV (8-bit) to 0xFFRRGGBB conversion for the
 * MSE presentation path (streaming G5). Integer BT.709 / BT.601,
 * limited or full range, 4:2:0 / 4:2:2 / 4:4:4 / monochrome, chroma
 * by nearest-neighbour replication (the same philosophy as the
 * paint path's scaler). This file is compiled unchanged into the
 * kernel and into the host reference tool of the o235 test, so the
 * guest's presented pixels can be cross-checked bit-exactly. */
#ifndef YUV2RGB_H
#define YUV2RGB_H

#include "types.h"

#define YUV2RGB_LAYOUT_420 0
#define YUV2RGB_LAYOUT_422 1
#define YUV2RGB_LAYOUT_444 2
#define YUV2RGB_LAYOUT_400 3

#define YUV2RGB_MATRIX_709 0
#define YUV2RGB_MATRIX_601 1

void yuv2rgb_convert(const u8 *yp, u32 ystride,
                     const u8 *up, u32 ustride,
                     const u8 *vp, u32 vstride,
                     u32 w, u32 h,
                     int layout, int matrix, int full_range,
                     u32 *out);

#endif /* YUV2RGB_H */
