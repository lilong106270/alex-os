/* sbxrend minimal (Stage 2): proves the LX channel + pixel present.
 * The host installs fd 3 = SBX socket, fd 4/5 = pixel memfds
 * (800x400 u32, MAP_SHARED). This program:
 *   - mmaps both memfds, fills A/B with distinct test colors
 *     (R==B so the framebuffer swz() is identity and the host's
 *     console_get_pixel readback is exact),
 *   - sends HELLO {ver=1, 800, 400, fmt=0},
 *   - on each TICK sends a pixel PRESENT, alternating buffers.
 * DOC and other frames are ignored (logged once each, by type).
 * PRESENT logging is降频'd: first frame, then every 30th.
 * Stdout/stderr go to the tty (serial) for harness markers. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include "sbx_ipc.h"

#define SBX_FD 3
#define PXA_FD 4
#define PXB_FD 5
#define PW 800
#define PH 400
/* R==B so swz() is identity and the host readback is exact. */
#define COL_A 0x00123412u
#define COL_B 0x00567856u

static u32 *pxa, *pxb;
static u32 gen = 0;
static u32 present_n = 0;
static u8 txbuf[512];
static u8 rxbuf[8192];
static u8 payload_buf[SBX_MAX_PAYLOAD + 1024];
static sbx_dec_t dec;

static void send_all(const u8 *p, u32 n) {
    u32 off = 0;
    while (off < n) {
        ssize_t r = send(SBX_FD, p + off, n - off, 0);
        if (r > 0) { off += (u32)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        usleep(10000);
    }
}

static void send_frame(u32 type, const u8 *pl, u32 plen) {
    u32 n = sbx_frame_encode(txbuf, sizeof(txbuf), type, gen, pl, plen);
    if (!n) { printf("[REND] ENCODE-FAIL type=%u\n", type); fflush(stdout); return; }
    send_all(txbuf, n);
}

static void send_present(void) {
    u8 pl[SBX_PRESENT_PX_HDR];
    sbx_w_t w;
    u32 which = (gen & 1u);
    gen++;
    present_n++;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, gen);
    sbx_w_u32(&w, which);
    sbx_w_u32(&w, PW);
    sbx_w_u32(&w, PH);
    sbx_w_u32(&w, 0); /* scroll_lines */
    sbx_w_u32(&w, 0); /* find_nmatch */
    sbx_w_u32(&w, 0); /* find_idx */
    sbx_w_u32(&w, 0); /* find_total */
    sbx_w_u32(&w, 0); /* n_vid */
    if (w.err) { printf("[REND] PRESENT-ENCODE-FAIL\n"); fflush(stdout); return; }
    send_frame(SBX_PRESENT, pl, sizeof(pl));
    if (present_n == 1 || (present_n % 30) == 0)
        printf("[REND] PRESENT gen=%u which=%u\n", gen, which);
    fflush(stdout);
}

static void send_hello(void) {
    u8 pl[16];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, 1); /* ver */
    sbx_w_u32(&w, PW);
    sbx_w_u32(&w, PH);
    sbx_w_u32(&w, 0); /* fmt: XRGB8888 logical */
    send_frame(SBX_HELLO, pl, sizeof(pl));
    printf("[REND] HELLO 800x400\n");
    fflush(stdout);
}

static void fill_px(u32 *px, u32 color) {
    u32 i;
    for (i = 0; i < PW * PH; i++) px[i] = color;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[REND] START\n");
    if (ftruncate(PXA_FD, PW * PH * 4) != 0) printf("[REND] FTRUNC-A errno=%d\n", errno);
    if (ftruncate(PXB_FD, PW * PH * 4) != 0) printf("[REND] FTRUNC-B errno=%d\n", errno);
    pxa = mmap(0, PW * PH * 4, PROT_READ | PROT_WRITE, MAP_SHARED, PXA_FD, 0);
    pxb = mmap(0, PW * PH * 4, PROT_READ | PROT_WRITE, MAP_SHARED, PXB_FD, 0);
    if (pxa == MAP_FAILED || pxb == MAP_FAILED) {
        printf("[REND] MMAP-FAIL\n");
        return 1;
    }
    fill_px(pxa, COL_A);
    fill_px(pxb, COL_B);
    printf("[REND] PX-FILLED\n");
    sbx_dec_init(&dec, payload_buf, sizeof(payload_buf));
    send_hello();
    for (;;) {
        ssize_t n = recv(SBX_FD, rxbuf, sizeof(rxbuf), 0);
        u32 off = 0;
        if (n == 0) { printf("[REND] EOF\n"); return 0; }
        if (n < 0) {
            if (errno == EINTR) continue;
            usleep(10000);
            continue;
        }
        while (off < (u32)n) {
            u32 consumed = 0;
            int rc = sbx_dec_feed(&dec, rxbuf + off, (u32)n - off, &consumed);
            off += consumed;
            if (rc == 1) {
                if (dec.type == SBX_TICK) {
                    send_present();
                } else if (dec.type == SBX_NAV_DOC) {
                    printf("[REND] DOC len=%u ignored\n", dec.plen);
                } else {
                    printf("[REND] RX type=%u len=%u\n", dec.type, dec.plen);
                }
                fflush(stdout);
                sbx_dec_reset(&dec);
            } else if (rc < 0) {
                printf("[REND] BAD-FRAME err=%d\n", dec.err);
                fflush(stdout);
                sbx_dec_reset(&dec);
                break;
            } else {
                break; /* need more bytes */
            }
        }
    }
}
