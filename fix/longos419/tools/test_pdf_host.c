/* test_pdf_host.c - host-side tests for the P1 PDF parser (user/pdfparse.inc).
   Run by tools/build.py after the IME host test; any failure fails the build.
   Usage: test_pdf_host <samples-dir>
   The samples dir (tools/pdf-samples/) holds a.pdf / b.pdf / c.pdf plus
   expected/{a,b,c}.golden. If the samples are absent (fresh clone: *.pdf is
   not in the git sync whitelist), the sample assertions are SKIPPED with a
   loud message and only the synthetic in-memory tests gate the build.
   Pattern: tools/test_ime_host.c (PASS/FAIL per assertion, exit nonzero on
   any failure). Note: CK evaluates its condition twice -- never put
   side-effecting calls inside it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t i32;
typedef int64_t i64;
#define PDF_MEMCPY memcpy
#define PDF_MEMSET memset
#include "../user/pdfparse.inc"

static int checks = 0, fails = 0;
#define CK(cond, msg) do { checks++; if (!(cond)) { fails++; printf("FAIL: %s\n", msg); } else { printf("PASS: %s\n", msg); } } while (0)

static u8 *read_file(const char *path, u32 *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 0x4000000) { fclose(f); return 0; }
    u8 *buf = (u8 *)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return 0; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return 0; }
    fclose(f);
    *len_out = (u32)n;
    return buf;
}
static u32 count_fffd(const u8 *p, u32 n) {
    u32 c = 0;
    for (u32 i = 0; i + 2u < n; i++)
        if (p[i] == 0xEF && p[i+1] == 0xBF && p[i+2] == 0xBD) c++;
    return c;
}
static bool contains_in_order(const u8 *p, u32 n, const char **phrases, int np) {
    u32 pos = 0;
    for (int k = 0; k < np; k++) {
        u32 pl = (u32)strlen(phrases[k]);
        bool found = false;
        for (u32 i = pos; i + pl <= n; i++) {
            if (memcmp(p + i, phrases[k], pl) == 0) { pos = i + pl; found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}
/* Compare one extracted page against the golden page text. Golden pages are
   split on "\x1ePAGE <n>\n" markers. Returns true on exact match. */
static bool golden_page_eq(const u8 *golden, u32 glen, u32 page,
                           const u8 *text, u32 tlen) {
    char marker[32];
    snprintf(marker, sizeof(marker), "\x1ePAGE %u\n", page);
    u32 ml = (u32)strlen(marker);
    u32 start = 0;
    bool found = false;
    for (u32 i = 0; i + ml <= glen; i++) {
        if (memcmp(golden + i, marker, ml) == 0) { start = i + ml; found = true; break; }
    }
    if (!found) return false;
    u32 end = glen;
    for (u32 i = start; i + 6u <= glen; i++) {
        /* "\x1ePAGE " is 6 bytes; the 7th byte is the page-number digit,
           not NUL -- comparing 7 bytes never matches */
        if (memcmp(golden + i, "\x1ePAGE ", 6) == 0) { end = i; break; }
    }
    if (end - start != tlen) return false;
    return memcmp(golden + start, text, tlen) == 0;
}

static void test_sample(const char *dir, const char *stem,
                        u32 exp_size, u32 exp_file, u32 exp_objstm, u32 exp_free,
                        u32 exp_pages, u32 exp_fffd, int exp_stream,
                        u32 exp_p0_dec, u32 exp_p0_tj, u32 exp_p0_skip,
                        const char **phrases, int nphrases) {
    char path[512], gpath[512];
    snprintf(path, sizeof(path), "%s/%s.pdf", dir, stem);
    snprintf(gpath, sizeof(gpath), "%s/expected/%s.golden", dir, stem);
    u32 flen = 0, glen = 0;
    u8 *data = read_file(path, &flen);
    u8 *golden = read_file(gpath, &glen);
    char msg[256];
    snprintf(msg, sizeof(msg), "sample %s: file loads", stem);
    CK(data != 0 && golden != 0, msg);
    if (!data || !golden) { free(data); free(golden); return; }

    pdf_doc_t doc;
    u8 *arena = (u8 *)malloc(32u * 1024u * 1024u);
    int rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
    snprintf(msg, sizeof(msg), "sample %s: pdf_open ok", stem);
    CK(rc == PDF_OK, msg);
    if (rc != PDF_OK) { free(data); free(golden); free(arena); return; }
    snprintf(msg, sizeof(msg), "sample %s: xref size %u", stem, exp_size);
    CK(doc.xref_size == exp_size, msg);
    u32 nf = 0, no = 0, nfr = 0;
    pdf_xref_counts(&doc, &nf, &no, &nfr);
    snprintf(msg, sizeof(msg), "sample %s: xref file/objstm/free %u/%u/%u", stem, exp_file, exp_objstm, exp_free);
    CK(nf == exp_file && no == exp_objstm && nfr == exp_free, msg);
    snprintf(msg, sizeof(msg), "sample %s: xref %s form", stem, exp_stream ? "stream" : "table");
    CK(doc.xref_is_stream == (u8)exp_stream, msg);
    snprintf(msg, sizeof(msg), "sample %s: %u pages", stem, exp_pages);
    CK(pdf_page_count(&doc) == exp_pages, msg);

    u8 *out = (u8 *)malloc(1024u * 1024u);
    u32 total_fffd = 0;
    bool all_eq = true;
    for (u32 p = 0; p < exp_pages; p++) {
        u32 olen = 0;
        pdf_page_stats_t st;
        int prc = pdf_page_text(&doc, p, out, 1024u * 1024u, &olen, &st);
        if (prc != PDF_OK) { all_eq = false; break; }
        if (p == 0 && exp_p0_dec) {
            snprintf(msg, sizeof(msg), "sample %s p0: decoded %u bytes", stem, exp_p0_dec);
            CK(st.decoded_len == exp_p0_dec, msg);
            snprintf(msg, sizeof(msg), "sample %s p0: %u TJ ops", stem, exp_p0_tj);
            CK(st.tj_ops == exp_p0_tj, msg);
            snprintf(msg, sizeof(msg), "sample %s p0: %u skipped ops", stem, exp_p0_skip);
            CK(st.skipped_ops == exp_p0_skip, msg);
        }
        total_fffd += count_fffd(out, olen);
        if (!golden_page_eq(golden, glen, p, out, olen)) all_eq = false;
    }
    snprintf(msg, sizeof(msg), "sample %s: all %u pages byte-equal to golden", stem, exp_pages);
    CK(all_eq, msg);
    snprintf(msg, sizeof(msg), "sample %s: U+FFFD count %u", stem, exp_fffd);
    CK(total_fffd == exp_fffd, msg);
    if (nphrases > 0) {
        u32 olen = 0;
        pdf_page_stats_t st;
        pdf_page_text(&doc, 0, out, 1024u * 1024u, &olen, &st);
        snprintf(msg, sizeof(msg), "sample %s p0: known phrases in order", stem);
        CK(contains_in_order(out, olen, phrases, nphrases), msg);
    }
    free(out);
    free(data);
    free(golden);
    free(arena);
}

/* ---- synthetic in-memory PDFs ---- */
/* Writes a minimal 1-page PDF into caller-provided buf (8 KiB). */
static u32 build_min_pdf(u8 *buf, int mode) {
    /* mode 0 = good; 1 = bad startxref; 2 = bad xref offset (catalog);
       3 = FlateDecode stream with garbage data; 4 = truncated Flate stream
       (stored block whose LEN bytes are cut off); 5 = Td-positioned
       two-char string (P3 run coordinates) */
    u32 w = 0;
    u32 offs[8];
    const char *objs[6];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>";
    objs[4] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    /* stream data + header, explicit length (data may contain NULs) */
    static const u8 sd_good[] = "BT /F1 12 Tf 14 TL (Hello) Tj ET";
    static const u8 sd_garbage[] = "garbagegarbagegarbagegarbage";
    static const u8 sd_trunc[] = {0x01, 0x05, 0x00, 0xFA, 0xFF, 0x48, 0x65, 0x6C};
    static const u8 sd_td[] = "BT 100 200 Td /F1 12 Tf (AB) Tj ET";
    const u8 *sd = sd_good;
    u32 sl = 32;
    const char *sh = "<< /Length 32 >>";
    if (mode == 3) { sd = sd_garbage; sl = 28; sh = "<< /Length 28 /Filter /FlateDecode >>"; }
    if (mode == 4) { sd = sd_trunc; sl = 8; sh = "<< /Length 8 /Filter /FlateDecode >>"; }
    if (mode == 5) { sd = sd_td; sl = 34; sh = "<< /Length 34 >>"; }
    w += (u32)sprintf((char *)buf + w, "%%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        w += (u32)sprintf((char *)buf + w, "%d 0 obj\n%s\nendobj\n", i, objs[i]);
    }
    offs[5] = w;
    w += (u32)sprintf((char *)buf + w, "5 0 obj\n%s\nstream\n", sh);
    memcpy(buf + w, sd, sl);
    w += sl;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    if (mode == 2) offs[1] += 7; /* corrupt the catalog offset */
    w += (u32)sprintf((char *)buf + w, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 1; i <= 5; i++)
        w += (u32)sprintf((char *)buf + w, "%010u 00000 n \n", offs[i]);
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n",
                      mode == 1 ? xref_off + 100 : xref_off);
    return w;
}

