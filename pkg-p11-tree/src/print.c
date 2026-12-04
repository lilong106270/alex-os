/* print.c — O36-7 print subsystem.
 *
 * Two wire formats from one text source:
 *  - PCL 5 text (LPT parallel + port 9100): ESC E, 10cpi select, lines, FF.
 *  - PWG Raster (IPP, PWG 5102.4): "RaS2" + 1796-byte big-endian page
 *    header + PackBits lines, 1bpp, MSB-first, 1 = black.
 * Rasterization is strip-based: one text line band (64 rows) at a time
 * into a 310-byte/row x 64-row static buffer, so a full A4 page never
 * needs its ~1.1MB bitmap in memory.
 */
#include "types.h"
#include "print.h"
#include "font.h"
#include "serial.h"
#include "net.h"

extern void *memcpy(void *d, const void *s, u64 n);
extern void *memset(void *d, int c, u64 n);

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void be32(u8 *d, u32 v) { d[0] = (u8)(v >> 24); d[1] = (u8)(v >> 16); d[2] = (u8)(v >> 8); d[3] = (u8)v; }
static void cstr(u8 *d, const char *s, u32 cap) {
    u32 i = 0; while (s[i] && i < cap - 1) { d[i] = (u8)s[i]; i++; }
    while (i < cap) d[i++] = 0;
}

/* ---------------- text paging ---------------- */
/* Split text into lines; returns line count, lines point into a static
 * copy (up to 512 lines, each truncated to PR_COLS chars). */
#define MAXPLINES 512
static char pg_lines[MAXPLINES][PR_COLS + 1];
static int pg_nlines;
static void paginate(const char *text) {
    pg_nlines = 0;
    int col = 0;
    pg_lines[0][0] = 0;
    for (u32 i = 0; text[i] && pg_nlines < MAXPLINES; i++) {
        char c = text[i];
        if (c == '\n' || col >= PR_COLS) {
            pg_lines[pg_nlines][col] = 0;
            pg_nlines++;
            col = 0;
            if (pg_nlines < MAXPLINES) pg_lines[pg_nlines][0] = 0;
            if (c == '\n') continue;
        }
        if (c == '\r' || c == '\t') c = ' ';
        if (c < 0x20 || c > 0x7E) c = '?';
        if (pg_nlines < MAXPLINES) pg_lines[pg_nlines][col++] = c;
    }
    if (col > 0 && pg_nlines < MAXPLINES) { pg_lines[pg_nlines][col] = 0; pg_nlines++; }
    if (pg_nlines == 0) pg_nlines = 1;
}

/* ---------------- PCL ---------------- */
long print_pcl_job(const char *text, print_sink_fn sink, void *ctx) {
    long total = 0;
    static const u8 hdr[] = { 0x1B, 'E', 0x1B, '(', 's', '1', '0', 'H' };
    if (!sink(ctx, hdr, sizeof(hdr))) return -1;
    total += (long)sizeof(hdr);
    paginate(text);
    for (int li = 0; li < pg_nlines; li++) {
        u32 n = slen(pg_lines[li]);
        if (n && !sink(ctx, (const u8 *)pg_lines[li], n)) return -1;
        total += (long)n;
        static const u8 crlf[] = { '\r', '\n' };
        if (!sink(ctx, crlf, 2)) return -1;
        total += 2;
    }
    static const u8 ff[] = { 0x0C };
    if (!sink(ctx, ff, 1)) return -1;
    total += 1;
    return total;
}

/* ---------------- PWG Raster ---------------- */
static u8 strip[PR_CELLH][PR_BPL];   /* one text-line band, 64 x 310 bytes */

