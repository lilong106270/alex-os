/* lx_shim.c -- LX renderer shims (Stage 4).
 * Implements the kernel APIs the renderer sources (browser_rend.c,
 * jsdom.c, ...) call, on top of the musl/Linux syscall layer:
 *   serial   -> write(1) (proven to reach the serial log)
 *   kmalloc/kfree -> malloc/free
 *   sched    -> CLOCK_MONOTONIC ticks (1 tick = 10 ms, jsdom's
 *                js_now_ms = ticks*10), gettid, state 1=self else 0
 *   sbx_chan -> fd 3 (the socketpair to the host)
 *   console  -> the pixel memfd (content-relative coords, logical
 *                colours; the host blits with swz)
 *   fs/webdata -> POSIX (the LX layer implements open/read/write/
 *                mkdir/unlink/rename/stat on the kernel fs)
 *   net/audio/hsts/wm_redraw -> Stage 4 stubs (fail/empty/no-op;
 *                the network stays host-proxied; Stage 5 wires the
 *                FETCH/COOKIE/WS/MEDIA protocol to the host)
 *
 * Compiled against the shadow tree (quoted includes resolve there),
 * so the kernel headers declare the same signatures as the kernel
 * build; this file only supplies definitions. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include "types.h"
#include "serial.h"
#include "memory.h"
#include "sched.h"
#include "sbx_chan.h"
#include "net.h"
#include "fs.h"
#include "hsts.h"
#include "audio.h"
#include "sha256.h"
#include "sbx_ipc.h" /* sbx_r_t, before browser_rend.h (as in browser_rend.c) */
#include "browser_rend.h"
#include "font.h"
#include "cjk_font.h"
#include "lx_shim.h"

/* ---------------- serial ---------------- */
void serial_init(void) {}
void serial_hold(void) {}
void serial_release(void) {}
void serial_putc(char c) { (void)!write(1, &c, 1); }
void serial_text(const char *s) {
    if (!s) return;
    { size_t n = strlen(s); while (n) { ssize_t r = write(1, s, n); if (r <= 0) return; s += r; n -= (size_t)r; } }
}
static void hex_out(u64 v, int ndig) {
    char b[16]; int i;
    for (i = ndig - 1; i >= 0; i--) { b[i] = "0123456789ABCDEF"[v & 0xfu]; v >>= 4; }
    (void)!write(1, b, (size_t)ndig);
}
void serial_hex32(u32 v) { hex_out(v, 8); }
void serial_hex64(u64 v) { hex_out(v, 16); }

/* ---------------- memory ---------------- */
void *kmalloc(u64 n) { return malloc((size_t)n); }
void kfree(void *p) { free(p); }

/* ---------------- sched ---------------- */
u64 sched_ticks_count(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)(ts.tv_sec * 100 + ts.tv_nsec / 10000000); /* 1 tick = 10 ms */
}
int sched_current_tid(void) { return (int)syscall(SYS_gettid); }
u32 sched_state_of(int tid) {
    /* jsdom's js-lock steal rule: state 0/2 = owner dead. This
       renderer is single-threaded; self is alive (1), anyone else
       is treated as dead (0). */
    return (tid == sched_current_tid()) ? 1u : 0u;
}
u64 sched_stack_hwm(int tid) { (void)tid; return 0; }
void thread_sleep_ticks(u64 ticks) {
    if (!ticks) return;
    usleep((useconds_t)(ticks * 10000)); /* ticks are 10 ms */
}