static void test_synthetic(void) {
    pdf_doc_t doc;
    u8 arena[1024 * 1024];
    u8 out[4096];
    u32 olen = 0;
    pdf_page_stats_t st;
    int rc;
    static u8 good[8192], bad1[8192], bad2[8192], bad3[8192], bad4[8192];
    u32 good_len = build_min_pdf(good, 0);
    u32 len1 = build_min_pdf(bad1, 1);
    u32 len2 = build_min_pdf(bad2, 2);
    u32 len3 = build_min_pdf(bad3, 3);
    u32 len4 = build_min_pdf(bad4, 4);

    /* good minimal PDF */
    rc = pdf_open(&doc, good, good_len, arena, sizeof(arena));
    CK(rc == PDF_OK, "synthetic: minimal xref-table PDF opens");
    if (rc == PDF_OK) {
        CK(pdf_page_count(&doc) == 1, "synthetic: 1 page");
        CK(doc.xref_is_stream == 0, "synthetic: table form detected");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0,
           "synthetic: Tj extracts \"Hello\\n\"");
    }
    /* P4: bad startxref is repaired by scanning "N G obj" */
    rc = pdf_open(&doc, bad1, len1, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: bad startxref repaired");
    if (rc == PDF_OK) {
        CK(doc.xref_repaired == 1, "P4 synthetic: bad startxref xref_repaired");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0,
           "P4 synthetic: bad startxref text Hello");
    }
    /* P4: bad xref offset (catalog) is repaired the same way */
    rc = pdf_open(&doc, bad2, len2, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: bad xref offset repaired");
    if (rc == PDF_OK) {
        CK(doc.xref_repaired == 1, "P4 synthetic: bad xref offset xref_repaired");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0,
           "P4 synthetic: bad xref offset text Hello");
    }
    /* garbage FlateDecode stream */
    rc = pdf_open(&doc, bad3, len3, arena, sizeof(arena));
    CK(rc == PDF_OK, "synthetic: garbage-flate PDF opens (xref ok)");
    if (rc == PDF_OK) {
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc != PDF_OK, "synthetic: garbage FlateDecode stream fails cleanly");
    }
    /* truncated Flate stream (stored block whose LEN bytes are cut off) */
    rc = pdf_open(&doc, bad4, len4, arena, sizeof(arena));
    if (rc == PDF_OK) {
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc != PDF_OK, "synthetic: truncated Flate stream fails cleanly");
    } else {
        CK(0, "synthetic: truncated-flate PDF opens (xref ok)");
    }
    /* empty / header-only / truncated inputs */
    rc = pdf_open(&doc, (const u8 *)"", 0, arena, sizeof(arena));
    CK(rc != PDF_OK, "synthetic: empty input fails cleanly");
    rc = pdf_open(&doc, (const u8 *)"%PDF-1.4\n", 9, arena, sizeof(arena));
    CK(rc != PDF_OK, "synthetic: header-only input fails cleanly");
    rc = pdf_open(&doc, good, good_len / 2, arena, sizeof(arena));
    CK(rc != PDF_OK, "synthetic: half-truncated PDF fails cleanly");
    /* output buffer too small */
    rc = pdf_open(&doc, good, good_len, arena, sizeof(arena));
    if (rc == PDF_OK) {
        rc = pdf_page_text(&doc, 0, out, 3, &olen, &st);
        CK(rc == PDF_ERR_NOMEM, "synthetic: tiny output buffer reports NOMEM");
        rc = pdf_page_text(&doc, 99, out, sizeof(out), &olen, &st);
        CK(rc != PDF_OK, "synthetic: out-of-range page fails cleanly");
    } else {
        CK(0, "synthetic: reopen for buffer tests");
        CK(0, "synthetic: out-of-range page test setup");
    }
}

/* ---- P4: robustness ---- */
/* Two-page synthetic PDF (mirror of user/pdfview.c build_2page_pdf).
   bad_page2 corrupts page 2's object header; bad_flate2 replaces page 2's
   content stream with garbage Flate data. */
static u32 build_2page_pdf(u8 *buf, int bad_page2, int bad_flate2) {
    u32 w = 0;
    u32 offs[8];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>";
    objs[4] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    objs[6] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 7 0 R >>";
    static const u8 sd1[] = "BT /F1 12 Tf 14 TL (Hello) Tj ET";
    static const u8 sd2[] = "BT /F1 12 Tf 14 TL (World) Tj ET";
    static const u8 sd2g[] = "garbagegarbagegarbagegarbage";
    w += (u32)sprintf((char *)buf + w, "%%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        w += (u32)sprintf((char *)buf + w, "%d 0 obj\n%s\nendobj\n", i, objs[i]);
    }
    offs[5] = w;
    w += (u32)sprintf((char *)buf + w, "5 0 obj\n<< /Length 32 >>\nstream\n");
    memcpy(buf + w, sd1, 32); w += 32;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    offs[6] = w;
    w += (u32)sprintf((char *)buf + w, bad_page2 ? "6 0 obX\n" : "6 0 obj\n");
    w += (u32)sprintf((char *)buf + w, "%s\nendobj\n", objs[6]);
    offs[7] = w;
    if (bad_flate2)
        w += (u32)sprintf((char *)buf + w, "7 0 obj\n<< /Length 28 /Filter /FlateDecode >>\nstream\n");
    else
        w += (u32)sprintf((char *)buf + w, "7 0 obj\n<< /Length 32 >>\nstream\n");
    memcpy(buf + w, bad_flate2 ? sd2g : sd2, bad_flate2 ? 28 : 32);
    w += bad_flate2 ? 28 : 32;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    w += (u32)sprintf((char *)buf + w, "xref\n0 8\n0000000000 65535 f \n");
    for (int i = 1; i <= 7; i++)
        w += (u32)sprintf((char *)buf + w, "%010u 00000 n \n", offs[i]);
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 8 /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n", xref_off);
    return w;
}
/* Incremental update on top of build_min_pdf(mode 0): appends a new
   version of object 5 ("Hello2") plus a new xref section and a trailer
   with /Prev -> the original xref offset. bad_prev points /Prev at a
   garbage offset instead. */
static u32 build_incr_pdf(u8 *buf, int bad_prev) {
    u32 w = build_min_pdf(buf, 0);
    u32 old_xref = 0;
    const char *sx = strstr((const char *)buf, "startxref");
    if (sx) old_xref = (u32)atoi(sx + 9);
    static const u8 sd[] = "BT /F1 12 Tf 14 TL (Hello2) Tj ET";
    u32 off5 = w;
    w += (u32)sprintf((char *)buf + w, "5 0 obj\n<< /Length 33 >>\nstream\n");
    memcpy(buf + w, sd, 33); w += 33;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    w += (u32)sprintf((char *)buf + w, "xref\n5 1\n%010u 00000 n \n", off5);
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 6 /Root 1 0 R /Prev %u >>\nstartxref\n%u\n%%%%EOF\n",
                      bad_prev ? 7 : old_xref, xref_off);
    return w;
}

static void test_p4_synthetic(void) {
    pdf_doc_t doc;
    u8 arena[1024 * 1024];
    u8 out[4096];
    u32 olen = 0;
    pdf_page_stats_t st;
    int rc;
    static u8 buf2[8192], inc[8192];
    /* 2-page doc, all good */
    u32 l2 = build_2page_pdf(buf2, 0, 0);
    rc = pdf_open(&doc, buf2, l2, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: 2-page opens");
    if (rc == PDF_OK) {
        CK(pdf_page_count(&doc) == 2, "P4 synthetic: 2-page count 2");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0, "P4 synthetic: 2-page p0 Hello");
        rc = pdf_page_text(&doc, 1, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "World\n", 6) == 0, "P4 synthetic: 2-page p1 World");
    }
    /* bad page 2 object: placeholder, siblings still load */
    l2 = build_2page_pdf(buf2, 1, 0);
    rc = pdf_open(&doc, buf2, l2, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: bad page2 opens");
    if (rc == PDF_OK) {
        CK(pdf_page_count(&doc) == 2, "P4 synthetic: bad page2 count 2");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0, "P4 synthetic: bad page2 p0 Hello");
        rc = pdf_page_text(&doc, 1, out, sizeof(out), &olen, &st);
        CK(rc == PDF_ERR_PAGE, "P4 synthetic: bad page2 p1 PDF_ERR_PAGE");
    }
    /* bad Flate on page 2 only */
    l2 = build_2page_pdf(buf2, 0, 1);
    rc = pdf_open(&doc, buf2, l2, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: bad flate p1 opens");
    if (rc == PDF_OK) {
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0, "P4 synthetic: bad flate p1 p0 Hello");
        rc = pdf_page_text(&doc, 1, out, sizeof(out), &olen, &st);
        CK(rc != PDF_OK, "P4 synthetic: bad flate p1 fails at page_text");
    }
    /* incremental update: newest wins */
    u32 li = build_incr_pdf(inc, 0);
    rc = pdf_open(&doc, inc, li, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: incremental opens");
    if (rc == PDF_OK) {
        CK(doc.prev_broken == 0, "P4 synthetic: incremental prev ok");
        CK(doc.xref_repaired == 0, "P4 synthetic: incremental no repair needed");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 7 && memcmp(out, "Hello2\n", 7) == 0, "P4 synthetic: incremental newest wins Hello2");
    }
    /* broken /Prev: opens, newest section still wins, chain flagged */
    li = build_incr_pdf(inc, 1);
    rc = pdf_open(&doc, inc, li, arena, sizeof(arena));
    CK(rc == PDF_OK, "P4 synthetic: broken Prev opens");
    if (rc == PDF_OK) {
        CK(doc.prev_broken == 1, "P4 synthetic: broken Prev prev_broken");
        CK(doc.xref_repaired == 1, "P4 synthetic: broken Prev xref_repaired");
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        CK(rc == PDF_OK && olen == 7 && memcmp(out, "Hello2\n", 7) == 0, "P4 synthetic: broken Prev newest wins Hello2");
    }
}

