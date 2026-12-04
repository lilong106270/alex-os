/* lxseat - L1 LX example application.
 *
 * A Linux-personality GUI app built with the LX SDK
 * (tools/sdk/lx): it opens a Seat API window (memfd frame +
 * PRESENT), animates a marker block with REFRESH, and consumes
 * pointer/keyboard input with SEAT_POLL. It is packaged with
 * alexos-pack as an lx-loader registry app (see MANIFEST.TXT)
 * and walks the same install / register / launch / remove
 * journey as a native app.
 *
 * Observable behaviour (stdout markers, one per line):
 *   LXSEAT PRESENT win=<handle>   window is up
 *   LXSEAT REFRESH n=<k>          frame k pushed (2 s cadence
 *                                 plus one per content click)
 *   LXSEAT CLICK px=<x> py=<y>    primary button pressed inside
 *                                 the content area; also flips
 *                                 the colour scheme
 *   LXSEAT KEY code=<n>           a seat key press arrived
 *   LXSEAT BYE                    Q pressed - clean exit
 *   LXSEAT WINDOW-GONE            the WM closed the window
 *                                 (POLL/REFRESH turned EINVAL)
 * Exit code is 0 on BYE and WINDOW-GONE.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include "alexos-seat.h"

#define W 320
#define H 200
#define WIN_X 120
#define WIN_Y 90
#define TITLE_H 24

static void log_line(const char *s) {
    write(1, s, strlen(s));
    write(1, "\n", 1);
}

static void draw(uint32_t *fb, int phase, int tick) {
    static const uint32_t cols[2][2] = {
        { 0x00C02020u, 0x0020A040u },   /* phase 0: red | green */
        { 0x002040C0u, 0x00C0C020u },   /* phase 1: blue | yellow */
    };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            fb[y * W + x] = cols[phase][x >= W / 2];
    /* white border */
    for (int x = 0; x < W; x++) { fb[x] = 0x00FFFFFFu; fb[(H - 1) * W + x] = 0x00FFFFFFu; }
    for (int y = 0; y < H; y++) { fb[y * W] = 0x00FFFFFFu; fb[y * W + W - 1] = 0x00FFFFFFu; }
    /* moving 16x16 white block along the top inside edge */
    int bx = 8 + (tick * 8) % (W - 40);
    for (int y = 8; y < 24; y++)
        for (int x = bx; x < bx + 16; x++)
            fb[y * W + x] = 0x00FFFFFFu;
}

int main(void) {
    uint32_t *fb = 0;
    int fd = alexos_seat_open(W, H, &fb);
    if (fd < 0) { log_line("LXSEAT FAIL seat_open"); return 1; }
    draw(fb, 0, 0);
    long win = alexos_seat_present(fd, W, H, WIN_X, WIN_Y, "LXSEAT");
    if (win < 0) { log_line("LXSEAT FAIL present"); return 1; }
    { char b[64]; snprintf(b, sizeof b, "LXSEAT PRESENT win=%ld", win); log_line(b); }

    int phase = 0, refreshes = 0, last_buttons = 0;
    for (long iter = 0; iter < 12000; iter++) {   /* ~10 min cap */
        struct alexos_seat_poll sp;
        long n = alexos_seat_poll(fd, &sp);
        if (n < 0) { log_line("LXSEAT WINDOW-GONE"); return 0; }
        for (uint32_t i = 0; i < sp.nkeys; i++) {
            char b[64];
            snprintf(b, sizeof b, "LXSEAT KEY code=%u", sp.keys[i].code);
            log_line(b);
            if (sp.keys[i].code == ALEXOS_KEY_Q) { log_line("LXSEAT BYE"); return 0; }
        }
        int btn = (int)(sp.buttons & 1u);
        if (btn && !last_buttons &&
            sp.px >= WIN_X && sp.px < WIN_X + W &&
            sp.py >= WIN_Y + TITLE_H && sp.py < WIN_Y + TITLE_H + H) {
            char b[64];
            snprintf(b, sizeof b, "LXSEAT CLICK px=%u py=%u", sp.px, sp.py);
            log_line(b);
            phase ^= 1;
            draw(fb, phase, (int)iter / 40);
            if (alexos_seat_refresh(fd) < 0) { log_line("LXSEAT WINDOW-GONE"); return 0; }
            { char r[64]; snprintf(r, sizeof r, "LXSEAT REFRESH n=%d", ++refreshes); log_line(r); }
        }
        last_buttons = btn;
        if (iter % 40 == 39) {   /* ~2 s animation cadence */
            draw(fb, phase, (int)iter / 40);
            if (alexos_seat_refresh(fd) < 0) { log_line("LXSEAT WINDOW-GONE"); return 0; }
            { char r[64]; snprintf(r, sizeof r, "LXSEAT REFRESH n=%d", ++refreshes); log_line(r); }
        }
        usleep(50000);
    }
    log_line("LXSEAT TIMEOUT-EXIT");
    return 0;
}
