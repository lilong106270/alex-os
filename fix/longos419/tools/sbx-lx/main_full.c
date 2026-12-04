/* sbxrend full (Stage 4): the LX renderer process.
 * The host installs fd 3 = SBX socket, fd 4/5 = pixel memfds
 * (800x400 u32, MAP_SHARED). This program:
 *   - mmaps both memfds and registers them with the console shim,
 *   - sends HELLO {ver=1, 800, 400, fmt=0},
 *   - runs the renderer's dispatch loop (mirroring the kernel's
 *     sbx_rend_thread: DOC/VIEWPORT/CLICK/KEY/SCROLL/FIND/ZOOM/
 *     FILE_COMMIT dispatched, TICK coalesced then sbx_rend_tick()),
 *   - the encode draws pixels into the memfd (console shim) and
 *     sends a pixel PRESENT; flush is inside the dispatch fns.
 * After each new PRESENT it logs memfd pixel samples + a checksum so
 * the harness can prove real content (not a solid fill) was drawn.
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
#include "browser_rend.h"
#include "lx_shim.h"
#include "lx_fetch.h"
#include "lx_media.h"
#include "lx_audio.h"

#define SBX_FD 3
#define PXA_FD 4
#define PXB_FD 5
#define PW 800
#define PH 400

static u32 *pxa, *pxb;
static u8 txbuf[512];
static u8 rxbuf[8192];
static u8 payload_buf[SBX_MAX_PAYLOAD + 1024];
static sbx_dec_t dec;
static u32 last_gen;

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
    u32 n = sbx_frame_encode(txbuf, sizeof(txbuf), type, sbx_seq_rh++, pl, plen);
    if (!n) { printf("[REND] ENCODE-FAIL type=%u\n", type); fflush(stdout); return; }
    send_all(txbuf, n);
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

/* Log the just-presented frame's pixels (called when
 * sbx_present_gen advanced): proves the memfd holds real content. */
static void log_present(void) {
    /* p0 is memfd(0,0) = the content origin, the same pixel the
       host's BLIT-PIXEL reads back: the two must agree. */
    u32 px0 = lx_console_px_at(0, 0);
    u32 px1 = lx_console_px_at(400, 200);
    u32 px2 = lx_console_px_at(790, 390);
    printf("[REND] PX gen=%u which=%u cksum=%08x nonbg=%u p0=%08x p1=%08x p2=%08x\n",
           sbx_present_gen - 1, lx_console_which(), lx_console_checksum(),
           lx_console_nonbg_count(),
           px0, px1, px2);
    fflush(stdout);
}

/* The frame dispatch (also used by lx_fetch.c's nested sync-XHR reader
 * for non-matching frames). TICK is coalesced by the caller. */
void lx_rend_dispatch(sbx_dec_t *d) {
    sbx_r_t r;
    sbx_r_init(&r, d->payload, d->plen);
    switch (d->type) {
    case SBX_NAV_DOC: sbx_rend_doc(&r); break;
    case SBX_INPUT_CLICK: sbx_rend_click(&r); break;
    case SBX_INPUT_KEY: sbx_rend_key(&r); break;
    case SBX_INPUT_SCROLL: sbx_rend_scroll(&r); break;
    case SBX_SCROLL_PAGE: sbx_rend_scroll_page(&r); break;
    case SBX_SCROLL_TO: sbx_rend_scroll_to(&r); break;
    case SBX_VIEWPORT: sbx_rend_viewport(&r); break;
    case SBX_ZOOM: sbx_rend_zoom(&r); break;
    case SBX_FIND: sbx_rend_find(&r); break;
    case SBX_FILE_COMMIT: sbx_rend_file_commit(&r); break;
    case SBX_FETCH_RESP: lx_fetch_on_resp(d->payload, d->plen); break;
    case SBX_WS_EVENT: lx_ws_on_event(d->payload, d->plen); break;
    case SBX_MEDIA_STATE: lx_media_on_state(d->payload, d->plen); break;
    case SBX_AUD_STATE: lx_audio_on_state(d->payload, d->plen); break;
    case SBX_TICK: break; /* coalesced by the loop */
    default:
        printf("[REND] RX-UNKNOWN type=%u\n", d->type);
        fflush(stdout);
        break;
    }
}

static void dispatch(sbx_dec_t *d) { lx_rend_dispatch(d); }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[REND] START full\n");
    if (ftruncate(PXA_FD, PW * PH * 4) != 0) printf("[REND] FTRUNC-A errno=%d\n", errno);
    if (ftruncate(PXB_FD, PW * PH * 4) != 0) printf("[REND] FTRUNC-B errno=%d\n", errno);
    pxa = mmap(0, PW * PH * 4, PROT_READ | PROT_WRITE, MAP_SHARED, PXA_FD, 0);
    pxb = mmap(0, PW * PH * 4, PROT_READ | PROT_WRITE, MAP_SHARED, PXB_FD, 0);
    if (pxa == MAP_FAILED || pxb == MAP_FAILED) {
        printf("[REND] MMAP-FAIL\n");
        return 1;
    }
    lx_console_set_buffers(pxa, pxb);
    printf("[REND] PX-READY\n");
    sbx_dec_init(&dec, payload_buf, sizeof(payload_buf));
    send_hello();
    last_gen = sbx_present_gen;
    for (;;) {
        ssize_t n = recv(SBX_FD, rxbuf, sizeof(rxbuf), 0);
        u32 off = 0;
        int tick_seen = 0;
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
                if (dec.type == SBX_TICK) tick_seen = 1;
                else dispatch(&dec);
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
        if (tick_seen) sbx_rend_tick();
        if (sbx_present_gen != last_gen) {
            last_gen = sbx_present_gen;
            log_present();
        }
    }
}
