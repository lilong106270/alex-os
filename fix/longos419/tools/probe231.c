/* o231 guest smoke probe (streaming G1): parse /s1.m4s with the
 * same src/fmp4.c the host tool uses and print the structure
 * summary on stdout (serial via lxrun). The harness compares every
 * number against the host-side fmp4dump of the identical file.
 * Prints:
 *   P231 INIT tracks=<n> init_len=<n>
 *   P231 TRACK <i> <fourcc> ts=<n> w=<n> h=<n> ch=<n> sr=<n> cfg=<tag>:<len>
 *   P231 TFIRST <i> <first sample absolute offset>
 *   P231 TSAMPLES <i> <count>
 *   P231 TOTAL segs=<n> samples=<n> bytes=<n>
 *   P231 DONE (or P231 FAIL rc=<n> at=<stage>)
 */
#include <stdio.h>
#include <stdlib.h>
#include "../src/fmp4.h"

static unsigned char *buf;
static fmp4_init_t init;
static fmp4_seg_t seg;

int main(void) {
    FILE *f = fopen("/s1.m4s", "rb");
    if (!f) { printf("P231 FAIL rc=-100 at=open\n"); return 1; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc(n);
    if (!buf || fread(buf, 1, n, f) != (size_t)n) {
        printf("P231 FAIL rc=-101 at=read\n");
        return 1;
    }
    fclose(f);
    int rc = fmp4_parse_init(buf, (unsigned)n, &init);
    if (rc != 0) { printf("P231 FAIL rc=%d at=init\n", rc); return 1; }
    printf("P231 INIT tracks=%u init_len=%llu\n", init.n_tracks,
           (unsigned long long)init.init_len);
    for (unsigned i = 0; i < init.n_tracks; i++) {
        const fmp4_track_t *t = &init.tracks[i];
        printf("P231 TRACK %u %s ts=%u w=%u h=%u ch=%u sr=%u cfg=%s:%u\n",
               i, t->codec_tag, t->timescale, t->width, t->height,
               t->channels, t->sample_rate,
               t->config ? t->config_tag : "-", t->config_len);
    }
    unsigned long long off = init.init_len;
    unsigned segs = 0, samples = 0;
    unsigned long long bytes = 0;
    unsigned tcount[FMP4_MAX_TRACKS] = {0};
    unsigned long long tfirst[FMP4_MAX_TRACKS] = {0};
    while (off + 8 <= (unsigned long long)n) {
        rc = fmp4_parse_segment(&init, buf + off, (unsigned)(n - off),
                                off, &seg);
        if (rc < 0) { printf("P231 FAIL rc=%d at=seg%llu\n", rc, off); return 1; }
        if (rc == 0) break;
        segs++;
        for (unsigned i = 0; i < seg.n_samples; i++) {
            const fmp4_sample_t *s = &seg.samples[i];
            samples++;
            bytes += s->size;
            if (s->track_idx < FMP4_MAX_TRACKS) {
                if (tcount[s->track_idx] == 0) tfirst[s->track_idx] = s->offset;
                tcount[s->track_idx]++;
            }
        }
        off += (unsigned)rc;
    }
    for (unsigned i = 0; i < init.n_tracks; i++) {
        printf("P231 TFIRST %u %llu\n", i, tfirst[i]);
        printf("P231 TSAMPLES %u %u\n", i, tcount[i]);
    }
    printf("P231 TOTAL segs=%u samples=%u bytes=%llu\n", segs, samples, bytes);
    printf("P231 DONE\n");
    fflush(stdout);
    return 0;
}