/* find the startxref value in a file's bytes (last occurrence, like the parser) */
static u32 p4_startxref(const u8 *data, u32 len) {
    u32 tail = len > 1024u ? len - 1024u : 0;
    u32 sx = 0xFFFFFFFFu;
    for (u32 i = tail; i + 9u <= len; i++)
        if (memcmp(data + i, "startxref", 9) == 0) sx = i;
    if (sx == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    u32 p = sx + 9;
    while (p < len && (data[p] == ' ' || data[p] == '\t' || data[p] == '\r' || data[p] == '\n')) p++;
    u32 v = 0;
    while (p < len && data[p] >= '0' && data[p] <= '9') { v = v * 10u + (u32)(data[p] - '0'); p++; }
    return v;
}
/* rewrite the startxref value in place (new value must fit the digit run) */
static bool p4_rewrite_startxref(u8 *data, u32 len, u32 newval) {
    u32 tail = len > 1024u ? len - 1024u : 0;
    u32 sx = 0xFFFFFFFFu;
    for (u32 i = tail; i + 9u <= len; i++)
        if (memcmp(data + i, "startxref", 9) == 0) sx = i;
    if (sx == 0xFFFFFFFFu) return false;
    u32 p = sx + 9;
    while (p < len && (data[p] == ' ' || data[p] == '\t' || data[p] == '\r' || data[p] == '\n')) p++;
    u32 q = p;
    while (q < len && data[q] >= '0' && data[q] <= '9') q++;
    char tmp[16];
    int n = snprintf(tmp, sizeof(tmp), "%u", newval);
    if (n < 0 || (u32)n > q - p) return false;
    memcpy(data + p, tmp, (u32)n);
    return true;
}

static void test_p4_samples(const char *dir) {
    char path[512], gpath[512];
    char msg[160];
    u8 *arena = (u8 *)malloc(32u * 1024u * 1024u);
    u8 *out = (u8 *)malloc(1024u * 1024u);
    u32 olen = 0;
    pdf_page_stats_t st;
    pdf_doc_t doc;
    int rc;
    /* C: garbled "xref" keyword -> scan rebuild, all 29 pages, p0 golden */
    snprintf(path, sizeof(path), "%s/c.pdf", dir);
    snprintf(gpath, sizeof(gpath), "%s/expected/c.golden", dir);
    u32 flen = 0, glen = 0;
    u8 *data = read_file(path, &flen);
    u8 *golden = read_file(gpath, &glen);
    if (data && golden) {
        u32 xo = p4_startxref(data, flen);
        if (xo != 0xFFFFFFFFu && xo + 4u <= flen) memcpy(data + xo, "xreX", 4);
        rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        CK(rc == PDF_OK, "P4 sample c: garbled xref keyword opens via repair");
        if (rc == PDF_OK) {
            CK(doc.xref_repaired == 1, "P4 sample c: garbled xref xref_repaired");
            CK(pdf_page_count(&doc) == 29, "P4 sample c: garbled xref 29 pages");
            rc = pdf_page_text(&doc, 0, out, 1024u * 1024u, &olen, &st);
            CK(rc == PDF_OK && golden_page_eq(golden, glen, 0, out, olen),
               "P4 sample c: garbled xref p0 golden-equal");
        }
    } else { CK(0, "P4 sample c: setup (c.pdf + golden present)"); }
    free(data); free(golden);
    /* A: startxref value pushed past EOF -> xref-stream recovery */
    snprintf(path, sizeof(path), "%s/a.pdf", dir);
    snprintf(gpath, sizeof(gpath), "%s/expected/a.golden", dir);
    flen = 0; glen = 0;
    data = read_file(path, &flen);
    golden = read_file(gpath, &glen);
    if (data && golden) {
        u32 xo = p4_startxref(data, flen);
        bool ok = xo != 0xFFFFFFFFu && p4_rewrite_startxref(data, flen, xo + 100000u);
        CK(ok, "P4 sample a: setup (startxref rewritten)");
        rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        CK(rc == PDF_OK, "P4 sample a: bad startxref opens via repair");
        if (rc == PDF_OK) {
            CK(doc.xref_repaired == 1, "P4 sample a: bad startxref xref_repaired");
            CK(pdf_page_count(&doc) == 18, "P4 sample a: bad startxref 18 pages");
            rc = pdf_page_text(&doc, 0, out, 1024u * 1024u, &olen, &st);
            CK(rc == PDF_OK && golden_page_eq(golden, glen, 0, out, olen),
               "P4 sample a: bad startxref p0 golden-equal");
        }
    } else { CK(0, "P4 sample a: setup (a.pdf + golden present)"); }
    free(data); free(golden);
    /* A: tail-only truncation (last 23 bytes: startxref + %%EOF) -> repair */
    snprintf(path, sizeof(path), "%s/a.pdf", dir);
    flen = 0; glen = 0;
    data = read_file(path, &flen);
    golden = read_file(gpath, &glen);
    if (data && golden && flen > 23) {
        rc = pdf_open(&doc, data, flen - 23, arena, 32u * 1024u * 1024u);
        CK(rc == PDF_OK, "P4 sample a: tail-truncated opens via repair");
        if (rc == PDF_OK) {
            CK(doc.xref_repaired == 1, "P4 sample a: tail-truncated xref_repaired");
            CK(pdf_page_count(&doc) == 18, "P4 sample a: tail-truncated 18 pages");
            rc = pdf_page_text(&doc, 0, out, 1024u * 1024u, &olen, &st);
            CK(rc == PDF_OK && golden_page_eq(golden, glen, 0, out, olen),
               "P4 sample a: tail-truncated p0 golden-equal");
        }
    } else { CK(0, "P4 sample a: setup (tail truncation)"); }
    free(data); free(golden);
    /* A: 90% truncation -> honest clean failure (catalog lives in ObjStm;
       only the xref stream maps it, and it is gone). Fail-safe = no crash. */
    snprintf(path, sizeof(path), "%s/a.pdf", dir);
    flen = 0;
    data = read_file(path, &flen);
    if (data && flen > 1000) {
        rc = pdf_open(&doc, data, (flen * 9u) / 10u, arena, 32u * 1024u * 1024u);
        CK(rc != PDF_OK, "P4 sample a: 90% truncated fails cleanly (no crash)");
    } else { CK(0, "P4 sample a: setup (90% truncation)"); }
    free(data);
    /* A: xref-stream object destroyed -> honest clean failure */
    snprintf(path, sizeof(path), "%s/a.pdf", dir);
    flen = 0;
    data = read_file(path, &flen);
    if (data) {
        u32 xo = p4_startxref(data, flen);
        if (xo != 0xFFFFFFFFu && xo + 64u <= flen) memset(data + xo, 'X', 64);
        rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        CK(rc != PDF_OK, "P4 sample a: destroyed xref stream fails cleanly");
    } else { CK(0, "P4 sample a: setup (destroyed xref stream)"); }
    free(data);
    /* B: 32 bytes corrupted mid-file -> every page is golden-equal or a
       clean error, never wrong text; at least 5 of 7 pages still extract */
    snprintf(path, sizeof(path), "%s/b.pdf", dir);
    snprintf(gpath, sizeof(gpath), "%s/expected/b.golden", dir);
    flen = 0; glen = 0;
    data = read_file(path, &flen);
    golden = read_file(gpath, &glen);
    if (data && golden) {
        memset(data + flen / 2, 'X', 32);
        rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        CK(rc == PDF_OK, "P4 sample b: mid-file corruption opens");
        if (rc == PDF_OK) {
            u32 good = 0;
            bool all_clean = true;
            for (u32 p = 0; p < pdf_page_count(&doc); p++) {
                int prc = pdf_page_text(&doc, p, out, 1024u * 1024u, &olen, &st);
                if (prc == PDF_OK) {
                    if (!golden_page_eq(golden, glen, p, out, olen)) all_clean = false;
                    else good++;
                }
            }
            snprintf(msg, sizeof(msg), "P4 sample b: mid-file corruption good pages %u", good);
            CK(good >= 5, msg);
            CK(all_clean, "P4 sample b: mid-file corruption no wrong text");
        }
    } else { CK(0, "P4 sample b: setup (b.pdf + golden present)"); }
    free(data); free(golden);
    free(out);
    free(arena);
}

/* P4: build a >24 MiB PDF in memory (120 pages x ~250 KB content).
   Each page's content stream is 10000 uncompressed "(Page N line MMMM)
   Tj T*" lines; extraction is per-page streaming (open once, then one
   page at a time with the arena reset to the post-open watermark). */
static u8 *build_big_pdf(u32 *out_len) {
    const u32 NPAGES = 120, NLINES = 10000;
    u32 cap = 40u * 1024u * 1024u;
    u8 *buf = (u8 *)malloc(cap);
    u8 *tmp = (u8 *)malloc(300u * 1024u);
    u32 *offs = (u32 *)malloc(300 * sizeof(u32));
    u32 w = 0;
    w += (u32)sprintf((char *)buf + w, "%%PDF-1.4\n");
    offs[1] = w;
    w += (u32)sprintf((char *)buf + w, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offs[2] = w;
    w += (u32)sprintf((char *)buf + w, "2 0 obj\n<< /Type /Pages /Kids [");
    for (u32 p = 0; p < NPAGES; p++)
        w += (u32)sprintf((char *)buf + w, "%u 0 R ", 3 + p);
    w += (u32)sprintf((char *)buf + w, "] /Count %u >>\nendobj\n", NPAGES);
    offs[243] = w;
    w += (u32)sprintf((char *)buf + w, "243 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n");
    for (u32 p = 0; p < NPAGES; p++) {
        offs[3 + p] = w;
        w += (u32)sprintf((char *)buf + w, "%u 0 obj\n<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 243 0 R >> >> /Contents %u 0 R >>\nendobj\n", 3 + p, 123 + p);
    }
    for (u32 p = 0; p < NPAGES; p++) {
        u32 tw = 0;
        tw += (u32)sprintf((char *)tmp + tw, "BT /F1 12 Tf 14 TL ");
        for (u32 l = 0; l < NLINES; l++)
            tw += (u32)sprintf((char *)tmp + tw, "(Page %u line %04u) Tj T*\n", p, l);
        tw += (u32)sprintf((char *)tmp + tw, "ET");
        offs[123 + p] = w;
        w += (u32)sprintf((char *)buf + w, "%u 0 obj\n<< /Length %u >>\nstream\n", 123 + p, tw);
        memcpy(buf + w, tmp, tw); w += tw;
        w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    }
    u32 xref_off = w;
    w += (u32)sprintf((char *)buf + w, "xref\n0 244\n0000000000 65535 f \n");
    for (u32 i = 1; i <= 243; i++)
        w += (u32)sprintf((char *)buf + w, "%010u 00000 n \n", offs[i]);
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 244 /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n", xref_off);
    free(tmp);
    free(offs);
    *out_len = w;
    return buf;
}

static void test_p4_big(void) {
    u32 flen = 0;
    u8 *data = build_big_pdf(&flen);
    CK(flen > 24u * 1024u * 1024u, "P4 big: file > 24 MiB");
    u8 *arena = (u8 *)malloc(64u * 1024u * 1024u);
    u8 *out = (u8 *)malloc(256u * 1024u + 1u);
    pdf_doc_t doc;
    int rc = pdf_open(&doc, data, flen, arena, 64u * 1024u * 1024u);
    CK(rc == PDF_OK, "P4 big: 30 MB PDF opens");
    if (rc == PDF_OK) {
        CK(pdf_page_count(&doc) == 120, "P4 big: 120 pages");
        u32 watermark = doc.arena_used;
        CK(watermark < 2u * 1024u * 1024u, "P4 big: open-time arena < 2 MiB");
        u32 max_used = watermark;
        bool all_ok = true;
        char msg[128];
        for (u32 p = 0; p < 120; p++) {
            doc.arena_used = watermark; /* per-page reset: read one, decode one, drop it */
            u32 olen = 0; pdf_page_stats_t st;
            int prc = pdf_page_text(&doc, p, out, 256u * 1024u, &olen, &st);
            if (prc != PDF_OK) { all_ok = false; break; }
            if (doc.arena_used > max_used) max_used = doc.arena_used;
            out[olen] = 0;
            char head[32], tail[32];
            snprintf(head, sizeof(head), "Page %u line 0000\n", p);
            snprintf(tail, sizeof(tail), "Page %u line 9999\n", p);
            if (olen < 18 || memcmp(out, head, strlen(head)) != 0) { all_ok = false; break; }
            if (!strstr((const char *)out, tail)) { all_ok = false; break; }
        }
        snprintf(msg, sizeof(msg), "P4 big: all 120 pages extract with markers (max arena %u)", max_used);
        CK(all_ok, msg);
        /* Peak is one page's transient (per-string arena allocs, dropped
           by the per-page reset): bounded by page content, not file size,
           and far inside the 24 MiB arena. */
        CK(max_used < 1u * 1024u * 1024u, "P4 big: per-page arena peak < 1 MiB");
    }
    free(data);
    free(arena);
    free(out);
}

/* P3: runs expose true text-space glyph positions. */
static void test_runs_synthetic(void) {
    pdf_doc_t doc;
    u8 arena[1024 * 1024];
    u8 out[4096];
    u32 olen = 0;
    pdf_page_stats_t st;
    pdf_run_t runs[8];
    u32 nruns = 0;
    int rc;
    static u8 good[8192], td[8192];
    u32 good_len = build_min_pdf(good, 0);
    u32 td_len = build_min_pdf(td, 5);

    rc = pdf_open(&doc, good, good_len, arena, sizeof(arena));
    CK(rc == PDF_OK, "runs synthetic: min pdf opens");
    if (rc == PDF_OK) {
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 8, &nruns, 0, 0, 0);
        CK(rc == PDF_OK, "runs synthetic: min pdf runs extract ok");
        CK(nruns == 1, "runs synthetic: min pdf has exactly 1 run");
        bool ok = nruns == 1 && runs[0].off == 0 && runs[0].len == 5;
        CK(ok, "runs synthetic: run off/len 0/5 (Hello; trailing NL is ET's, not a run)");
        ok = nruns == 1 && runs[0].x == 0 && runs[0].y == 0 && runs[0].size == 12000;
        CK(ok, "runs synthetic: run x/y/size 0/0/12000");
    }
    rc = pdf_open(&doc, td, td_len, arena, sizeof(arena));
    CK(rc == PDF_OK, "runs synthetic: Td pdf opens");
    if (rc == PDF_OK) {
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 8, &nruns, 0, 0, 0);
        bool ok = rc == PDF_OK && olen == 3 && memcmp(out, "AB\n", 3) == 0;
        CK(ok, "runs synthetic: Td pdf extracts AB");
        CK(nruns == 1, "runs synthetic: Td pdf has exactly 1 run");
        ok = nruns == 1 && runs[0].off == 0 && runs[0].len == 2;
        CK(ok, "runs synthetic: Td run off/len 0/2");
        ok = nruns == 1 && runs[0].x == 100000 && runs[0].y == 200000 && runs[0].size == 12000;
        CK(ok, "runs synthetic: Td run x/y/size 100000/200000/12000");
    }
    /* wrapper path (runs not collected) still byte-identical */
    rc = pdf_open(&doc, good, good_len, arena, sizeof(arena));
    if (rc == PDF_OK) {
        rc = pdf_page_text(&doc, 0, out, sizeof(out), &olen, &st);
        bool ok = rc == PDF_OK && olen == 6 && memcmp(out, "Hello\n", 6) == 0;
        CK(ok, "runs synthetic: wrapper pdf_page_text unchanged");
    } else {
        CK(0, "runs synthetic: reopen for wrapper check");
    }
}

