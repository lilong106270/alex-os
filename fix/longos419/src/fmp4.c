/* fmp4.c - streaming G1: fragmented MP4 (ISO BMFF) parser.
 * Freestanding: no libc, only types.h (see fmp4.h for the model).
 * All multi-byte fields are big-endian. Every read is bounds-checked
 * against the caller buffer; malformed input returns a negative
 * error code, never a wild read. */
#include "fmp4.h"


static u16 rd16(const u8 *p) { return (u16)(((u16)p[0] << 8) | (u16)p[1]); }
static u32 rd32(const u8 *p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}
static u64 rd64(const u8 *p) { return ((u64)rd32(p) << 32) | (u64)rd32(p + 4); }
static bool tag_eq(const u8 *p, const char *t) {
    return p[0] == (u8)t[0] && p[1] == (u8)t[1] && p[2] == (u8)t[2] && p[3] == (u8)t[3];
}
/* Box type tag lives at box_start+4 (after the size word). */
static bool box_is(const u8 *d, u64 off, const char *t) {
    return tag_eq(d + off + 4, t);
}
static void tag_copy(char *dst, const u8 *p) {
    dst[0] = (char)p[0]; dst[1] = (char)p[1]; dst[2] = (char)p[2];
    dst[3] = (char)p[3]; dst[4] = 0;
}

/* One box header inside d[off..end). On success returns 0 and fills
 * *body (payload offset), *box_end (offset one past the box) and
 * *hdr (header size). size==1 -> 64-bit largesize; size==0 -> the
 * box extends to `end` (top-level mdat style). */
static int box_hdr(const u8 *d, u64 off, u64 end, u64 *body, u64 *box_end,
                   u32 *hdr) {
    if (off + 8 > end) return -2;
    u32 sz = rd32(d + off);
    u64 total;
    u32 h = 8;
    if (sz == 1) {
        if (off + 16 > end) return -2;
        total = rd64(d + off + 8);
        h = 16;
        if (total < 16) return -6;
    } else if (sz == 0) {
        total = end - off;
        if (total < 8) return -6;
    } else {
        if (sz < 8) return -6;
        total = sz;
    }
    if (total > end - off) return -2;
    *body = off + h;
    *box_end = off + total;
    *hdr = h;
    return 0;
}

/* ---------------- init segment ---------------- */

static int parse_mvhd(const u8 *d, u64 b, u64 e, fmp4_init_t *out) {
    if (e - b < 4) return -2;
    u8 ver = d[b];
    if (ver == 0) {
        if (e - b < 20) return -2;
        out->movie_timescale = rd32(d + b + 12);
        out->movie_duration = rd32(d + b + 16);
    } else if (ver == 1) {
        if (e - b < 32) return -2;
        out->movie_timescale = rd32(d + b + 20);
        out->movie_duration = rd64(d + b + 24);
    } else return -4;
    return 0;
}

static int parse_mdhd(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    if (e - b < 4) return -2;
    u8 ver = d[b];
    if (ver == 0) {
        if (e - b < 20) return -2;
        t->timescale = rd32(d + b + 12);
        t->duration = rd32(d + b + 16);
    } else if (ver == 1) {
        if (e - b < 32) return -2;
        t->timescale = rd32(d + b + 20);
        t->duration = rd64(d + b + 24);
    } else return -4;
    return 0;
}

/* Find a config child box (avcC/hvcC/av1C/esds) among the child
 * boxes of a sample entry living in d[b..e); record body ptr/len. */
static void find_config(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    u64 off = b;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        if (box_hdr(d, off, e, &body, &box_end, &hdr) != 0) return;
        if (box_is(d, off, "avcC") || box_is(d, off, "hvcC") ||
            box_is(d, off, "av1C") || box_is(d, off, "esds")) {
            t->config = d + body;
            t->config_len = (u32)(box_end - body);
            tag_copy(t->config_tag, d + off + 4);
            return;
        }
        off = box_end;
    }
}