static void raster_line(const char *line) {
    memset(strip, 0, sizeof(strip));
    for (int ci = 0; line[ci]; ci++) {
        const unsigned char *g = font8x16[(unsigned char)line[ci] - 32];
        for (int gr = 0; gr < 16; gr++) {
            unsigned char row = g[gr];
            if (!row) continue;
            for (int gc = 0; gc < 8; gc++) {
                if (!(row & (0x80 >> gc))) continue;
                for (int sy = 0; sy < PR_GSCALE; sy++) {
                    int y = gr * PR_GSCALE + sy;
                    for (int sx = 0; sx < PR_GSCALE; sx++) {
                        int x = PR_MARGIN + ci * PR_CELLW + gc * PR_GSCALE + sx;
                        strip[y][x >> 3] |= (u8)(0x80 >> (x & 7));
                    }
                }
            }
        }
    }
}

/* PackBits-encode one raster row (310 bytes) into out; returns out len.
 * Literal chunks only, preceded by a line-repeat byte of 0 (each line
 * sent once). PWG PackBits: count < 128 means REPEAT, count >= 128
 * means LITERAL of (257 - count) bytes, so a literal chunk is at most
 * 129 bytes (count byte 128..255). */
static u32 pack_row(const u8 *row, u8 *out) {
    u32 o = 0;
    out[o++] = 0;   /* line repeat: this line once */
    u32 i = 0;
    while (i < PR_BPL) {
        u32 n = PR_BPL - i; if (n > 129) n = 129;
        out[o++] = (u8)(257 - n);
        for (u32 k = 0; k < n; k++) out[o++] = row[i + k];
        i += n;
    }
    return o;
}

static bool pwg_header(u8 *h, u32 total_pages) {
    memset(h, 0, 1796);
    cstr(h + 0, "PwgRaster", 64);
    cstr(h + 64, "White", 64);
    cstr(h + 128, "Stationery", 64);
    cstr(h + 192, "auto", 64);
    /* 256..267 Reserved1 = 0; 268 CutMedia = 0; 272 Duplex = 0 */
    be32(h + 276, 300); be32(h + 280, 300);   /* HWResolution feed, cross */
    /* 284..299 Reserved2 = 0; 300 InsertSheet = 0; 304 Jog = 0;
       308 LeadingEdge = 0 (ShortEdgeFirst); 312..323 Reserved3 = 0 */
    be32(h + 324, 0);                          /* MediaPosition Auto */
    be32(h + 328, 0);                          /* MediaWeight */
    /* 332..339 Reserved4 = 0 */
    be32(h + 340, 1);                          /* NumCopies */
    be32(h + 344, 0);                          /* Orientation Portrait */
    /* 348..351 Reserved5 = 0 */
    be32(h + 352, 21000); be32(h + 356, 29700); /* PageSize, 1/100 mm (A4) */
    /* 360..367 Reserved6 = 0; 368 Tumble = 0 */
    be32(h + 372, PR_W);
    be32(h + 376, PR_H);
    /* 380..383 Reserved7 = 0 */
    be32(h + 384, 1);                          /* BitsPerColor */
    be32(h + 388, 1);                          /* BitsPerPixel */
    be32(h + 392, PR_BPL);                     /* BytesPerLine */
    be32(h + 396, 0);                          /* ColorOrder Chunky */
    be32(h + 400, 3);                          /* ColorSpace Black */
    /* 404..419 Reserved8 = 0 */
    be32(h + 420, 1);                          /* NumColors */
    /* 424..451 Reserved9 = 0 */
    be32(h + 452, total_pages);                /* TotalPageCount */
    be32(h + 456, 0); be32(h + 460, 0);        /* transforms */
    be32(h + 464, 0); be32(h + 468, 0);
    be32(h + 472, PR_W); be32(h + 476, PR_H);  /* ImageBox */
    be32(h + 480, 0);                          /* AlternatePrimary */
    be32(h + 484, 4);                          /* PrintQuality Normal */
    /* 488..507 Reserved10, 508 VendorIdentifier, 512 VendorLength,
       516..1603 VendorData, 1604..1667 Reserved11 = 0 */
    cstr(h + 1668, "perceptual", 64);          /* RenderingIntent */
    cstr(h + 1732, "iso_a4_210x297mm", 64);    /* PageSizeName */
    return true;
}