static u32 count_query(const u8 *text, u32 len, const char *q) {
    u32 ql = (u32)strlen(q), n = 0, i = 0;
    if (ql == 0 || len < ql) return 0;
    while (i + ql <= len) {
        if (memcmp(text + i, q, ql) == 0) { n++; i += ql; }
        else i++;
    }
    return n;
}

/* P3: sample runs agree with the reference (tools/pdf_ref.py --runs-out)
   and full-document search counts agree with --search. */
static void test_runs_samples(const char *dir) {
    const char *stems[3] = {"a", "b", "c"};
    /* expected p0: nruns, first run (off len x y size) -- from pdf_ref.py */
    u32 exp_nruns[3] = {229, 785, 439};
    i32 exp_first[3][5] = {
        {0, 1, 71731, 705748, 17215},
        {0, 6, 212315, 674253, 17215},
        {0, 2, 146571, 615392, 17215},
    };
    u32 exp_pages[3] = {18, 7, 29};
    for (int k = 0; k < 3; k++) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.pdf", dir, stems[k]);
        u32 flen = 0;
        u8 *data = read_file(path, &flen);
        char msg[256];
        snprintf(msg, sizeof(msg), "runs sample %s: file loads", stems[k]);
        CK(data != 0, msg);
        if (!data) continue;
        pdf_doc_t doc;
        u8 *arena = (u8 *)malloc(32u * 1024u * 1024u);
        int rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        snprintf(msg, sizeof(msg), "runs sample %s: pdf_open ok", stems[k]);
        CK(rc == PDF_OK, msg);
        if (rc != PDF_OK) { free(data); free(arena); continue; }
        u8 *out = (u8 *)malloc(1024u * 1024u);
        pdf_run_t *runs = (pdf_run_t *)malloc(2048u * sizeof(pdf_run_t));
        bool all_ok = true;
        u32 total_the = 0, total_fc = 0, total_zzz = 0;
        for (u32 pg = 0; pg < exp_pages[k]; pg++) {
            u32 olen = 0, nruns = 0;
            pdf_page_stats_t st;
            int prc = pdf_page_text_runs(&doc, pg, out, 1024u * 1024u, &olen, &st,
                                         runs, 2048, &nruns, 0, 0, 0);
            if (prc != PDF_OK) { all_ok = false; break; }
            if (nruns >= 2048) all_ok = false; /* cap must never bind on samples */
            u32 covered = 0;
            for (u32 i = 0; i < nruns; i++) {
                if (runs[i].off + runs[i].len > olen) { all_ok = false; break; }
                covered += runs[i].len;
            }
            if (covered > olen) all_ok = false;
            if (pg == 0) {
                bool ok = nruns == exp_nruns[k];
                snprintf(msg, sizeof(msg), "runs sample %s p0: nruns %u", stems[k], exp_nruns[k]);
                CK(ok, msg);
                ok = nruns > 0 && runs[0].off == (u32)exp_first[k][0]
                     && runs[0].len == (u32)exp_first[k][1]
                     && runs[0].x == exp_first[k][2] && runs[0].y == exp_first[k][3]
                     && runs[0].size == exp_first[k][4];
                snprintf(msg, sizeof(msg), "runs sample %s p0: first run matches reference", stems[k]);
                CK(ok, msg);
            }
            if (k == 0) {
                total_the += count_query(out, olen, "the");
                total_fc += count_query(out, olen, "fonts-conf");
                total_zzz += count_query(out, olen, "zzzqqq");
            }
        }
        snprintf(msg, sizeof(msg), "runs sample %s: all pages in bounds, cap unbound", stems[k]);
        CK(all_ok, msg);
        if (k == 0) {
            snprintf(msg, sizeof(msg), "search sample a: \"the\" count 306");
            CK(total_the == 306, msg);
            snprintf(msg, sizeof(msg), "search sample a: \"fonts-conf\" count 18");
            CK(total_fc == 18, msg);
            snprintf(msg, sizeof(msg), "search sample a: \"zzzqqq\" count 0");
            CK(total_zzz == 0, msg);
        }
        free(runs);
        free(out);
        free(data);
        free(arena);
    }
}