static int parse_stsd(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    if (e - b < 8) return -2;
    u32 count = rd32(d + b + 4);
    if (count == 0) return -3;
    u64 body, box_end; u32 hdr;
    int rc = box_hdr(d, b + 8, e, &body, &box_end, &hdr);
    if (rc != 0) return rc;
    const u8 *tagp = d + b + 8 + 4;
    tag_copy(t->codec_tag, tagp);
    if (tag_eq(tagp, "avc1") || tag_eq(tagp, "avc2")) t->codec = FMP4_CODEC_AVC1;
    else if (tag_eq(tagp, "hvc1") || tag_eq(tagp, "hev1")) t->codec = FMP4_CODEC_HEVC;
    else if (tag_eq(tagp, "av01")) t->codec = FMP4_CODEC_AV1;
    else if (tag_eq(tagp, "mp4a")) t->codec = FMP4_CODEC_MP4A;
    else if (tag_eq(tagp, "Opus")) t->codec = FMP4_CODEC_OPUS;
    else t->codec = FMP4_CODEC_OTHER;
    u64 payload = box_end - body;   /* sample entry body */
    if (t->codec == FMP4_CODEC_MP4A || t->codec == FMP4_CODEC_OPUS) {
        /* AudioSampleEntry: 8 entry hdr, 8 reserved, then fields */
        if (payload < 28) return -2;
        t->channels = rd16(d + body + 16);
        t->sample_rate = rd32(d + body + 24) >> 16;
        find_config(d, body + 28, box_end, t);
    } else {
        /* VisualSampleEntry: width @+24, height @+26, children @+78 */
        if (payload < 78) return -2;
        t->width = rd16(d + body + 24);
        t->height = rd16(d + body + 26);
        find_config(d, body + 78, box_end, t);
    }
    return 0;
}

static int parse_stbl(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    u64 off = b;
    bool have = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "stsd")) {
            rc = parse_stsd(d, body, box_end, t);
            if (rc != 0) return rc;
            have = true;
        }
        off = box_end;
    }
    return have ? 0 : -3;
}

static int parse_minf(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    u64 off = b;
    bool have = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "stbl")) {
            rc = parse_stbl(d, body, box_end, t);
            if (rc != 0) return rc;
            have = true;
        }
        off = box_end;
    }
    return have ? 0 : -3;
}

static int parse_mdia(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    u64 off = b;
    bool have_minf = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "mdhd")) {
            rc = parse_mdhd(d, body, box_end, t);
            if (rc != 0) return rc;
        } else if (box_is(d, off, "hdlr")) {
            if (box_end - body < 12) return -2;
            if (tag_eq(d + body + 8, "vide")) t->kind = FMP4_KIND_VIDEO;
            else if (tag_eq(d + body + 8, "soun")) t->kind = FMP4_KIND_AUDIO;
            else t->kind = FMP4_KIND_OTHER;
        } else if (box_is(d, off, "minf")) {
            rc = parse_minf(d, body, box_end, t);
            if (rc != 0) return rc;
            have_minf = true;
        }
        off = box_end;
    }
    return have_minf ? 0 : -3;
}

static int parse_trak(const u8 *d, u64 b, u64 e, fmp4_track_t *t) {
    u64 off = b;
    bool have_mdia = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "tkhd")) {
            if (box_end - body < 4) return -2;
            u8 ver = d[body];
            if (ver == 0) {
                if (box_end - body < 16) return -2;
                t->track_id = rd32(d + body + 12);
            } else if (ver == 1) {
                if (box_end - body < 24) return -2;
                t->track_id = rd32(d + body + 20);
            } else return -4;
        } else if (box_is(d, off, "mdia")) {
            rc = parse_mdia(d, body, box_end, t);
            if (rc != 0) return rc;
            have_mdia = true;
        }
        off = box_end;
    }
    return have_mdia ? 0 : -3;
}

struct trex_tmp { u32 id, dur, size, flags; };

static int parse_moov(const u8 *d, u64 b, u64 e, fmp4_init_t *out) {
    u64 off = b;
    struct trex_tmp trex[FMP4_MAX_TRACKS];
    u32 n_trex = 0;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "mvhd")) {
            rc = parse_mvhd(d, body, box_end, out);
            if (rc != 0) return rc;
        } else if (box_is(d, off, "trak")) {
            if (out->n_tracks >= FMP4_MAX_TRACKS) return -5;
            fmp4_track_t *t = &out->tracks[out->n_tracks];
            for (u32 i = 0; i < sizeof(*t); i++) ((u8 *)t)[i] = 0;
            t->track_id = out->n_tracks + 1;  /* fallback if no tkhd */
            rc = parse_trak(d, body, box_end, t);
            if (rc != 0) return rc;
            out->n_tracks++;
        } else if (box_is(d, off, "mvex")) {
            u64 o2 = body;
            while (o2 + 8 <= box_end) {
                u64 b2, e2; u32 h2;
                rc = box_hdr(d, o2, box_end, &b2, &e2, &h2);
                if (rc != 0) return rc;
                if (box_is(d, o2, "trex")) {
                    if (e2 - b2 < 24) return -2;
                    if (n_trex < FMP4_MAX_TRACKS) {
                        trex[n_trex].id = rd32(d + b2 + 4);
                        trex[n_trex].dur = rd32(d + b2 + 12);
                        trex[n_trex].size = rd32(d + b2 + 16);
                        trex[n_trex].flags = rd32(d + b2 + 20);
                        n_trex++;
                    }
                }
                o2 = e2;
            }
        }
        off = box_end;
    }
    for (u32 i = 0; i < out->n_tracks; i++)
        for (u32 j = 0; j < n_trex; j++)
            if (trex[j].id == out->tracks[i].track_id) {
                out->tracks[i].trex_duration = trex[j].dur;
                out->tracks[i].trex_size = trex[j].size;
                out->tracks[i].trex_flags = trex[j].flags;
            }
    return out->n_tracks > 0 ? 0 : -3;
}

