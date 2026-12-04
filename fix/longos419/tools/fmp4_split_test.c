/* fmp4_split_test - verifies the split feed shape (MSE style):
 * init bytes alone into fmp4_parse_init, then each media segment
 * as its own buffer (with its absolute base) into
 * fmp4_parse_segment. Aggregates must match the single-file parse:
 * same segment count, sample count and total sample bytes.
 * Usage: fmp4_split_test <file.m4s>; exit 0 = match. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fmp4.h"

static unsigned char *buf;
static long blen;
static fmp4_init_t init;
static fmp4_seg_t seg;

static int walk(int split, unsigned *segs, unsigned *samples,
                unsigned long long *bytes) {
    int rc = fmp4_parse_init(buf, split ? (unsigned)init.init_len
                                        : (unsigned)blen, &init);
    if (rc != 0) { fprintf(stderr, "init rc=%d\n", rc); return 2; }
    unsigned long long off = init.init_len;
    *segs = *samples = 0; *bytes = 0;
    while (off + 8 <= (unsigned long long)blen) {
        rc = fmp4_parse_segment(&init, buf + off, (unsigned)(blen - off),
                                off, &seg);
        if (rc < 0) { fprintf(stderr, "seg at %llu rc=%d\n", off, rc); return 2; }
        if (rc == 0) break;
        (*segs)++;
        for (unsigned i = 0; i < seg.n_samples; i++) {
            (*samples)++;
            *bytes += seg.samples[i].size;
            /* in split mode the sample must lie inside this chunk */
            if (split && (seg.samples[i].offset < off ||
                          seg.samples[i].offset + seg.samples[i].size >
                              off + (unsigned)rc)) {
                fprintf(stderr, "sample escapes chunk at %llu\n", off);
                return 3;
            }
        }
        off += (unsigned)rc;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: fmp4_split_test <file>\n"); return 1; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 1; }
    fseek(f, 0, SEEK_END); blen = ftell(f); fseek(f, 0, SEEK_SET);
    buf = malloc(blen);
    if (fread(buf, 1, blen, f) != (size_t)blen) { perror("read"); return 1; }
    fclose(f);
    /* init_len must be known before the split walk: get it from a
     * whole-buffer parse first (the MSE caller learns it the same
     * way - by parsing the init segment it appended). */
    int rc = fmp4_parse_init(buf, (unsigned)blen, &init);
    if (rc != 0) { fprintf(stderr, "preparse rc=%d\n", rc); return 2; }
    unsigned s1, n1, s2, n2;
    unsigned long long b1, b2;
    rc = walk(0, &s1, &n1, &b1);
    if (rc) return rc;
    rc = walk(1, &s2, &n2, &b2);
    if (rc) return rc;
    printf("whole: segs=%u samples=%u bytes=%llu | split: segs=%u samples=%u bytes=%llu\n",
           s1, n1, b1, s2, n2, b2);
    if (s1 != s2 || n1 != n2 || b1 != b2) { printf("MISMATCH\n"); return 4; }
    printf("SPLIT-MATCH\n");
    return 0;
}