/* ---- P5: Type0/CID ---- */
/* Synthetic Type0 PDF (mirror of user/pdfview.c build_type0_pdf).
   mode 0 = horizontal CIDFontType2 + /W; 1 = vertical (WMode 1, /W2);
   2 = no ToUnicode (unmapped CIDs -> U+FFFD); 3 = CIDFontType0
   descendant, no /CIDSystemInfo, indirect /W, stream /CIDToGIDMap. */
static const char P5_CMAP_MIN[] =
    "/CIDInit /ProcSet findresource begin\n"
    "12 dict begin\n"
    "begincmap\n"
    "1 begincodespacerange\n"
    "<0000> <FFFF>\n"
    "endcodespacerange\n"
    "4 beginbfchar\n"
    "<0000> <4E2D>\n"
    "<0001> <6587>\n"
    "<0002> <6D4B>\n"
    "<0003> <8BD5>\n"
    "endbfchar\n"
    "endcmap\n"
    "CMapName currentdict /CMap defineresource pop\n"
    "end\n"
    "end\n";
static u32 build_type0_pdf(u8 *buf, int mode) {
    u32 w = 0;
    u32 offs[12];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources 11 0 R /Contents 5 0 R >>";
    const char *font0 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *font1 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-V /WMode 1 /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *font2 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] >>";
    const char *font3 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK0 "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *cid0 = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
        "/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
        "/DW 1000 /W [0 [1000 500] 2 [1000]] /CIDToGIDMap /Identity >>";
    const char *cid1 = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
        "/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
        "/DW 1000 /DW2 1000 /W [0 [1000 500] 2 [1000]] /W2 [0 3 1000 500 0] /CIDToGIDMap /Identity >>";
    const char *cid3 = "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /TestCJK0 "
        "/DW 1000 /W 8 0 R /CIDToGIDMap 9 0 R >>";
    static const char sd_h[] = "BT /F1 24 Tf 1 0 0 1 100 700 Tm <0000000100020003> Tj ET";
    static const char sd_v[] = "BT /F1 24 Tf 0 -1 1 0 500 700 Tm <0000000100020003> Tj ET";
    const char *font = font0, *cid = cid0, *sd = sd_h;
    if (mode == 1) { font = font1; cid = cid1; sd = sd_v; }
    if (mode == 2) font = font2;
    if (mode == 3) { font = font3; cid = cid3; }
    w += (u32)sprintf((char *)buf + w, "%%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        w += (u32)sprintf((char *)buf + w, "%d 0 obj\n%s\nendobj\n", i,
                          i == 4 ? font : objs[i]);
    }
    offs[5] = w;
    u32 sl = (u32)strlen(sd);
    w += (u32)sprintf((char *)buf + w, "5 0 obj\n<< /Length %u >>\nstream\n", sl);
    memcpy(buf + w, sd, sl); w += sl;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    offs[6] = w;
    w += (u32)sprintf((char *)buf + w, "6 0 obj\n%s\nendobj\n", cid);
    offs[7] = w;
    u32 cl = (u32)strlen(P5_CMAP_MIN);
    w += (u32)sprintf((char *)buf + w, "7 0 obj\n<< /Length %u >>\nstream\n", cl);
    memcpy(buf + w, P5_CMAP_MIN, cl); w += cl;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    if (mode == 3) {
        offs[8] = w;
        w += (u32)sprintf((char *)buf + w, "8 0 obj\n[0 [1000 500] 2 [1000]]\nendobj\n");
        offs[9] = w;
        static const u8 gid[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        w += (u32)sprintf((char *)buf + w, "9 0 obj\n<< /Length 8 >>\nstream\n");
        memcpy(buf + w, gid, 8); w += 8;
        w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    }
    offs[11] = w;
    w += (u32)sprintf((char *)buf + w, "11 0 obj\n<< /Font << /F1 4 0 R >> >>\nendobj\n");
    u32 xref_off = w;
    w += (u32)sprintf((char *)buf + w, "xref\n0 12\n0000000000 65535 f \n");
    for (u32 i = 1; i <= 11; i++) {
        if (i == 10 || (mode != 3 && (i == 8 || i == 9)))
            w += (u32)sprintf((char *)buf + w, "0000000000 65535 f \n");
        else
            w += (u32)sprintf((char *)buf + w, "%010u 00000 n \n", offs[i]);
    }
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 12 /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n", xref_off);
    return w;
}