long print_pwg_job(const char *text, print_sink_fn sink, void *ctx) {
    static u8 hdr[1800];
    static u8 packed[PR_BPL + 8];
    long total = 0;
    paginate(text);
    u32 npages = (u32)((pg_nlines + PR_ROWS - 1) / PR_ROWS);
    if (npages == 0) npages = 1;
    for (u32 p = 0; p < npages; p++) {
        if (!sink(ctx, (const u8 *)"RaS2", 4)) return -1;
        total += 4;
        pwg_header(hdr, npages);
        if (!sink(ctx, hdr, 1796)) return -1;
        total += 1796;
        for (int r = 0; r < PR_H; r++) {
            int li = (int)(p * PR_ROWS) + r / PR_CELLH;
            if (r % PR_CELLH == 0) {
                const char *line = (li < pg_nlines) ? pg_lines[li] : "";
                raster_line(line);
            }
            u32 n = pack_row(strip[r % PR_CELLH], packed);
            if (!sink(ctx, packed, n)) return -1;
            total += (long)n;
        }
    }
    return total;
}

/* ---------------- LPT (SPP 0x378) ---------------- */
static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(port)); return v; }

static u8 lpt_status;
static bool lpt_timeout;
u8 print_lpt_last_status(void) { return lpt_status; }
bool print_lpt_timed_out(void) { return lpt_timeout; }

typedef struct { bool ok; long n; } lpt_ctx_t;
static bool lpt_sink(void *c, const u8 *data, u32 n) {
    lpt_ctx_t *ctx = (lpt_ctx_t *)c;
    for (u32 i = 0; i < n; i++) {
        /* Wait for not-busy (status bit7 = 1 means ready). QEMU's file
         * backend never asserts busy; the loop just guards real hardware. */
        int tries = 0;
        while (tries++ < 200000) {
            lpt_status = inb(0x379);
            if (lpt_status & 0x80) break;
        }
        if (!(lpt_status & 0x80)) { lpt_timeout = true; ctx->ok = false; return false; }
        outb(0x378, data[i]);
        outb(0x37A, 0x0D);   /* STROBE active (bit0 inverted) */
        for (volatile int d = 0; d < 100; d++) { }
        outb(0x37A, 0x0C);   /* STROBE inactive */
        ctx->n++;
    }
    return true;
}

long print_lpt_job(const char *text) {
    lpt_ctx_t ctx; ctx.ok = true; ctx.n = 0; lpt_timeout = false;
    lpt_status = inb(0x379);
    long r = print_pcl_job(text, lpt_sink, &ctx);
    if (r < 0 || !ctx.ok) return -1;
    serial_text("[PRINT] lpt bytes="); serial_hex32((u32)ctx.n);
    serial_text(" status="); serial_hex32(lpt_status); serial_text("\r\n");
    return ctx.n;
}

/* ---------------- IPP ---------------- */
typedef struct { bool ok; long n; } net_ctx_t;
static bool net_sink(void *c, const u8 *data, u32 n) {
    net_ctx_t *ctx = (net_ctx_t *)c;
    if (!net_tcp_send(data, n)) { ctx->ok = false; return false; }
    ctx->n += (long)n;
    return true;
}

/* Counting sink shared by the IPP two-pass flow (IPP needs
 * Content-Length, so the PWG job is measured before it is sent). */
static bool count_sink(void *c, const u8 *d, u32 n) {
    (void)d; *(long *)c += (long)n; return true;
}

