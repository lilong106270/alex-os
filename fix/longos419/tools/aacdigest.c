/* aacdigest - host reference tool for the MSE AAC glue (streaming
 * G3). Links the same src/fmp4.c + src/aacdec.c + src/aacdec_glue.c
 * the kernel uses, feeds the mp4a track's samples through the glue
 * in file order (optionally only the first N samples), and prints
 * the accounting the guest reports on serial:
 *   AACDIGEST frames=.. samples=.. digest=<16 hex> sr=.. ch=.. errors=..
 * Optionally writes the decoded interleaved s16 PCM to a file for
 * the statistical three-way check against ffmpeg.
 * Usage: aacdigest <file.m4s> [max_samples] [pcm_out]
 * Exit: 0 ok, 1 usage/io, 2 parse/open error. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fmp4.h"
#include "../src/aacdec.h"
#include "../src/aacdec_glue.h"

static unsigned char *read_all(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror("open"); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(sz > 0 ? sz : 1);
    if (sz > 0 && fread(b, 1, sz, f) != (size_t)sz) { perror("read"); exit(1); }
    fclose(f);
    *n = sz;
    return b;
}

static aacdec_t dec;          /* direct decoder handle for PCM out */
static short pcmbuf[1024 * 2];

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: aacdigest <file.m4s> [max_samples] [pcm_out]\n");
        return 1;
    }
    long max_samples = argc > 2 ? atol(argv[2]) : -1;
    const char *pcm_path = argc > 3 ? argv[3] : NULL;
    long n;
    unsigned char *buf = read_all(argv[1], &n);

    static fmp4_init_t init;
    static fmp4_seg_t seg;
    int r = fmp4_parse_init(buf, (u32)n, &init);
    if (r < 0) { fprintf(stderr, "init parse err %d\n", r); return 2; }
    int ti = -1;
    for (u32 i = 0; i < init.n_tracks; i++)
        if (init.tracks[i].codec == FMP4_CODEC_MP4A) { ti = (int)i; break; }
    if (ti < 0) { fprintf(stderr, "no mp4a track\n"); return 2; }

    aacdec_glue_t *g = aacdec_glue_open_esds(init.tracks[ti].config,
                                             init.tracks[ti].config_len);
    if (!g) { fprintf(stderr, "glue open failed\n"); return 2; }
    /* The PCM dump decodes a second time through a bare decoder
     * instance: same code path, same PCM the glue digested. */
    FILE *out = NULL;
    int pcm_ok = 0;
    if (pcm_path) {
        out = fopen(pcm_path, "wb");
        if (!out) { perror("pcm_out"); return 1; }
        pcm_ok = aacdec_open_esds(&dec, init.tracks[ti].config,
                                  init.tracks[ti].config_len) >= 0;
        if (!pcm_ok) { fprintf(stderr, "pcm decoder open failed\n"); return 2; }
    }

    long fed = 0;
    int feed_err = 0;
    u64 pos = init.init_len;
    while (pos < (u64)n && !feed_err) {
        int consumed = fmp4_parse_segment(&init, buf + pos, (u32)(n - pos),
                                          pos, &seg);
        if (consumed <= 0) break;
        for (u32 i = 0; i < seg.n_samples; i++) {
            fmp4_sample_t *s = &seg.samples[i];
            if (s->track_idx != (u8)ti) continue;
            if (max_samples >= 0 && fed >= max_samples) { feed_err = 0; goto done; }
            int rc = aacdec_glue_feed(g, buf + s->offset, s->size);
            if (rc < 0) { feed_err = rc; break; }
            if (pcm_ok) {
                int rr = aacdec_decode(&dec, buf + s->offset, s->size, pcmbuf);
                if (rr < 0) { fprintf(stderr, "pcm decode err %d\n", rr); return 2; }
                fwrite(pcmbuf, sizeof(short), (size_t)rr * dec.channels, out);
            }
            fed++;
        }
        pos += (u64)consumed;
    }
done:
    if (out) fclose(out);
    u32 frames, sr, ch, errors;
    u64 samples, digest;
    aacdec_glue_stats(g, &frames, &samples, &digest, &sr, &ch, &errors);
    printf("AACDIGEST frames=%u samples=%llu digest=%016llx sr=%u ch=%u "
           "errors=%u feed_err=%d\n",
           frames, (unsigned long long)samples,
           (unsigned long long)digest, sr, ch, errors, feed_err);
    aacdec_glue_close(g);
    return feed_err ? 2 : 0;
}