int fmp4_parse_init(const u8 *d, u32 n, fmp4_init_t *out) {
    if (!d || !out || n < 8) return -2;
    for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0;
    u64 off = 0;
    bool have_ftyp = false;
    while (off + 8 <= n) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, n, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (off == 0) {
            if (!box_is(d, off, "ftyp")) return -1;
            if (box_end - body < 4) return -2;
            out->major_brand = rd32(d + body);
            have_ftyp = true;
        } else if (box_is(d, off, "moov")) {
            rc = parse_moov(d, body, box_end, out);
            if (rc != 0) return rc;
            out->init_len = box_end;
            return have_ftyp ? 0 : -1;
        }
        /* free/skip/wide and anything else before moov: skip */
        off = box_end;
    }
    return -3;  /* no moov in buffer */
}

/* ---------------- sidx ---------------- */

int fmp4_parse_sidx(const u8 *d, u32 n, fmp4_sidx_t *out) {
    if (!d || !out || n < 8) return -2;
    for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0;
    u64 body, box_end; u32 hdr;
    int rc = box_hdr(d, 0, n, &body, &box_end, &hdr);
    if (rc != 0) return rc;
    if (!tag_eq(d + 4, "sidx")) return -1;
    if (box_end - body < 12) return -2;
    u8 ver = d[body];
    u64 refs_at;
    if (ver == 0) {
        if (box_end - body < 24) return -2;
        out->reference_id = rd32(d + body + 4);
        out->timescale = rd32(d + body + 8);
        out->earliest_pts = rd32(d + body + 12);
        out->first_offset = rd32(d + body + 16);
        out->n_refs = rd16(d + body + 22);
        refs_at = body + 24;
    } else if (ver == 1) {
        /* v1 widens BOTH earliest_pts and first_offset to u64:
         * hdr 4 + ref_id 4 + timescale 4 + epts 8 + first_off 8
         * + reserved 2 -> reference_count at +30, refs at +32. */
        if (box_end - body < 32) return -2;
        out->reference_id = rd32(d + body + 4);
        out->timescale = rd32(d + body + 8);
        out->earliest_pts = rd64(d + body + 12);
        out->first_offset = (u32)rd64(d + body + 20);
        out->n_refs = rd16(d + body + 30);
        refs_at = body + 32;
    } else return -4;
    if (out->n_refs > FMP4_MAX_SIDX_REFS) return -5;
    if (refs_at + (u64)out->n_refs * 12 > box_end) return -2;
    for (u32 i = 0; i < out->n_refs; i++) {
        const u8 *r = d + refs_at + (u64)i * 12;
        u32 w = rd32(r);
        out->refs[i].size = w & 0x7fffffff;
        out->refs[i].ref_type = (u8)(w >> 31);
        out->refs[i].duration = rd32(r + 4);
        out->refs[i].sap = rd32(r + 8);
    }
    return (int)box_end;
}

/* ---------------- media segment ---------------- */

struct traf_ctx {
    u32 track_id;
    u8  track_idx;
    bool has_base;        /* tfhd base_data_offset present */
    u64 base;             /* resolved base_data_offset */
    bool def_moof;        /* default-base-is-moof */
    bool dur_empty;       /* duration_is_empty */
    bool has_def_dur, has_def_size, has_def_flags;
    u32 def_dur, def_size, def_flags;
    u64 dts;              /* running decode time (tfdt) */
    bool have_tfdt;
};

/* Parse one trun into seg, starting data cursor at *cursor (absolute).
 * Advances *cursor past this trun's sample data. */