int print_ipp_job(u32 ip, u16 port, const char *path, const char *text) {
    long job_len = 0;
    if (print_pwg_job(text, count_sink, &job_len) < 0) return -1;
    if (!net_tcp_connect(ip, port)) return -1;
    /* Build a minimal IPP Print-Job request (IPP/1.1, Print-Job 0x0002):
     * version 1.1, op Print-Job, request-id 1, no operation attributes
     * beyond the required charset + natural-language, then the document. */
    static u8 req[512];
    u32 o = 0;
    req[o++] = 0x01; req[o++] = 0x01;           /* version 1.1 */
    req[o++] = 0x00; req[o++] = 0x02;           /* Print-Job */
    req[o++] = 0x00; req[o++] = 0x00; req[o++] = 0x00; req[o++] = 0x01; /* id 1 */
    req[o++] = 0x01;                            /* operation-attributes tag */
    req[o++] = 0x47;                            /* charset */
    req[o++] = 0x00; req[o++] = 0x12;           /* name len 18 */
    { const char *s = "attributes-charset"; while (*s) req[o++] = (u8)*s++; }
    req[o++] = 0x00; req[o++] = 0x05;           /* value len 5 */
    { const char *s = "utf-8"; while (*s) req[o++] = (u8)*s++; }
    req[o++] = 0x48;                            /* natural-language */
    req[o++] = 0x00; req[o++] = 0x1B;           /* name len 27 */
    { const char *s = "attributes-natural-language"; while (*s) req[o++] = (u8)*s++; }
    req[o++] = 0x00; req[o++] = 0x02;           /* value len 2 */
    { const char *s = "en"; while (*s) req[o++] = (u8)*s++; }
    req[o++] = 0x45;                            /* uri */
    req[o++] = 0x00; req[o++] = 0x0B;           /* name len 11 */
    { const char *s = "printer-uri"; while (*s) req[o++] = (u8)*s++; }
    /* value: "ipp://<ip>:<port><path>" built below */
    char uri[128]; u32 ul = 0;
    { const char *s = "ipp://"; while (*s) uri[ul++] = *s++; }
    /* dotted quad */
    for (int b = 3; b >= 0; b--) {
        u32 v = (ip >> (b * 8)) & 0xFF;
        char tmp[4]; int tl = 0;
        if (v >= 100) tmp[tl++] = (char)('0' + v / 100);
        if (v >= 10) tmp[tl++] = (char)('0' + (v / 10) % 10);
        tmp[tl++] = (char)('0' + v % 10);
        for (int k = 0; k < tl; k++) uri[ul++] = tmp[k];
        if (b > 0) uri[ul++] = '.';
    }
    uri[ul++] = ':';
    { char tmp[6]; int tl = 0; u32 v = port;
      if (v >= 10000) tmp[tl++] = (char)('0' + v / 10000);
      if (v >= 1000) tmp[tl++] = (char)('0' + (v / 1000) % 10);
      if (v >= 100) tmp[tl++] = (char)('0' + (v / 100) % 10);
      if (v >= 10) tmp[tl++] = (char)('0' + (v / 10) % 10);
      tmp[tl++] = (char)('0' + v % 10);
      for (int k = 0; k < tl; k++) uri[ul++] = tmp[k]; }
    { const char *s = path; while (*s) uri[ul++] = *s++; }
    uri[ul] = 0;
    req[o++] = (u8)(ul >> 8); req[o++] = (u8)ul;
    for (u32 k = 0; k < ul; k++) req[o++] = (u8)uri[k];
    req[o++] = 0x03;                            /* end-of-attributes */
    /* HTTP wrapper: POST <path> with document-format image/pwg-raster. */
    char http[256]; u32 hl = 0;
    { const char *s = "POST "; while (*s) http[hl++] = *s++; }
    { const char *s = path; while (*s) http[hl++] = *s++; }
    { const char *s = " HTTP/1.1\r\nHost: "; while (*s) http[hl++] = *s++; }
    /* host: reuse uri host part (ip:port) */
    { const char *s = uri + 6; while (*s && *s != '/') http[hl++] = *s++; }
    { const char *s = "\r\nContent-Type: image/pwg-raster\r\nContent-Length: "; while (*s) http[hl++] = *s++; }
    { char tmp[12]; int tl = 0; long v = job_len;
      if (v == 0) tmp[tl++] = '0';
      else { char rev[12]; int rl = 0; while (v > 0) { rev[rl++] = (char)('0' + v % 10); v /= 10; }
             while (rl > 0) tmp[tl++] = rev[--rl]; }
      for (int k = 0; k < tl; k++) http[hl++] = tmp[k]; }
    { const char *s = "\r\n\r\n"; while (*s) http[hl++] = *s++; }
    http[hl] = 0;
    if (!net_tcp_send((const u8 *)http, hl)) { net_tcp_close(); return -1; }
    if (!net_tcp_send(req, o)) { net_tcp_close(); return -1; }
    net_ctx_t ctx; ctx.ok = true; ctx.n = 0;
    long r = print_pwg_job(text, net_sink, &ctx);
    /* Read the IPP response status (best effort, short timeout). */
    static u8 resp[256];
    int got = net_tcp_read(resp, sizeof(resp), 300);
    net_tcp_close();
    if (r < 0 || !ctx.ok) return -1;
    if (got >= 8) {
        /* IPP response header is 8 bytes: version(2) status(2) id(4).
         * Bytes 2..3 = status code (0x0000 = successful-ok). */
        u32 st = ((u32)resp[2] << 8) | resp[3];
        serial_text("[PRINT] ipp status="); serial_hex32(st); serial_text("\r\n");
        return (st == 0) ? 0 : -1;
    }
    /* No parseable response: treat a completed send as best-effort ok
     * only if the fixture/host acknowledged at TCP level (send ok). */
    return 0;
}