static void test_p5_synthetic(void) {
    pdf_doc_t doc;
    u8 arena[1024 * 1024];
    u8 out[4096];
    u32 olen = 0;
    pdf_page_stats_t st;
    pdf_run_t runs[16];
    u32 nruns = 0;
    int rc;
    static u8 m0[8192], m1[8192], m2[8192], m3[8192];
    u32 l0 = build_type0_pdf(m0, 0);
    u32 l1 = build_type0_pdf(m1, 1);
    u32 l2 = build_type0_pdf(m2, 2);
    u32 l3 = build_type0_pdf(m3, 3);
    /* CJK literals as hex escapes (source encoding independent). */
    static const u8 ZHONGWEN_CESHI[] = {
        0xE4, 0xB8, 0xAD, 0xE6, 0x96, 0x87, 0xE6, 0xB5, 0x8B, 0xE8, 0xAF, 0x95, '\n'};
    static const u8 ZHONGWEN[] = {0xE4, 0xB8, 0xAD, 0xE6, 0x96, 0x87, 0};
    static const u8 CESHI[] = {0xE6, 0xB5, 0x8B, 0xE8, 0xAF, 0x95, 0};

    /* mode 0: horizontal Type0, /W widths drive run x */
    rc = pdf_open(&doc, m0, l0, arena, sizeof(arena));
    CK(rc == PDF_OK, "P5 syn mode0: Type0 pdf opens");
    if (rc == PDF_OK) {
        CK(pdf_page_count(&doc) == 1, "P5 syn mode0: 1 page");
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 16, &nruns, 0, 0, 0);
        CK(rc == PDF_OK && olen == 13 && memcmp(out, ZHONGWEN_CESHI, 13) == 0,
           "P5 syn mode0: extracts CJK + newline (13 bytes)");
        CK(count_fffd(out, olen) == 0, "P5 syn mode0: no U+FFFD");
        CK(nruns == 4, "P5 syn mode0: 4 per-glyph runs");
        bool ok = nruns == 4 && runs[0].off == 0 && runs[0].len == 3
                  && runs[0].x == 100000 && runs[0].y == 700000 && runs[0].size == 24000;
        CK(ok, "P5 syn mode0: run0 off/len/x/y/size 0/3/100000/700000/24000");
        ok = nruns == 4 && runs[1].x == 124000 && runs[2].x == 136000 && runs[3].x == 160000;
        CK(ok, "P5 syn mode0: /W advances run x 124000/136000/160000 (CID1=500)");
        CK(count_query(out, olen, (const char *)ZHONGWEN) == 1, "P5 syn mode0: search CJK word count 1");
        CK(count_query(out, olen, (const char *)CESHI) == 1, "P5 syn mode0: search CJK word 2 count 1");
        /* font metadata, read directly (pdf_font_load is in the .inc) */
        pdf_font_t f;
        f.objnum = 4;
        pdf_font_load(&doc, &f);
        CK(f.is_type0 == 1 && f.enc_identity == 1 && f.wmode == 0 && f.desc_type == 2,
           "P5 syn mode0: font Type0/Identity-H/horiz/CIDFontType2");
        CK(f.has_csi == 1 && f.csi_ok == 1 && f.gidmap == 1,
           "P5 syn mode0: CSI present+ok, CIDToGIDMap Identity");
        CK(f.nw == 3 && f.wtab && f.wtab[1].first == 1 && f.wtab[1].w == 500,
           "P5 syn mode0: /W table 3 ranges, CID1 width 500");
        CK(f.reg[0] == 'A' && f.ord[0] == 'G' && f.suppl == 5,
           "P5 syn mode0: CSI Adobe/GB1/5");
    }
    /* mode 1: vertical (WMode 1, /W2) */
    rc = pdf_open(&doc, m1, l1, arena, sizeof(arena));
    CK(rc == PDF_OK, "P5 syn mode1: vertical Type0 pdf opens");
    if (rc == PDF_OK) {
        static const u8 VERT[] = {0xE4, 0xB8, 0xAD, '\n', 0xE6, 0x96, 0x87, '\n',
                                  0xE6, 0xB5, 0x8B, '\n', 0xE8, 0xAF, 0x95, '\n'};
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 16, &nruns, 0, 0, 0);
        CK(rc == PDF_OK && olen == 16 && memcmp(out, VERT, 16) == 0,
           "P5 syn mode1: vertical text one glyph per line (16 bytes)");
        CK(nruns == 4, "P5 syn mode1: 4 per-glyph runs");
        bool ok = nruns == 4 && runs[0].x == 500000 && runs[0].y == 700000
                  && runs[1].y == 676000 && runs[2].y == 652000 && runs[3].y == 628000;
        CK(ok, "P5 syn mode1: run y 700000/676000/652000/628000 (DW2=1000)");
        CK(count_query(out, olen, (const char *)ZHONGWEN) == 0,
           "P5 syn mode1: multi-char CJK query spans newlines, count 0 (boundary)");
        pdf_font_t f; f.objnum = 4;
        pdf_font_load(&doc, &f);
        CK(f.wmode == 1 && f.nw2 == 1 && f.dw2 == 1000,
           "P5 syn mode1: font WMode 1, /W2 1 range, DW2 1000");
    }
    /* mode 2: no ToUnicode -- unmapped CIDs degrade to U+FFFD, no crash */
    rc = pdf_open(&doc, m2, l2, arena, sizeof(arena));
    CK(rc == PDF_OK, "P5 syn mode2: no-ToUnicode Type0 pdf opens");
    if (rc == PDF_OK) {
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 16, &nruns, 0, 0, 0);
        CK(rc == PDF_OK && olen == 13, "P5 syn mode2: 4 FFFD + newline (13 bytes)");
        CK(count_fffd(out, olen) == 4, "P5 syn mode2: unmapped CIDs are U+FFFD, not Latin-1");
        CK(nruns == 4, "P5 syn mode2: 4 per-glyph runs");
    }
    /* mode 3: CIDFontType0, no CSI, indirect /W, stream CIDToGIDMap */
    rc = pdf_open(&doc, m3, l3, arena, sizeof(arena));
    CK(rc == PDF_OK, "P5 syn mode3: CIDFontType0 pdf opens");
    if (rc == PDF_OK) {
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 16, &nruns, 0, 0, 0);
        CK(rc == PDF_OK && olen == 13 && memcmp(out, ZHONGWEN_CESHI, 13) == 0,
           "P5 syn mode3: extracts CJK + newline (13 bytes)");
        CK(nruns == 4, "P5 syn mode3: 4 per-glyph runs");
        bool ok = nruns == 4 && runs[1].x == 124000 && runs[2].x == 136000 && runs[3].x == 160000;
        CK(ok, "P5 syn mode3: indirect /W advances run x 124000/136000/160000");
        pdf_font_t f; f.objnum = 4;
        pdf_font_load(&doc, &f);
        CK(f.desc_type == 1 && f.gidmap == 2 && f.has_csi == 0 && f.csi_ok == 0,
           "P5 syn mode3: font CIDFontType0, stream CIDToGIDMap, no CSI (degraded)");
        CK(f.nw == 3 && f.wtab && f.wtab[1].w == 500,
           "P5 syn mode3: indirect /W table 3 ranges, CID1 width 500");
    }
}

/* P5: real-structure Type0 samples d/e/f (tools/pdf-samples/) agree with
   the reference (tools/pdf_ref.py --out) byte for byte, and per-glyph
   run positions match the hand-derived /W values. */
static void test_p5_samples(const char *dir) {
    const char *stems[4] = {"d", "e", "f", "i"};   /* i = s93 real embedded-font CJK */
    u32 exp_nruns[4] = {10, 6, 4, 9};
    /* expected p0 first run (off len x y size) -- from pdf_ref.py --runs-out */
    i32 exp_first[4][5] = {
        {0, 3, 100000, 700000, 24000},
        {0, 3, 500000, 700000, 24000},
        {0, 3, 100000, 700000, 24000},
        {0, 3, 72000, 720000, 36000},
    };
    for (int k = 0; k < 4; k++) {
        char path[512], gpath[512];
        snprintf(path, sizeof(path), "%s/%s.pdf", dir, stems[k]);
        snprintf(gpath, sizeof(gpath), "%s/expected/%s.golden", dir, stems[k]);
        u32 flen = 0, glen = 0;
        u8 *data = read_file(path, &flen);
        u8 *golden = read_file(gpath, &glen);
        char msg[256];
        snprintf(msg, sizeof(msg), "P5 sample %s: file+golden load", stems[k]);
        CK(data != 0 && golden != 0, msg);
        if (!data || !golden) { free(data); free(golden); continue; }
        pdf_doc_t doc;
        u8 *arena = (u8 *)malloc(32u * 1024u * 1024u);
        int rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        snprintf(msg, sizeof(msg), "P5 sample %s: pdf_open ok", stems[k]);
        CK(rc == PDF_OK, msg);
        if (rc != PDF_OK) { free(data); free(golden); free(arena); continue; }
        snprintf(msg, sizeof(msg), "P5 sample %s: xref table form, 1 page", stems[k]);
        CK(doc.xref_is_stream == 0 && pdf_page_count(&doc) == 1, msg);
        u8 *out = (u8 *)malloc(1024u * 1024u);
        pdf_run_t *runs = (pdf_run_t *)malloc(2048u * sizeof(pdf_run_t));
        u32 olen = 0, nruns = 0;
        pdf_page_stats_t st;
        int prc = pdf_page_text_runs(&doc, 0, out, 1024u * 1024u, &olen, &st,
                                     runs, 2048, &nruns, 0, 0, 0);
        snprintf(msg, sizeof(msg), "P5 sample %s: p0 golden byte-equal", stems[k]);
        CK(prc == PDF_OK && golden_page_eq(golden, glen, 0, out, olen), msg);
        snprintf(msg, sizeof(msg), "P5 sample %s p0: nruns %u", stems[k], exp_nruns[k]);
        CK(nruns == exp_nruns[k], msg);
        bool ok = nruns > 0 && runs[0].off == (u32)exp_first[k][0]
                  && runs[0].len == (u32)exp_first[k][1]
                  && runs[0].x == exp_first[k][2] && runs[0].y == exp_first[k][3]
                  && runs[0].size == exp_first[k][4];
        snprintf(msg, sizeof(msg), "P5 sample %s p0: first run matches reference", stems[k]);
        CK(ok, msg);
        if (k == 0) {
            ok = nruns == 10 && runs[1].x == 124000 && runs[2].x == 136000 && runs[3].x == 160000;
            CK(ok, "P5 sample d: /W advances run x 124000/136000/160000");
            CK(count_fffd(out, olen) == 1, "P5 sample d: exactly 1 U+FFFD (unmapped CID)");
            static const u8 ZW[] = {0xE4, 0xB8, 0xAD, 0xE6, 0x96, 0x87, 0};
            static const u8 NH[] = {0xE4, 0xBD, 0xA0, 0xE5, 0xA5, 0xBD, 0};
            CK(count_query(out, olen, (const char *)ZW) == 1, "P5 sample d: search CJK count 1");
            CK(count_query(out, olen, (const char *)NH) == 1, "P5 sample d: search CJK 2 count 1");
        }
        if (k == 1) {
            bool ok2 = nruns == 6 && runs[1].y == 676000 && runs[2].y == 652000
                       && runs[4].x == 460000 && runs[4].y == 700000;
            CK(ok2, "P5 sample e: vertical run y 676000/652000, 2nd column x 460000");
            static const u8 ZH[] = {0xE4, 0xB8, 0xAD, 0};
            CK(count_query(out, olen, (const char *)ZH) == 1, "P5 sample e: single-glyph CJK search count 1");
        }
        if (k == 2) {
            bool ok2 = nruns == 4 && runs[1].x == 124000 && runs[2].x == 136000;
            CK(ok2, "P5 sample f: indirect /W run x 124000/136000");
        }
        free(runs); free(out); free(data); free(golden); free(arena);
    }
}


