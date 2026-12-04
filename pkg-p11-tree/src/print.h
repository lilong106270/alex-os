/* print.h — O36-7 print subsystem: text pages to PCL (LPT/9100) or
 * PWG Raster (IPP). Geometry: A4 at 300 dpi, 1-bit monochrome,
 * font8x16 glyphs scaled x4 (32x64 px cells, ~7.7pt). */
#ifndef LONGOS_PRINT_H
#define LONGOS_PRINT_H
#include "types.h"

typedef bool (*print_sink_fn)(void *ctx, const u8 *data, u32 n);

/* Page geometry (public so tests/fixtures can mirror it). */
#define PR_DPI     300
#define PR_W       2480            /* A4 width at 300 dpi */
#define PR_H       3508            /* A4 height at 300 dpi */
#define PR_MARGIN  150             /* 0.5 inch */
#define PR_GSCALE  4               /* glyph scale: 8x16 -> 32x64 */
#define PR_CELLW   32
#define PR_CELLH   64
#define PR_COLS    ((PR_W - 2 * PR_MARGIN) / PR_CELLW)   /* 68 */
#define PR_ROWS    ((PR_H - 2 * PR_MARGIN) / PR_CELLH)   /* 50 */
#define PR_BPL     ((PR_W + 7) / 8)                      /* 310 */

/* Stream one PCL text job (ESC E, 10cpi select, CRLF lines, FF) to sink.
 * Returns bytes written, or -1 on sink failure. */
long print_pcl_job(const char *text, print_sink_fn sink, void *ctx);
/* Stream one PWG Raster job (RaS2 + 1796-byte header per page, PackBits
 * lines, 1bpp black) to sink. Returns bytes written, or -1 on failure. */
long print_pwg_job(const char *text, print_sink_fn sink, void *ctx);

/* LPT (SPP, 0x378) backend: sends a PCL job. Returns bytes sent, or -1. */
long print_lpt_job(const char *text);
/* Last LPT status byte read (for diagnostics), and busy-timeout flag. */
u8 print_lpt_last_status(void);
bool print_lpt_timed_out(void);

/* IPP backend: POST a PWG job to ipp://host[:port]/path. ip is binary
 * (use net_dns_resolve first for names). Returns 0 on HTTP 2xx, else -1. */
int print_ipp_job(u32 ip, u16 port, const char *path, const char *text);
/* 9100 backend: raw TCP PCL job to ip:9100. Returns bytes sent, or -1. */
long print_9100_job(u32 ip, const char *text);
/* USB printer class backend: PCL over bulk OUT. -1 when no printer. */
long print_usb_job(const char *text);

/* Parse a dotted-quad IP string into binary (network order: a is the
 * high byte). Returns false on malformed input. */
bool print_parse_ip(const char *s, u32 *ip_out);

/* Deterministic test page text (border + glyph coverage + sample lines). */
const char *print_test_page(void);

#endif