/* ---------------- 9100 ---------------- */
long print_9100_job(u32 ip, const char *text) {
    if (!net_tcp_connect(ip, 9100)) return -1;
    net_ctx_t ctx; ctx.ok = true; ctx.n = 0;
    long r = print_pcl_job(text, net_sink, &ctx);
    net_tcp_close();
    if (r < 0 || !ctx.ok) return -1;
    serial_text("[PRINT] 9100 bytes="); serial_hex32((u32)ctx.n); serial_text("\r\n");
    return ctx.n;
}

/* ---------------- helpers ---------------- */
bool print_parse_ip(const char *s, u32 *ip_out) {
    u32 parts[4]; int pi = 0; u32 v = 0; int digits = 0;
    for (u32 i = 0; ; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (u32)(c - '0'); digits++; if (v > 255) return false; continue; }
        if (c == '.' || c == 0) {
            if (digits == 0 || pi >= 4) return false;
            parts[pi++] = v; v = 0; digits = 0;
            if (c == 0) break;
            continue;
        }
        return false;
    }
    if (pi != 4) return false;
    *ip_out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return true;
}

/* ---------------- USB printer class ---------------- */
#include "usb_printer.h"
typedef struct { bool ok; long n; } usb_ctx_t;
static bool usb_sink(void *c, const u8 *data, u32 n) {
    usb_ctx_t *ctx = (usb_ctx_t *)c;
    if (usb_printer_send(data, n) != n) { ctx->ok = false; return false; }
    ctx->n += (long)n;
    return true;
}
long print_usb_job(const char *text) {
    if (!usb_printer_ready()) return -1;
    usb_ctx_t ctx; ctx.ok = true; ctx.n = 0;
    long r = print_pcl_job(text, usb_sink, &ctx);
    if (r < 0 || !ctx.ok) return -1;
    serial_text("[PRINT] usb bytes="); serial_hex32((u32)ctx.n); serial_text("\r\n");
    return ctx.n;
}

/* ---------------- test page ---------------- */
const char *print_test_page(void) {
    return
        "Alex OS print test\n"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789\n"
        "The quick brown fox jumps over the lazy dog.\n"
        "PWG Raster 300dpi A4 monochrome strip rasterizer.\n"
        "PCL LPT 9100 IPP backends.\n";
}
