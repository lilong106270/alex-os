#define IMG_HOST 1
#include "../src/img.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc(n);
    if (fread(buf, 1, n, f) != (size_t)n) return 2;
    fclose(f);
    img_t im;
    if (!img_decode(buf, (u32)n, &im)) { printf("DECODE-FAIL\n"); return 1; }
    printf("%d %d\n", im.w, im.h);
    for (int y = 0; y < im.h; y++) {
        for (int x = 0; x < im.w; x++) {
            u32 p = im.px[y * im.w + x];
            printf("%02x%02x%02x%02x ", (p >> 24) & 255, (p >> 16) & 255, (p >> 8) & 255, p & 255);
        }
        printf("\n");
    }
    return 0;
}
