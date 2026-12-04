/* o235 host reference (streaming G5): convert ffmpeg-decoded
 * planar YUV frames to RGB with the kernel's own src/yuv2rgb.c and
 * print the FNV-1a32 of every frame's RGB buffer — the same hash
 * the guest prints for the vid front buffer in [MSEP] present
 * (FNV-1a 32 over w*h*4 bytes of 0xFFRRGGBB words, the [VID]
 * convention). ffmpeg's rawvideo output for these sizes is
 * tightly packed planes (verified byte-exact against w*h*3/2).
 *
 * usage: yuvhost <file.yuv> <w> <h> <layout> <matrix> <full 0/1>
 *                [dumpidx dumpfile.rgb]
 * layout/matrix take the src/yuv2rgb.h constants. Optionally dumps
 * one frame's RGB words (native u32) to a file for screendump
 * cross-checks. */
#include <stdio.h>
#include <stdlib.h>
#include "yuv2rgb.h"

static unsigned fnv1a32(const unsigned char *p, size_t n) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: yuvhost <yuv> <w> <h> <layout> <matrix> <full> [dumpidx dumpfile]\n");
        return 2;
    }
    const char *path = argv[1];
    int w = atoi(argv[2]), h = atoi(argv[3]);
    int layout = atoi(argv[4]), matrix = atoi(argv[5]), full = atoi(argv[6]);
    int dumpidx = argc > 8 ? atoi(argv[7]) : -1;
    const char *dumppath = argc > 8 ? argv[8] : 0;

    size_t ysz = (size_t)w * h, csz;
    int cw, chh;
    if (layout == YUV2RGB_LAYOUT_420) { cw = w / 2; chh = h / 2; }
    else if (layout == YUV2RGB_LAYOUT_422) { cw = w / 2; chh = h; }
    else if (layout == YUV2RGB_LAYOUT_444) { cw = w; chh = h; }
    else { cw = 0; chh = 0; }
    csz = (size_t)cw * chh;
    size_t fsz = ysz + 2 * csz;

    FILE *f = fopen(path, "rb");
    if (!f) { perror("open"); return 1; }
    fseek(f, 0, SEEK_END);
    long total = ftell(f);
    fseek(f, 0, SEEK_SET);
    long nfr = total / (long)fsz;

    unsigned char *fr = (unsigned char *)malloc(fsz);
    unsigned *out = (unsigned *)malloc(ysz * 4);
    if (!fr || !out) return 1;
    for (long i = 0; i < nfr; i++) {
        if (fread(fr, 1, fsz, f) != fsz) break;
        yuv2rgb_convert(fr, (unsigned)w, fr + ysz, (unsigned)cw,
                        fr + ysz + csz, (unsigned)cw,
                        (unsigned)w, (unsigned)h, layout, matrix, full, out);
        printf("FRAME %ld sha=%08x\n", i, fnv1a32((unsigned char *)out, ysz * 4));
        if (i == dumpidx && dumppath) {
            FILE *d = fopen(dumppath, "wb");
            if (d) { fwrite(out, 4, ysz, d); fclose(d); }
        }
    }
    fclose(f);
    return 0;
}