static int parse_trun(const u8 *d, u64 b, u64 e, const fmp4_init_t *init,
                      struct traf_ctx *tc, u64 *cursor, fmp4_seg_t *seg) {
    if (e - b < 8) return -2;
    u8 ver = d[b];
    if (ver > 1) return -4;
    u32 flags = rd32(d + b) & 0xffffff;
    u32 count = rd32(d + b + 4);
    u64 p = b + 8;
    bool has_doff = (flags & 0x000001) != 0;
    bool has_fsf = (flags & 0x000004) != 0;
    int doff = 0;
    u32 fsf = 0;
    if (has_doff) {
        if (p + 4 > e) return -2;
        doff = (int)rd32(d + p);
        p += 4;
    }
    if (has_fsf) {
        if (p + 4 > e) return -2;
        fsf = rd32(d + p);
        p += 4;
    }
    u32 rec = ((flags & 0x000100) ? 4 : 0) + ((flags & 0x000200) ? 4 : 0) +
              ((flags & 0x000400) ? 4 : 0) + ((flags & 0x000800) ? 4 : 0);
    if (p + (u64)count * rec > e) return -2;
    u64 data = has_doff ? (u64)((long long)tc->base + (long long)doff) : *cursor;
    const fmp4_track_t *trk = tc->track_idx != 0xFF ? &init->tracks[tc->track_idx] : 0;
    for (u32 i = 0; i < count; i++) {
        if (seg->n_samples >= FMP4_MAX_SAMPLES) return -5;
        u32 dur = 0, size = 0, sflags = 0;
        int cto = 0;
        bool has_dur = false, has_size = false, has_flags = false;
        if (flags & 0x000100) { dur = rd32(d + p); p += 4; has_dur = true; }
        if (flags & 0x000200) { size = rd32(d + p); p += 4; has_size = true; }
        if (flags & 0x000400) { sflags = rd32(d + p); p += 4; has_flags = true; }
        if (flags & 0x000800) {
            u32 w = rd32(d + p); p += 4;
            cto = (int)w;   /* v1 signed; v0 unsigned (same bits) */
        }
        if (!has_dur) {
            if (tc->dur_empty) dur = 0;
            else if (tc->has_def_dur) dur = tc->def_dur;
            else if (trk) dur = trk->trex_duration;
        }
        if (!has_size) {
            if (tc->has_def_size) size = tc->def_size;
            else if (trk) size = trk->trex_size;
        }
        if (!has_flags) {
            if (tc->has_def_flags) sflags = tc->def_flags;
            else if (trk) sflags = trk->trex_flags;
        }
        if (i == 0 && has_fsf) sflags = fsf;
        fmp4_sample_t *s = &seg->samples[seg->n_samples++];
        s->track_idx = tc->track_idx;
        s->offset = data;
        s->size = size;
        s->duration = dur;
        s->flags = sflags;
        s->cto = cto;
        s->dts = tc->dts;
        s->pts = (u64)((long long)tc->dts + (long long)cto);
        s->is_sync = ((sflags >> 16) & 1) ? 0 : 1;
        data += size;
        tc->dts += dur;
    }
    *cursor = data;
    return 0;
}

