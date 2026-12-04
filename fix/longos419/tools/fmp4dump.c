/* fmp4dump - host reference tool for the fMP4 parser (streaming G1).
 * Links the same src/fmp4.c the kernel/probes use and prints the
 * parsed structure in a stable, diff-friendly text form:
 *   INIT brand=.. movie_ts=.. movie_dur=.. init_len=.. tracks=..
 *   TRACK i id=.. kind=.. codec=.. ts=.. dur=.. w=.. h=.. ch=.. sr=..
 *         cfg=<tag>:<len> trex=<dur>/<size>/<flags>
 *   SEG at=<off> seq=.. sidx=<refs|-> mdat=<off>+<len> samples=..
 *   S t<idx> off=.. size=.. dur=.. dts=.. pts=.. sync=..
 * Usage: fmp4dump <file.m4s> [--seg-detail]
 * Exit: 0 ok, 2 parse error (message on stderr). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fmp4.h"

static unsigned char *buf;
static long blen;

static const char *kind_name(unsigned k) {
    return k == FMP4_KIND_VIDEO ? "video" : k == FMP4_KIND_AUDIO ? "audio" : "other";
}
static const char *codec_name(unsigned c) {
    switch (c) {
    case FMP4_CODEC_AVC1: return "avc";
    case FMP4_CODEC_HEVC: return "hevc";
    case FMP4_CODEC_AV1: return "av1";
    case FMP4_CODEC_MP4A: return "aac";
    case FMP4_CODEC_OPUS: return "opus";
    case FMP4_CODEC_OTHER: return "other";
    default: return "unknown";
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: fmp4dump <file> [--seg-detail]\n"); return 1; }
    int detail = argc > 2 && strcmp(argv[2], "--seg-detail") == 0;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 1; }
    fseek(f, 0, SEEK_END);
    blen = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc(blen ? blen : 1);
    if (fread(buf, 1, blen, f) != (size_t)blen) { perror("read"); return 1; }
    fclose(f);

    static fmp4_init_t init;
    int rc = fmp4_parse_init(buf, (unsigned)blen, &init);
    if (rc != 0) { fprintf(stderr, "parse_init rc=%d\n", rc); return 2; }
    char brand[5] = { (char)(init.major_brand >> 24), (char)(init.major_brand >> 16),
                      (char)(init.major_brand >> 8), (char)init.major_brand, 0 };
    printf("INIT brand=%s movie_ts=%u movie_dur=%llu init_len=%llu tracks=%u\n",
           brand, init.movie_timescale,
           (unsigned long long)init.movie_duration,
           (unsigned long long)init.init_len, init.n_tracks);
    for (unsigned i = 0; i < init.n_tracks; i++) {
        const fmp4_track_t *t = &init.tracks[i];
        printf("TRACK %u id=%u kind=%s codec=%s tag=%s ts=%u dur=%llu w=%u h=%u ch=%u sr=%u cfg=%s:%u trex=%u/%u/%08x\n",
               i, t->track_id, kind_name(t->kind), codec_name(t->codec),
               t->codec_tag, t->timescale, (unsigned long long)t->duration,
               t->width, t->height, t->channels, t->sample_rate,
               t->config ? t->config_tag : "-", t->config_len,
               t->trex_duration, t->trex_size, t->trex_flags);
    }
    static fmp4_seg_t seg;
    unsigned long long off = init.init_len;
    int nseg = 0;
    while (off + 8 <= (unsigned long long)blen) {
        rc = fmp4_parse_segment(&init, buf + off, (unsigned)(blen - off), off, &seg);
        if (rc < 0) { fprintf(stderr, "parse_segment at %llu rc=%d\n", off, rc); return 2; }
        if (rc == 0) break;   /* mfra: no more segments */
        printf("SEG at=%llu seq=%u sidx=%s mdat=%llu+%llu samples=%u\n",
               off, seg.sequence_number,
               seg.has_sidx ? "yes" : "no",
               (unsigned long long)seg.mdat_off,
               (unsigned long long)seg.mdat_len, seg.n_samples);
        if (seg.has_sidx)
            printf("SIDX refid=%u ts=%u epts=%llu first_off=%u refs=%u ref0size=%u ref0dur=%u\n",
                   seg.sidx.reference_id, seg.sidx.timescale,
                   (unsigned long long)seg.sidx.earliest_pts,
                   seg.sidx.first_offset, seg.sidx.n_refs,
                   seg.sidx.n_refs ? seg.sidx.refs[0].size : 0,
                   seg.sidx.n_refs ? seg.sidx.refs[0].duration : 0);
        if (detail) {
            for (unsigned i = 0; i < seg.n_samples; i++) {
                const fmp4_sample_t *s = &seg.samples[i];
                printf("S t%u off=%llu size=%u dur=%u dts=%llu pts=%llu sync=%u\n",
                       s->track_idx, (unsigned long long)s->offset, s->size,
                       s->duration, (unsigned long long)s->dts,
                       (unsigned long long)s->pts, s->is_sync);
            }
        } else {
            /* compact per-track roll-up for cross-checks */
            for (unsigned t = 0; t < init.n_tracks; t++) {
                unsigned cnt = 0; unsigned long long sz = 0;
                unsigned long long first_off = 0; unsigned first_size = 0;
                for (unsigned i = 0; i < seg.n_samples; i++)
                    if (seg.samples[i].track_idx == t) {
                        if (cnt == 0) { first_off = seg.samples[i].offset; first_size = seg.samples[i].size; }
                        cnt++; sz += seg.samples[i].size;
                    }
                if (cnt)
                    printf("ROLL t%u n=%u bytes=%llu first_off=%llu first_size=%u\n",
                           t, cnt, sz, first_off, first_size);
            }
        }
        off += (unsigned)rc;
        nseg++;
    }
    printf("DONE segs=%d end=%lld filesize=%ld\n", nseg, off, blen);
    return 0;
}