/* ---- P6: images/XObject ---- */
/* Synthetic twin (mirror of user/pdfview.c build_p6_twin_pdf):
   2x2 DeviceGray raw image + "Hi" text, cm 200 0 0 150 100 400.
   Reference (tools/pdf_ref.py): text "Hi\n[图片 1: 2x2]\n" (19 bytes),
   image record off=3 len=15 x=100000 y=400000 w=200000 h=150000. */
static u32 build_p6_twin_pdf(u8 *buf) {
    u32 w = 0;
    u32 offs[8];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources 7 0 R /Contents 5 0 R >>";
    objs[6] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    objs[7] = "<< /Font << /F1 6 0 R >> /XObject << /ImG 4 0 R >> >>";
    w += (u32)sprintf((char *)buf + w, "%%PDF-1.4\n");
    for (int i = 1; i <= 3; i++) {
        offs[i] = w;
        w += (u32)sprintf((char *)buf + w, "%d 0 obj\n%s\nendobj\n", i, objs[i]);
    }
    static const u8 px[4] = {0, 85, 170, 255};
    offs[4] = w;
    w += (u32)sprintf((char *)buf + w, "4 0 obj\n<< /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length 4 >>\nstream\n");
    memcpy(buf + w, px, 4); w += 4;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    static const char sd[] = "BT /F1 24 Tf 1 0 0 1 100 700 Tm (Hi) Tj ET\nq 200 0 0 150 100 400 cm /ImG Do Q";
    offs[5] = w;
    u32 sl = (u32)strlen(sd);
    w += (u32)sprintf((char *)buf + w, "5 0 obj\n<< /Length %u >>\nstream\n", sl);
    memcpy(buf + w, sd, sl); w += sl;
    w += (u32)sprintf((char *)buf + w, "\nendstream\nendobj\n");
    for (int i = 6; i <= 7; i++) {
        offs[i] = w;
        w += (u32)sprintf((char *)buf + w, "%d 0 obj\n%s\nendobj\n", i, objs[i]);
    }
    u32 xref_off = w;
    w += (u32)sprintf((char *)buf + w, "xref\n0 8\n0000000000 65535 f \n");
    for (int i = 1; i <= 7; i++)
        w += (u32)sprintf((char *)buf + w, "%010u 00000 n \n", offs[i]);
    w += (u32)sprintf((char *)buf + w, "trailer\n<< /Size 8 /Root 1 0 R >>\nstartxref\n%u\n%%%%EOF\n", xref_off);
    return w;
}
/* Offset of the marker "[图片 N:" in extracted text, or 0xFFFFFFFF. */
static u32 find_marker(const u8 *out, u32 olen, u32 n) {
    u8 pat[16]; u32 pl = 0;
    pat[pl++] = '['; pat[pl++] = 0xE5; pat[pl++] = 0x9B; pat[pl++] = 0xBE;
    pat[pl++] = 0xE7; pat[pl++] = 0x89; pat[pl++] = 0x87; pat[pl++] = ' ';
    char d[8]; int dn = snprintf(d, sizeof(d), "%u", n);
    for (int i = 0; i < dn; i++) pat[pl++] = (u8)d[i];
    pat[pl++] = ':';
    for (u32 i = 0; i + pl <= olen; i++)
        if (memcmp(out + i, pat, pl) == 0) return i;
    return 0xFFFFFFFFu;
}
/* RGB pixel within tolerance of an expected color. */
static bool px_near(const u8 *rgb, u32 w, u32 x, u32 y, int r, int g, int b, int tol) {
    const u8 *p = rgb + (y * w + x) * 3u;
    int dr = (int)p[0] - r, dg = (int)p[1] - g, db = (int)p[2] - b;
    if (dr < 0) dr = -dr; if (dg < 0) dg = -dg; if (db < 0) db = -db;
    return dr <= tol && dg <= tol && db <= tol;
}