/* ---------------- sbx channel (fd 3) ---------------- */
#define SBX_FD 3
void sbx_chan_send_rh(const u8 *data, u32 n) {
    u32 off = 0;
    if (!data) return;
    while (off < n) {
        ssize_t r = send(SBX_FD, data + off, n - off, 0);
        if (r > 0) { off += (u32)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        usleep(10000);
    }
}
u32 sbx_chan_recv_hr(u8 *out, u32 max) {
    ssize_t r;
    if (!out || !max) return 0;
    for (;;) {
        r = recv(SBX_FD, out, max, 0);
        if (r >= 0) return (u32)r;
        if (errno == EINTR) continue;
        usleep(10000);
    }
}

/* ---------------- console -> pixel memfd ---------------- */
/* The memfd holds the browser CONTENT area (800x400). The renderer
 * draws at absolute window coordinates; translate to memfd coords by
 * subtracting the content origin (sbx_view_x, sbx_view_y + 82).
 * 82 = 24 (URL bar) + 58 (tab bar). Pixels are logical 0x00RRGGBB;
 * the host applies swz() on blit, so the shim must NOT swap. */
#define LX_PW 800
#define LX_PH 400
#define LX_CHROME_TOP 82 /* 24 + 58 */
static u32 *lx_px_a, *lx_px_b, *lx_px_cur;
static u32 lx_which;
static u32 lx_bg = 0x00101820u; /* console bg, logical */
void lx_console_set_buffers(u32 *a, u32 *b) {
    lx_px_a = a; lx_px_b = b; lx_px_cur = a; lx_which = 0;
}
void lx_console_next_buffer(void) {
    lx_which = lx_which ? 0u : 1u;
    lx_px_cur = lx_which ? lx_px_b : lx_px_a;
}
u32 lx_console_which(void) { return lx_which; }
void lx_console_clear(u32 color) {
    u32 i;
    if (!lx_px_cur) return;
    for (i = 0; i < LX_PW * LX_PH; i++) lx_px_cur[i] = color;
}
u32 lx_console_px_at(u32 mx, u32 my) {
    if (!lx_px_cur || mx >= LX_PW || my >= LX_PH) return 0;
    return lx_px_cur[my * LX_PW + mx];
}
u32 lx_console_checksum(void) {
    /* Sampled XOR/sum over the frame: distinguishes real content
       (text/structure) from a solid fill. */
    u32 i, acc = 0;
    if (!lx_px_cur) return 0;
    for (i = 0; i < LX_PW * LX_PH; i += 997) acc = acc * 31u + lx_px_cur[i];
    return acc;
}
/* Pixels differing from memfd(0,0) (the page background: the clear
 * fills the whole frame with page_bg and the corner is never
 * overwritten by content). A real page draws thousands. */
u32 lx_console_nonbg_count(void) {
    u32 i, n = 0, bg;
    if (!lx_px_cur) return 0;
    bg = lx_px_cur[0];
    for (i = 0; i < LX_PW * LX_PH; i++) if (lx_px_cur[i] != bg) n++;
    return n;
}
static int lx_tx(long ax) { return (int)(ax - (long)sbx_view_x); }
static int lx_ty(long ay) { return (int)(ay - ((long)sbx_view_y + LX_CHROME_TOP)); }
static const unsigned char *lx_cjk_lookup(unsigned int cp) {
    int lo = 0, hi = CJK_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cjk_cp[mid] == cp) return cjk_bits[mid];
        if (cjk_cp[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}
const unsigned char *console_cjk_glyph(unsigned int cp) { return lx_cjk_lookup(cp); }
u32 console_bg(void) { return lx_bg; }
void console_set_bg(u32 color) { lx_bg = color; }
u64 console_width(void) { return LX_PW; }
u64 console_height(void) { return LX_PH; }
u32 console_get_pixel(u64 x, u64 y) {
    int mx = lx_tx((long)x), my = lx_ty((long)y);
    if (!lx_px_cur || mx < 0 || my < 0 || mx >= LX_PW || my >= LX_PH) return 0;
    return lx_px_cur[(u32)my * LX_PW + (u32)mx];
}
void console_clear(u32 color) { lx_bg = color; lx_console_clear(color); }
void console_fill_rect(u64 x, u64 y, u64 w, u64 h, u32 color) {
    long mx = (long)x - (long)sbx_view_x;
    long my = (long)y - ((long)sbx_view_y + LX_CHROME_TOP);
    long ww = (long)w, hh = (long)h, xx, yy;
    if (!lx_px_cur || ww <= 0 || hh <= 0) return;
    if (mx < 0) { ww += mx; mx = 0; }
    if (my < 0) { hh += my; my = 0; }
    if (mx >= LX_PW || my >= LX_PH) return;
    if (mx + ww > LX_PW) ww = LX_PW - mx;
    if (my + hh > LX_PH) hh = LX_PH - my;
    if (ww <= 0 || hh <= 0) return;
    for (yy = my; yy < my + hh; yy++)
        for (xx = mx; xx < mx + ww; xx++)
            lx_px_cur[(u32)yy * LX_PW + (u32)xx] = color;
}
void console_put_pixel(u64 x, u64 y, u32 color) {
    int mx = lx_tx((long)x), my = lx_ty((long)y);
    if (!lx_px_cur || mx < 0 || my < 0 || mx >= LX_PW || my >= LX_PH) return;
    lx_px_cur[(u32)my * LX_PW + (u32)mx] = color;
}
void console_blend_pixel(u64 x, u64 y, u32 color, int level) {
    int mx = lx_tx((long)x), my = lx_ty((long)y);
    u32 bg, r, g, b, out;
    if (!lx_px_cur || mx < 0 || my < 0 || mx >= LX_PW || my >= LX_PH || level <= 0) return;
    if (level >= 7) { console_put_pixel(x, y, color); return; }
    bg = lx_px_cur[(u32)my * LX_PW + (u32)mx];
    r = ((color >> 16) & 0xffu) * (u32)level + ((bg >> 16) & 0xffu) * (u32)(7 - level);
    g = ((color >> 8) & 0xffu) * (u32)level + ((bg >> 8) & 0xffu) * (u32)(7 - level);
    b = (color & 0xffu) * (u32)level + (bg & 0xffu) * (u32)(7 - level);
    out = (((r / 7) & 0xffu) << 16) | (((g / 7) & 0xffu) << 8) | ((b / 7) & 0xffu);
    lx_px_cur[(u32)my * LX_PW + (u32)mx] = out;
}
/* Real 8x16 Terminus glyphs (cell 8, bg-filled) + 16x16 CJK bitmaps
 * (cell 16); mirrors console.c, with per-pixel memfd clipping so
 * negative translated coordinates (e.g. the page-bg rect starting at
 * memfd row -2) cannot underflow. */
void console_text(u64 x, u64 y, const char *s, u32 color) {
    long ox, oy;
    u32 fg;
    if (!lx_px_cur || !s) return;
    ox = (long)x - (long)sbx_view_x;
    oy = (long)y - ((long)sbx_view_y + LX_CHROME_TOP);
    fg = color;
    while (*s) {
        u8 ch = (u8)*s;
        if (ch >= 0x80) {
            u32 cp = 0; int n = 1; int ok = 1;
            if ((ch & 0xE0) == 0xC0) { cp = ch & 0x1F; n = 2; }
            else if ((ch & 0xF0) == 0xE0) { cp = ch & 0x0F; n = 3; }
            else if ((ch & 0xF8) == 0xF0) { cp = ch & 0x07; n = 4; }
            else ok = 0;
            { int i; for (i = 1; i < n && ok; i++) { u8 c2 = (u8)s[i]; if ((c2 & 0xC0) != 0x80) ok = 0; else cp = (cp << 6) | (c2 & 0x3F); } }
            { const unsigned char *g = ok ? lx_cjk_lookup(cp) : 0;
              if (g) {
                  long yy, xx;
                  for (yy = 0; yy < 16; yy++) {
                      long py = oy + yy; if (py < 0 || py >= LX_PH) continue;
                      { u32 row = ((u32)g[yy * 2] << 8) | g[yy * 2 + 1];
                        for (xx = 0; xx < 16; xx++) {
                            long px = ox + xx; if (px < 0 || px >= LX_PW) continue;
                            lx_px_cur[(u32)py * LX_PW + (u32)px] = (row & (0x8000u >> xx)) ? fg : lx_bg;
                        } }
                  }
                  s += n; ox += 16;
                  continue;
              } }
            ch = '?';
        }
        s++;
        { const unsigned char *g = (ch >= 32 && ch <= 126) ? font8x16[ch - 32] : font8x16['?' - 32];
          long yy, xx;
          for (yy = 0; yy < 16; yy++) {
              long py = oy + yy; if (py < 0 || py >= LX_PH) continue;
              { u8 bits = g[yy];
                for (xx = 0; xx < 8; xx++) {
                    long px = ox + xx; if (px < 0 || px >= LX_PW) continue;
                    lx_px_cur[(u32)py * LX_PW + (u32)px] = (bits & (0x80 >> xx)) ? fg : lx_bg;
                } }
          } }
        ox += 8;
    }
}

/* ---------------- fs (POSIX) ---------------- */
bool fs_read_file(const char *path, void *buf, u64 cap, u64 *got_out) {
    int fd; u64 got = 0;
    if (!path || !buf || !got_out) return false;
    fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    while (got < cap) {
        ssize_t r = read(fd, (u8 *)buf + got, (size_t)(cap - got));
        if (r > 0) { got += (u64)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    close(fd);
    *got_out = got;
    return true;
}
bool fs_write_file(const char *path, const void *buf, u64 len) {
    int fd; u64 off = 0;
    if (!path || !buf) return false;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    while (off < len) {
        ssize_t r = write(fd, (const u8 *)buf + off, (size_t)(len - off));
        if (r > 0) { off += (u64)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        close(fd); return false;
    }
    close(fd);
    return true;
}
bool fs_mkdir(const char *path) {
    if (!path) return false;
    if (mkdir(path, 0755) == 0) return true;
    return errno == EEXIST;
}
bool fs_unlink(const char *path) { return path && unlink(path) == 0; }
bool fs_rename(const char *a, const char *b) { return a && b && rename(a, b) == 0; }
bool fs_path_info64(const char *path, bool *isdir, u64 *size) {
    struct stat st;
    if (!path || !isdir || !size) return false;
    if (stat(path, &st) != 0) return false;
    *isdir = S_ISDIR(st.st_mode);
    *size = (u64)st.st_size;
    return true;
}

/* ---------------- webdata (net.c format) ---------------- */
static void wd_put32(u8 *p, u32 v) { p[0]=(u8)v; p[1]=(u8)(v>>8); p[2]=(u8)(v>>16); p[3]=(u8)(v>>24); }
static u32 wd_get32(const u8 *p) { return (u32)p[0] | ((u32)p[1]<<8) | ((u32)p[2]<<16) | ((u32)p[3]<<24); }
bool webdata_save(const char *path, const char *magic, u32 count, u32 rec_len, const void *recs, u8 *scratch, u32 scratch_cap) {
    u64 total = 12ull + (u64)count * rec_len + 32;
    sha256_ctx cx; u8 dg[32];
    if (!path || !magic || !recs || !scratch || total > scratch_cap) return false;
    scratch[0]=(u8)magic[0]; scratch[1]=(u8)magic[1]; scratch[2]=(u8)magic[2]; scratch[3]=(u8)magic[3];
    wd_put32(scratch+4, 1); wd_put32(scratch+8, count);
    if (count) memcpy(scratch+12, recs, (size_t)((u64)count*rec_len));
    sha256_init(&cx); sha256_update(&cx, scratch, 12 + (u64)count*rec_len);
    sha256_final(&cx, dg);
    memcpy(scratch+12+(u64)count*rec_len, dg, 32);
    (void)fs_mkdir("/WEBDATA");
    return fs_write_file(path, scratch, total);
}
int webdata_load(const char *path, const char *magic, u32 rec_len, u32 max_count, void *recs_out, u32 *count_out, u8 *scratch, u32 scratch_cap) {
    bool isdir = false; u64 size = 0, got = 0, total;
    sha256_ctx cx; u8 dg[32]; u32 n; int i;
    if (!path || !magic || !recs_out || !count_out || !scratch) return -1;
    if (!fs_path_info64(path, &isdir, &size)) return 0;
    if (isdir || size > scratch_cap) return -1;
    if (!fs_read_file(path, scratch, scratch_cap, &got)) return -1;
    if (got != size || got < 44) return -1;
    if (scratch[0]!=(u8)magic[0]||scratch[1]!=(u8)magic[1]||scratch[2]!=(u8)magic[2]||scratch[3]!=(u8)magic[3]) return -1;
    if (wd_get32(scratch+4) != 1) return -1;
    n = wd_get32(scratch+8);
    if (n > max_count) return -1;
    total = 12ull + (u64)n*rec_len + 32;
    if (got != total) return -1;
    sha256_init(&cx); sha256_update(&cx, scratch, 12+(u64)n*rec_len);
    sha256_final(&cx, dg);
    for (i=0;i<32;i++) if (dg[i] != scratch[12+(u64)n*rec_len+i]) return -1;
    if (n) memcpy(recs_out, scratch+12, (size_t)((u64)n*rec_len));
    *count_out = n;
    return 1;
}

/* ---------------- hsts ---------------- */
bool hsts_upgrade_url(const char *url, char *out, u32 out_cap) {
    (void)url; (void)out; (void)out_cap;
    return false; /* Stage 4: no HSTS DB in the renderer; host owns it */
}

/* ---------------- audio: proxied to the host, see lx_audio.c -------- */

/* ---------------- wm ---------------- */
void wm_redraw(void) {} /* host redraws on PRESENT */

/* ---------------- net stubs (Stage 4: fail/empty) ---------------- */
/* The renderer never fetches directly; the host proxies the network
 * (Stage 5 wires FETCH/COOKIE/WS/MEDIA over the socketpair). Every
 * stub below returns the failure value the caller already handles
 * (fetch submit: rc != 0 frees the slot; take_done/query: false). */
void net_dns_prefetch_url(const char *href) { (void)href; }
bool net_dns_prefetch_pending(void) { return false; }
void net_dns_prefetch_pump(void) {}
