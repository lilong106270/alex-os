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
    /* bad startxref */
    rc = pdf_open(&doc, bad1, len1, arena, sizeof(arena));
    CK(rc != PDF_OK, "synthetic: bad startxref fails cleanly");
    /* bad xref offset */
    rc = pdf_open(&doc, bad2, len2, arena, sizeof(arena));
    CK(rc != PDF_OK, "synthetic: bad xref offset fails cleanly");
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
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 8, &nruns);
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
        rc = pdf_page_text_runs(&doc, 0, out, sizeof(out), &olen, &st, runs, 8, &nruns);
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
                                         runs, 2048, &nruns);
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

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "tools/pdf-samples";
    printf("== PDF P1+P3 host test ==\n");
    test_synthetic();
    test_runs_synthetic();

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
        test_sample(dir, "b", 661, 551, 109, 1, 7, 109, 1, 9567, 106, 41, 0, 0);
        test_sample(dir, "c", 228, 227, 0, 1, 29, 851, 0, 4751, 44, 0, 0, 0);
        test_runs_samples(dir);
    }
    printf("PDF HOST TEST: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
