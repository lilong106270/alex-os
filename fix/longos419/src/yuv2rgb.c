/* yuv2rgb.c — see yuv2rgb.h. Fixed-point coefficients are the
 * textbook values scaled by 65536:
 *   BT.709: R = Y + 1.793 Cr;  G = Y - 0.213 Cb - 0.533 Cr;
 *           B = Y + 2.115 Cb   (Kr 0.2126, Kb 0.0722)
 *   BT.601: R = Y + 1.596 Cr;  G = Y - 0.392 Cb - 0.813 Cr;
 *           B = Y + 2.017 Cb   (Kr 0.299, Kb 0.114)
 * with Y pre-scaled by 1.164 (limited range, Y-16) or 1.0 (full
 * range, Y as-is). Chroma is always centred on 128. */
#include "yuv2rgb.h"

static int clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

void yuv2rgb_convert(const u8 *yp, u32 ystride,
                     const u8 *up, u32 ustride,
                     const u8 *vp, u32 vstride,
                     u32 w, u32 h,
                     int layout, int matrix, int full_range,
                     u32 *out) {
    /* coefficients x65536: [cy, cr_r, cb_g, cr_g, cb_b] */
    static const int coef[2][5] = {
        { 76284, 117506, -13959, -34933, 138605 },  /* BT.709 */
        { 76284, 104595, -25690, -53281, 132186 },  /* BT.601 */
    };
    const int *c = coef[matrix == YUV2RGB_MATRIX_601 ? 1 : 0];
    const int cy = full_range ? 65536 : c[0];
    const int yoff = full_range ? 0 : 16;
    for (u32 y = 0; y < h; y++) {
        const u8 *yrow = yp + (u64)y * ystride;
        u32 crow = 0;
        if (layout == YUV2RGB_LAYOUT_420) crow = y / 2;
        else if (layout == YUV2RGB_LAYOUT_422) crow = y;
        else if (layout == YUV2RGB_LAYOUT_444) crow = y;
        const u8 *urow = up ? up + (u64)crow * ustride : 0;
        const u8 *vrow = vp ? vp + (u64)crow * vstride : 0;
        for (u32 x = 0; x < w; x++) {
            u32 cx = x;
            if (layout == YUV2RGB_LAYOUT_420 || layout == YUV2RGB_LAYOUT_422)
                cx = x / 2;
            int cb = 0, cr = 0;
            if (layout != YUV2RGB_LAYOUT_400 && urow && vrow) {
                cb = (int)urow[cx] - 128;
                cr = (int)vrow[cx] - 128;
            }
            int yy = (int)yrow[x] - yoff;
            int r = (cy * yy + c[1] * cr + 32768) >> 16;
            int g = (cy * yy + c[2] * cb + c[3] * cr + 32768) >> 16;
            int b = (cy * yy + c[4] * cb + 32768) >> 16;
            out[(u64)y * w + x] = 0xFF000000u |
                ((u32)clip8(r) << 16) | ((u32)clip8(g) << 8) | (u32)clip8(b);
        }
    }
}