static int parse_traf(const u8 *d, u64 b, u64 e, const fmp4_init_t *init,
                      u64 moof_abs, u64 moof_end_abs, u64 *cursor,
                      fmp4_seg_t *seg) {
    struct traf_ctx tc;
    for (u32 i = 0; i < sizeof(tc); i++) ((u8 *)&tc)[i] = 0;
    tc.track_idx = 0xFF;
    /* First pass: tfhd/tfdt (trun resolution needs them, and box
     * order inside traf is fixed tfhd, tfdt, trun... but stay lax). */
    u64 off = b;
    bool have_tfhd = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "tfhd")) {
            if (box_end - body < 8) return -2;
            u32 flags = rd32(d + body) & 0xffffff;
            tc.track_id = rd32(d + body + 4);
            u64 p = body + 8;
            if (flags & 0x000001) {
                if (p + 8 > box_end) return -2;
                tc.base = rd64(d + p); tc.has_base = true; p += 8;
            }
            if (flags & 0x000002) { if (p + 4 > box_end) return -2; p += 4; }
            if (flags & 0x000008) {
                if (p + 4 > box_end) return -2;
                tc.def_dur = rd32(d + p); tc.has_def_dur = true; p += 4;
            }
            if (flags & 0x000010) {
                if (p + 4 > box_end) return -2;
                tc.def_size = rd32(d + p); tc.has_def_size = true; p += 4;
            }
            if (flags & 0x000020) {
                if (p + 4 > box_end) return -2;
                tc.def_flags = rd32(d + p); tc.has_def_flags = true; p += 4;
            }
            tc.dur_empty = (flags & 0x010000) != 0;
            tc.def_moof = (flags & 0x020000) != 0;
            have_tfhd = true;
        } else if (box_is(d, off, "tfdt")) {
            if (box_end - body < 4) return -2;
            u8 ver = d[body];
            if (ver == 0) {
                if (box_end - body < 8) return -2;
                tc.dts = rd32(d + body + 4);
            } else if (ver == 1) {
                if (box_end - body < 12) return -2;
                tc.dts = rd64(d + body + 4);
            } else return -4;
            tc.have_tfdt = true;
        }
        off = box_end;
    }
    if (!have_tfhd) return -3;
    for (u32 i = 0; i < init->n_tracks; i++)
        if (init->tracks[i].track_id == tc.track_id) { tc.track_idx = (u8)i; break; }
    /* Resolve this traf's data base. */
    if (tc.has_base) *cursor = tc.base;
    else if (tc.def_moof) *cursor = moof_abs;
    /* else: *cursor already holds the running default (moof end for
     * the first traf, previous traf's data end afterwards). */
    (void)moof_end_abs;
    tc.base = *cursor;   /* trun data_offset is relative to this */
    /* Second pass: truns in order. */
    off = b;
    bool any_trun = false;
    while (off + 8 <= e) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, e, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "trun")) {
            rc = parse_trun(d, body, box_end, init, &tc, cursor, seg);
            if (rc != 0) return rc;
            any_trun = true;
        }
        off = box_end;
    }
    return any_trun ? 0 : -7;
}


int fmp4_parse_segment(const fmp4_init_t *init, const u8 *d, u32 n,
                       u64 base, fmp4_seg_t *seg) {
    if (!init || !d || !seg || n < 8) return -2;
    for (u32 i = 0; i < sizeof(*seg); i++) ((u8 *)seg)[i] = 0;
    if (tag_eq(d + 4, "mfra")) return 0;   /* trailing index: no segment */
    u64 off = 0;
    bool have_moof = false;
    while (off + 8 <= n) {
        u64 body, box_end; u32 hdr;
        int rc = box_hdr(d, off, n, &body, &box_end, &hdr);
        if (rc != 0) return rc;
        if (box_is(d, off, "sidx")) {
            rc = fmp4_parse_sidx(d + off, (u32)(n - off), &seg->sidx);
            if (rc < 0) return rc;
            seg->has_sidx = 1;
        } else if (box_is(d, off, "moof")) {
            /* parse with moof box start known exactly */
            u64 moof_start = off;
            /* inline moof walk (needs exact moof start for
             * default-base-is-moof and the default cursor) */
            u64 o2 = body;
            u64 cursor = base + box_end;   /* default: end of moof */
            bool cursor_pending = true;
            u32 n_traf = 0;
            while (o2 + 8 <= box_end) {
                u64 b2, e2; u32 h2;
                rc = box_hdr(d, o2, box_end, &b2, &e2, &h2);
                if (rc != 0) return rc;
                if (box_is(d, o2, "mfhd")) {
                    if (e2 - b2 < 8) return -2;
                    seg->sequence_number = rd32(d + b2 + 4);
                } else if (box_is(d, o2, "traf")) {
                    if (n_traf >= FMP4_MAX_TRAFS) return -5;
                    if (cursor_pending) { cursor_pending = false; }
                    rc = parse_traf(d, b2, e2, init, base + moof_start,
                                    base + box_end, &cursor, seg);
                    if (rc != 0) return rc;
                    n_traf++;
                }
                o2 = e2;
            }
            if (n_traf == 0) return -7;
            have_moof = true;
        } else if (box_is(d, off, "mdat")) {
            seg->mdat_off = base + body;
            seg->mdat_len = box_end - body;
            if (have_moof) {
                /* validate all sample ranges against the buffer */
                for (u32 i = 0; i < seg->n_samples; i++) {
                    u64 so = seg->samples[i].offset;
                    u64 se = so + seg->samples[i].size;
                    if (so < base || se > base + n) return -2;
                }
                return (int)box_end;
            }
        }
        /* styp/free/skip etc.: skip */
        off = box_end;
    }
    if (have_moof) {
        for (u32 i = 0; i < seg->n_samples; i++) {
            u64 so = seg->samples[i].offset;
            u64 se = so + seg->samples[i].size;
            if (so < base || se > base + n) return -2;
        }
        return (int)n;
    }
    return -3;  /* no moof in chunk */
}
