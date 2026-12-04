#include "types.h"

static volatile u32 *fb;
static u64 pitch, width, height;

void console_init(u64 base, u64 p, u64 w, u64 h) {
    fb = (volatile u32 *)(uptr)base;
    pitch = p;
    width = w;
    height = h;
}

void console_clear(u32 color) {
    if (!fb) return;
    u64 stride = pitch / 4;
    for (u64 y = 0; y < height; ++y)
        for (u64 x = 0; x < width; ++x)
            fb[y * stride + x] = color;
}

/* Minimal development text primitive: renders block glyphs deterministically. */
void console_text(u64 x, u64 y, const char *s, u32 color) {
    if (!fb || !s) return;
    u64 stride = pitch / 4;
    while (*s) {
        u8 ch = (u8)*s++;
        for (u64 yy = 0; yy < 8; ++yy) {
            for (u64 xx = 0; xx < 6; ++xx) {
                if (((ch >> ((xx + yy) & 7)) & 1) &&
                    x + xx < width && y + yy < height) {
                    fb[(y + yy) * stride + x + xx] = color;
                }
            }
        }
        x += 7;
    }
}