static void test_p6_synthetic(void) {
    u8 *buf = (u8 *)malloc(65536);
    u32 blen = build_p6_twin_pdf(buf);
    pdf_doc_t doc;
    u8 arena[1024 * 1024];
    int rc = pdf_open(&doc, buf, blen, arena, sizeof(arena));
    CK(rc == PDF_OK, "P6 syn twin: pdf opens");
    if (rc != PDF_OK) { free(buf); return; }
    CK(pdf_page_count(&doc) == 1, "P6 syn twin: 1 page");
    u8 *out = (u8 *)malloc(1024u * 1024u);
    pdf_img_t imgs[16];
    u32 olen = 0, nimgs = 0;
    pdf_page_stats_t st;
    int prc = pdf_page_text_runs(&doc, 0, out, 1024u * 1024u, &olen, &st,
                                 0, 0, 0, imgs, 16, &nimgs);
    static const u8 EXP[] = {'H', 'i', '\n', '[', 0xE5, 0x9B, 0xBE, 0xE7, 0x89, 0x87,
                             ' ', '1', ':', ' ', '2', 'x', '2', ']', '\n'};
    CK(prc == PDF_OK && olen == 19 && memcmp(out, EXP, 19) == 0,
       "P6 syn twin: text byte-equal (Hi + marker, 19 bytes)");
    CK(nimgs == 1, "P6 syn twin: nimgs 1");
    bool ok = nimgs == 1 && imgs[0].off == 3 && imgs[0].len == 15
           && imgs[0].x == 100000 && imgs[0].y == 400000
           && imgs[0].w == 200000 && imgs[0].h == 150000
           && imgs[0].wpx == 2 && imgs[0].hpx == 2
           && imgs[0].cs == PDF_IMG_CS_GRAY && imgs[0].status == PDF_IMG_OK
           && imgs[0].rgb != 0;
    CK(ok, "P6 syn twin: image record off/len/rect/2x2/gray/ok");
    ok = nimgs == 1 && imgs[0].rgb
      && imgs[0].rgb[0] == 0 && imgs[0].rgb[1] == 0 && imgs[0].rgb[2] == 0
      && imgs[0].rgb[3] == 85 && imgs[0].rgb[4] == 85 && imgs[0].rgb[5] == 85
      && imgs[0].rgb[6] == 170 && imgs[0].rgb[7] == 170 && imgs[0].rgb[8] == 170
      && imgs[0].rgb[9] == 255 && imgs[0].rgb[10] == 255 && imgs[0].rgb[11] == 255;
    CK(ok, "P6 syn twin: gray pixels 0/85/170/255 exact");
    /* NULL images buffer: same text, still counted (the search path) */
    u32 olen2 = 0, nimgs2 = 0;
    int prc2 = pdf_page_text_runs(&doc, 0, out, 1024u * 1024u, &olen2, &st,
                                  0, 0, 0, 0, 0, &nimgs2);
    CK(prc2 == PDF_OK && olen2 == 19 && memcmp(out, EXP, 19) == 0,
       "P6 syn twin: NULL images, same text");
    CK(nimgs2 == 1, "P6 syn twin: NULL images, still counted");
    /* progressive-JPEG detector on hand-built marker byte arrays (no full
       progressive JPEG is hand-built anywhere in this step) */
    static const u8 JPG_PROG[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10,
        'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
        0xFF, 0xC2, 0x00, 0x11, 8, 0, 60, 0, 80, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
    static const u8 JPG_BASE[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10,
        'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
        0xFF, 0xC0, 0x00, 0x11, 8, 0, 60, 0, 80, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
    static const u8 NOT_JPG[] = {0x00, 0x01, 0x02, 0x03};
    static const u8 JPG_SOI[] = {0xFF, 0xD8};
    CK(pdf_jpeg_dct_status(JPG_PROG, sizeof(JPG_PROG)) == PDF_IMG_OK,
       "s93 dct status: SOF2 marker -> progressive ok (0)");
    CK(pdf_jpeg_dct_status(JPG_BASE, sizeof(JPG_BASE)) == PDF_IMG_OK,
       "P6 dct status: SOF0 marker -> baseline ok (0)");
    CK(pdf_jpeg_dct_status(NOT_JPG, sizeof(NOT_JPG)) == PDF_IMG_ERR_DECODE,
       "P6 dct status: not a JPEG -> decode failed (3)");
    CK(pdf_jpeg_dct_status(JPG_SOI, sizeof(JPG_SOI)) == PDF_IMG_ERR_DECODE,
       "P6 dct status: SOI only, no SOF -> decode failed (3)");
    free(out); free(buf);
}

/* P6: samples g (baseline JPEG photo) and h (gray + CMYK + progressive)
   agree with tools/pdf_ref.py --out / --images-out byte for byte. */
static void test_p6_samples(const char *dir) {
    const char *stems[2] = {"g", "h"};
    for (int k = 0; k < 2; k++) {
        char path[512], gpath[512];
        snprintf(path, sizeof(path), "%s/%s.pdf", dir, stems[k]);
        snprintf(gpath, sizeof(gpath), "%s/expected/%s.golden", dir, stems[k]);
        u32 flen = 0, glen = 0;
        u8 *data = read_file(path, &flen);
        u8 *golden = read_file(gpath, &glen);
        char msg[256];
        snprintf(msg, sizeof(msg), "P6 sample %s: file+golden load", stems[k]);
        CK(data != 0 && golden != 0, msg);
        if (!data || !golden) { free(data); free(golden); continue; }
        pdf_doc_t doc;
        u8 *arena = (u8 *)malloc(32u * 1024u * 1024u);
        int rc = pdf_open(&doc, data, flen, arena, 32u * 1024u * 1024u);
        snprintf(msg, sizeof(msg), "P6 sample %s: pdf_open ok", stems[k]);
        CK(rc == PDF_OK, msg);
        if (rc != PDF_OK) { free(data); free(golden); free(arena); continue; }
        snprintf(msg, sizeof(msg), "P6 sample %s: xref table form, 1 page", stems[k]);
        CK(doc.xref_is_stream == 0 && pdf_page_count(&doc) == 1, msg);
        u8 *out = (u8 *)malloc(1024u * 1024u);
        pdf_img_t imgs[16];
        u32 olen = 0, nimgs = 0;
        pdf_page_stats_t st;
        int prc = pdf_page_text_runs(&doc, 0, out, 1024u * 1024u, &olen, &st,
                                     0, 0, 0, imgs, 16, &nimgs);
        snprintf(msg, sizeof(msg), "P6 sample %s: p0 golden byte-equal (with images)", stems[k]);
        CK(prc == PDF_OK && golden_page_eq(golden, glen, 0, out, olen), msg);
        if (k == 0) {
            CK(nimgs == 1, "P6 sample g: nimgs 1");
            bool ok = nimgs == 1 && imgs[0].off == 48 && imgs[0].len == 19
                   && imgs[0].x == 100000 && imgs[0].y == 400000
                   && imgs[0].w == 200000 && imgs[0].h == 150000
                   && imgs[0].wpx == 160 && imgs[0].hpx == 120
                   && imgs[0].cs == PDF_IMG_CS_RGB && imgs[0].status == PDF_IMG_OK
                   && imgs[0].rgb != 0
                   && find_marker(out, olen, 1) == imgs[0].off;
            CK(ok, "P6 sample g: image record off 48/len 19/rect/160x120/RGB/ok");
            ok = nimgs == 1 && imgs[0].rgb
              && px_near(imgs[0].rgb, 160, 40, 30, 255, 0, 0, 16)
              && px_near(imgs[0].rgb, 160, 120, 30, 0, 200, 0, 16)
              && px_near(imgs[0].rgb, 160, 40, 90, 0, 0, 255, 16)
              && px_near(imgs[0].rgb, 160, 120, 90, 255, 220, 0, 16);
            CK(ok, "P6 sample g: JPEG quadrants red/green(200)/blue/yellow(220) (tol 16)");
            u32 olen2 = 0, nimgs2 = 0;
            int prc2 = pdf_page_text_runs(&doc, 0, out, 1024u * 1024u, &olen2, &st,
                                         0, 0, 0, 0, 0, &nimgs2);
            CK(prc2 == PDF_OK && golden_page_eq(golden, glen, 0, out, olen2),
               "P6 sample g: NULL images, golden byte-equal");
            CK(nimgs2 == 1, "P6 sample g: NULL images, still counted");
        } else {
            CK(nimgs == 3, "P6 sample h: nimgs 3");
            bool ok = nimgs == 3
                   && imgs[0].x == 100000 && imgs[0].y == 560000
                   && imgs[0].w == 128000 && imgs[0].h == 96000
                   && imgs[0].wpx == 64 && imgs[0].hpx == 48
                   && imgs[0].cs == PDF_IMG_CS_GRAY && imgs[0].status == PDF_IMG_OK
                   && imgs[0].rgb != 0
                   && find_marker(out, olen, 1) == imgs[0].off;
            CK(ok, "P6 sample h: img0 gray gradient rect/64x48/gray/ok");
            ok = nimgs == 3 && imgs[0].rgb
              && imgs[0].rgb[0] == 0 && imgs[0].rgb[1] == 0 && imgs[0].rgb[2] == 0
              && imgs[0].rgb[(47 * 64 + 63) * 3] == 255
              && imgs[0].rgb[(0 * 64 + 32) * 3] >= 125 && imgs[0].rgb[(0 * 64 + 32) * 3] <= 133
              && imgs[0].rgb[(0 * 64 + 32) * 3 + 1] == imgs[0].rgb[(0 * 64 + 32) * 3]
              && imgs[0].rgb[(0 * 64 + 32) * 3 + 2] == imgs[0].rgb[(0 * 64 + 32) * 3];
            CK(ok, "P6 sample h: img0 gradient pixels 0 / 255 / mid ~129, R=G=B");
            ok = nimgs == 3
              && imgs[1].x == 100000 && imgs[1].y == 460000
              && imgs[1].w == 64000 && imgs[1].h == 48000
              && imgs[1].wpx == 32 && imgs[1].hpx == 24
              && imgs[1].cs == PDF_IMG_CS_CMYK && imgs[1].status == PDF_IMG_OK
              && imgs[1].rgb != 0
              && find_marker(out, olen, 2) == imgs[1].off;
            CK(ok, "s93 sample h: img1 CMYK rect/32x24/cmyk/ok, pixels decoded");
            ok = nimgs == 3
              && imgs[2].x == 100000 && imgs[2].y == 300000
              && imgs[2].w == 160000 && imgs[2].h == 120000
              && imgs[2].wpx == 80 && imgs[2].hpx == 60
              && imgs[2].cs == PDF_IMG_CS_RGB && imgs[2].status == PDF_IMG_OK
              && imgs[2].rgb != 0
              && find_marker(out, olen, 3) == imgs[2].off;
            CK(ok, "s93 sample h: img2 progressive JPEG rect/80x60/RGB/ok, pixels decoded");
        }
        free(out); free(data); free(golden); free(arena);
    }
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "tools/pdf-samples";
    printf("== PDF P1+P3+P4+P5+P6 host test ==\n");
    test_synthetic();
    test_runs_synthetic();
    test_p4_synthetic();
    test_p4_big();
    test_p5_synthetic();
    test_p6_synthetic();

    char probe[512];
    snprintf(probe, sizeof(probe), "%s/a.pdf", dir);
    u32 dummy = 0;
    u8 *p = read_file(probe, &dummy);
    if (!p) {
        printf("PDF SAMPLES MISSING (%s not found) -- sample assertions SKIPPED\n", probe);
        printf("synthetic tests still gate the build.\n");
    } else {
        free(p);
        const char *phrases_a[] = {"fonts-conf", "Name", "fonts.conf", "Synopsis", "/etc/fonts/fonts.conf"};
        test_sample(dir, "a", 596, 40, 555, 1, 18, 0, 1, 3308, 30, 8, phrases_a, 5);
        test_sample(dir, "b", 661, 551, 109, 1, 7, 109, 1, 9567, 106, 38, 0, 0); /* P6: 41 -> 38, q/Q/cm are known ops now */
        test_sample(dir, "c", 228, 227, 0, 1, 29, 851, 0, 4751, 44, 0, 0, 0);
        test_runs_samples(dir);
        test_p4_samples(dir);
        test_p5_samples(dir);
        test_p6_samples(dir);
    }
    printf("PDF HOST TEST: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
