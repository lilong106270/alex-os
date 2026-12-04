/* aml_walker.c -- AML namespace minimal walker (touchpad P0).
 * Merged into the kernel tree 2026-11-27 (touchpad-impl batch) from
 * .scratch-o61/touchpad-p0/walker.c; design: touchpad-p0/design.md.
 * One fix vs P0: out->parent_is_scope was never written (the P0
 * self-test only asserted it == 0 for a Device parent); the record
 * now tracks parent_is_dev and the API writes parent_is_scope.
 * See design.md.
 *
 * Self-contained: no libc calls in the walker core (own string helpers).
 * Host self-test lives at the bottom under #ifdef AML_WALKER_TEST.
 */
#include "aml_walker.h"

/* ---------------- small helpers (no libc) ---------------- */

static u32 xstrlen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

static void xstrcpy(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; }

static int xprefix(const char *s, const char *pfx) {
    while (*pfx) { if (*s++ != *pfx++) return 0; }
    return 1;
}

static u16 rd16(const u8 *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32le(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

/* ---------------- walker context ---------------- */

#define AML_MAX_DEPTH    24
#define AML_MAX_INTEREST 16

typedef struct {
    char     path[AML_PATH_MAX];
    char     parent_path[AML_PATH_MAX];
    int      parent_is_dev;   /* merge fix: parent_is_scope source */
    char     hid[AML_HID_MAX];
    char     cid[AML_HID_MAX];
    int      has_i2c;  u16 i2c_addr; u32 i2c_speed; int i2c_10bit;
    int      has_gpio; u16 gpio_pin; u16 gpio_flags;
    int      has_mmio; u32 mmio_base; u32 mmio_len;
    int      crs_is_method;
} aml_dev_rec_t;

typedef struct {
    const u8 *b;
    u32 len;
    aml_tp_result_t *out;
    aml_dev_rec_t interest[AML_MAX_INTEREST];
    int n_interest;
    aml_dev_rec_t dstk[AML_MAX_DEPTH]; /* enclosing devices, innermost last */
    int dsp;
    char want_path[AML_PATH_MAX];      /* parent path of first touchpad found */
    int want_set;
} aml_ctx_t;

static void set_err(aml_ctx_t *c, int err, u32 off) {
    if (c->out->err == AML_OK) {
        c->out->err = err;
        c->out->err_off = off;
        if (off < c->len) {
            c->out->err_op = c->b[off];
            c->out->err_op2 = (off + 1 < c->len) ? c->b[off + 1] : 0;
        }
    }
}

/* ---------------- PkgLength ---------------- */
/* On success returns 0 and sets *pkg_end (absolute) and *hdr (lead bytes). */
static int parse_pkglen(aml_ctx_t *c, u32 pos, u32 *pkg_end, u32 *hdr) {
    if (pos >= c->len) { set_err(c, AML_ERR_PKGLEN, pos); return -1; }
    u8 lead = c->b[pos];
    u32 follow = (lead >> 6) & 3;
    u32 total;
    if (follow == 0) {
        total = lead & 0x3F;
        *hdr = 1;
    } else {
        if (pos + 1 + follow > c->len) { set_err(c, AML_ERR_PKGLEN, pos); return -1; }
        total = lead & 0x0F;
        for (u32 i = 0; i < follow; i++)
            total |= (u32)c->b[pos + 1 + i] << (4 + 8 * i);
        *hdr = 1 + follow;
    }
    if (total < *hdr || pos + total > c->len) { set_err(c, AML_ERR_PKGLEN, pos); return -1; }
    *pkg_end = pos + total;
    return 0;
}

/* ---------------- NameString ---------------- */

static int seg_char_ok(u8 ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

/* Parse a NameString at pos, resolve it against scope_path into out
 * (absolute path, AML text form with '_' padding kept). Sets *newpos. */
static int parse_namestring(aml_ctx_t *c, u32 pos, const char *scope_path,
                            char *out, u32 *newpos) {
    const u8 *b = c->b;
    u32 p = pos;
    int root = 0, ups = 0;
    if (p < c->len && b[p] == 0x5C) { root = 1; p++; }          /* '\' */
    while (p < c->len && b[p] == 0x5E) { ups++; p++; }          /* '^' */
    u32 nseg;
    if (p < c->len && b[p] == 0x2E) { nseg = 2; p++; }          /* DualNamePrefix */
    else if (p < c->len && b[p] == 0x2F) {                      /* MultiNamePrefix */
        if (p + 1 >= c->len) { set_err(c, AML_ERR_NAME, pos); return -1; }
        nseg = b[p + 1]; p += 2;
    } else nseg = 1;
    if (nseg == 0 || p + 4 * nseg > c->len) { set_err(c, AML_ERR_NAME, pos); return -1; }
    for (u32 i = 0; i < 4 * nseg; i++)
        if (!seg_char_ok(b[p + i])) { set_err(c, AML_ERR_NAME, pos); return -1; }

    /* build base path */
    char base[AML_PATH_MAX];
    if (root) { base[0] = '\\'; base[1] = 0; }
    else {
        xstrcpy(base, scope_path);
        for (int u = 0; u < ups; u++) {
            /* pop last segment */
            u32 n = xstrlen(base);
            while (n > 1 && base[n - 1] != '.') n--;
            if (n <= 1) { base[0] = '\\'; base[1] = 0; }
            else base[n - 1] = 0;
        }
    }
    u32 o = xstrlen(base);
    for (u32 s = 0; s < nseg; s++) {
        if (o > 1 || (o == 1 && base[0] != '\\')) {
            if (o + 1 >= AML_PATH_MAX) { set_err(c, AML_ERR_NAME, pos); return -1; }
            base[o++] = '.';
        }
        for (int k = 0; k < 4; k++) {
            if (o + 1 >= AML_PATH_MAX) { set_err(c, AML_ERR_NAME, pos); return -1; }
            base[o++] = (char)b[p + 4 * s + k];
        }
        base[o] = 0;
    }
    xstrcpy(out, base);
    *newpos = p + 4 * nseg;
    return 0;
}

/* Last segment of an absolute path (points into path itself). */
static const char *path_last_seg(const char *path) {
    const char *last = path;
    for (const char *p = path; *p; p++) if (*p == '.') last = p + 1;
    if (*last == '\\') last++;
    return last;
}

/* ---------------- DataObject / TermArg skipping ---------------- */

static int skip_dataobj(aml_ctx_t *c, u32 pos, const char *scope_path, u32 *newpos);

/* Skip a Name value that is an integer constant; used for Buffer size. */
static int skip_termarg(aml_ctx_t *c, u32 pos, const char *scope_path, u32 *newpos) {
    return skip_dataobj(c, pos, scope_path, newpos);
}

static int skip_dataobj(aml_ctx_t *c, u32 pos, const char *scope_path, u32 *newpos) {
    const u8 *b = c->b;
    if (pos >= c->len) { set_err(c, AML_ERR_DATAOBJ, pos); return -1; }
    u8 op = b[pos];
    switch (op) {
    case 0x00: case 0x01: case 0xFF: *newpos = pos + 1; return 0;      /* Zero/One/Ones */
    case 0x0A: if (pos + 2 > c->len) break; *newpos = pos + 2; return 0; /* ByteConst */
    case 0x0B: if (pos + 3 > c->len) break; *newpos = pos + 3; return 0; /* WordConst */
    case 0x0C: if (pos + 5 > c->len) break; *newpos = pos + 5; return 0; /* DWordConst */
    case 0x0E: if (pos + 9 > c->len) break; *newpos = pos + 9; return 0; /* QWordConst */
    case 0x0D: {                                                          /* String */
        u32 p = pos + 1;
        while (p < c->len && b[p]) p++;
        if (p >= c->len) break;
        *newpos = p + 1; return 0;
    }
    case 0x11: case 0x12: case 0x13: {                                    /* Buffer/Package/VarPackage */
        u32 end, hdr;
        if (parse_pkglen(c, pos + 1, &end, &hdr)) return -1;
        *newpos = end; return 0;
    }
    default:
        /* NameString reference */
        if (op == 0x5C || op == 0x5E || op == 0x2E || op == 0x2F || seg_char_ok(op)) {
            char tmp[AML_PATH_MAX];
            return parse_namestring(c, pos, scope_path, tmp, newpos);
        }
        break;
    }
    set_err(c, AML_ERR_DATAOBJ, pos);
    return -1;
}

/* ---------------- EISA id decode ---------------- */
/* DWordConst payload (4 bytes) -> 7-char EISA text, e.g. PNP0C50. */
static void eisa_decode(const u8 *p, char *out) {
    u32 v = rd32le(p);
    u16 w = (u16)(v & 0xFFFF);
    out[0] = (char)(((w >> 10) & 0x1F) + 0x40);
    out[1] = (char)(((w >> 5) & 0x1F) + 0x40);
    out[2] = (char)((w & 0x1F) + 0x40);
    static const char hexd[] = "0123456789ABCDEF";
    u8 hi = (u8)(v >> 16), lo = (u8)(v >> 24);
    out[3] = hexd[(hi >> 4) & 0xF]; out[4] = hexd[hi & 0xF];
    out[5] = hexd[(lo >> 4) & 0xF]; out[6] = hexd[lo & 0xF];
    out[7] = 0;
}

/* ---------------- _CRS resource template parsing ---------------- */

static void parse_crs(aml_ctx_t *c, u32 begin, u32 end, aml_dev_rec_t *rec) {
    const u8 *b = c->b;
    u32 pos = begin;
    while (pos < end) {
        u8 tag = b[pos];
        if (tag & 0x80) {                                    /* large descriptor */
            if (pos + 3 > end) { set_err(c, AML_ERR_CRS, pos); return; }
            u32 dlen = rd16(b + pos + 1);
            u32 total = 3 + dlen;
            if (pos + total > end) { set_err(c, AML_ERR_CRS, pos); return; }
            u8 type = tag & 0x7F;
            if (type == 0x0E) {                              /* SerialBus */
                if (dlen >= 14 && b[pos + 5] == 1) {         /* I2C */
                    rec->has_i2c = 1;
                    rec->i2c_speed = rd32le(b + pos + 10);
                    rec->i2c_addr = rd16(b + pos + 14);
                    rec->i2c_10bit = (b[pos + 6] >> 1) & 1;
                } else c->out->crs_desc_other++;
            } else if (type == 0x0C) {                       /* GpioInt */
                if (dlen >= 17) {
                    u32 pinoff = rd16(b + pos + 11);
                    rec->gpio_flags = rd16(b + pos + 6);
                    if (pinoff >= 20 && pos + pinoff + 2 <= pos + total) {
                        rec->has_gpio = 1;
                        rec->gpio_pin = rd16(b + pos + pinoff);
                    }
                } else c->out->crs_desc_other++;
            } else if (type == 0x06) {                       /* Memory32Fixed */
                if (dlen >= 9 && !rec->has_mmio) {
                    rec->has_mmio = 1;
                    rec->mmio_base = rd32le(b + pos + 4);
                    rec->mmio_len = rd32le(b + pos + 8);
                } else c->out->crs_desc_other++;
            } else if (type == 0x05) {                       /* Memory32 range */
                if (dlen >= 17 && !rec->has_mmio) {
                    rec->has_mmio = 1;
                    rec->mmio_base = rd32le(b + pos + 4);
                    rec->mmio_len = rd32le(b + pos + 16);
                } else c->out->crs_desc_other++;
            } else c->out->crs_desc_other++;
            pos += total;
        } else {                                             /* small descriptor */
            u8 type = (tag >> 3) & 0xF;
            u32 total = 1 + (tag & 7);
            if (pos + total > end) { set_err(c, AML_ERR_CRS, pos); return; }
            if (type == 7) return;                           /* EndTag */
            c->out->crs_desc_other++;
            pos += total;
        }
    }
}

/* ---------------- device record finalization ---------------- */

static int hid_kind(const char *hid) {
    if (xprefix(hid, "ATML")) return AML_KIND_ATML;
    if (xprefix(hid, "ELAN")) return AML_KIND_ELAN;
    if (xprefix(hid, "PNP0C50")) return AML_KIND_PNP0C50;
    return AML_KIND_NONE;
}

static int rec_is_touchpad(const aml_dev_rec_t *r) {
    return hid_kind(r->hid) != AML_KIND_NONE || hid_kind(r->cid) != AML_KIND_NONE;
}

static int rec_is_interest(const aml_dev_rec_t *r) {
    if (rec_is_touchpad(r)) return 1;
    if (xprefix(r->hid, "808622C1") || xprefix(r->cid, "808622C1")) return 1;
    return 0;
}

static void finalize_device(aml_ctx_t *c, aml_dev_rec_t *rec) {
    c->out->devices_seen++;
    int keep = rec_is_interest(rec);
    if (!keep && c->want_set) {
        /* is this the parent controller of an already-found touchpad? */
        const char *pp = rec->path;
        const char *wp = c->want_path;
        int eq = 1;
        while (*pp || *wp) { if (*pp++ != *wp++) { eq = 0; break; } }
        if (eq) keep = 1;
    }
    if (rec_is_touchpad(rec) && !c->want_set) {
        xstrcpy(c->want_path, rec->parent_path);
        c->want_set = 1;
    }
    if (keep && c->n_interest < AML_MAX_INTEREST)
        c->interest[c->n_interest++] = *rec;
}

/* ---------------- term list walker ---------------- */

static int walk_list(aml_ctx_t *c, u32 begin, u32 end,
                     const char *scope_path, int depth);

static int handle_name(aml_ctx_t *c, u32 pos, const char *scope_path, u32 *newpos) {
    /* pos at NameOp (0x08) */
    char path[AML_PATH_MAX];
    u32 p;
    if (parse_namestring(c, pos + 1, scope_path, path, &p)) return -1;
    c->out->names_seen++;
    const char *seg = path_last_seg(path);
    int in_dev = c->dsp > 0;
    aml_dev_rec_t *rec = in_dev ? &c->dstk[c->dsp - 1] : 0;
    int is_hid = in_dev && seg[0] == '_' && seg[1] == 'H' && seg[2] == 'I' && seg[3] == 'D';
    int is_cid = in_dev && seg[0] == '_' && seg[1] == 'C' && seg[2] == 'I' && seg[3] == 'D';
    int is_crs = in_dev && seg[0] == '_' && seg[1] == 'C' && seg[2] == 'R' && seg[3] == 'S';
    if (p >= c->len) { set_err(c, AML_ERR_DATAOBJ, pos); return -1; }
    if ((is_hid || is_cid) && rec) {
        char *dst = is_hid ? rec->hid : rec->cid;
        if (c->b[p] == 0x0D) {                               /* string form */
            u32 q = p + 1;
            u32 o = 0;
            while (q < c->len && c->b[q]) {
                if (o + 1 < AML_HID_MAX) dst[o++] = (char)c->b[q];
                q++;
            }
            if (q >= c->len) { set_err(c, AML_ERR_DATAOBJ, pos); return -1; }
            dst[o] = 0;
            *newpos = q + 1;
            return 0;
        }
        if (c->b[p] == 0x0C && p + 5 <= c->len) {            /* EISA dword form */
            eisa_decode(c->b + p + 1, dst);
            *newpos = p + 5;
            return 0;
        }
        return skip_dataobj(c, p, scope_path, newpos);
    }
    if (is_crs && rec) {
        if (c->b[p] == 0x11) {                               /* BufferOp: the template */
            u32 bend, bhdr, q;
            if (parse_pkglen(c, p + 1, &bend, &bhdr)) return -1;
            if (skip_termarg(c, p + 1 + bhdr, scope_path, &q)) return -1;
            if (q > bend) { set_err(c, AML_ERR_CRS, p); return -1; }
            parse_crs(c, q, bend, rec);
            if (c->out->err) return -1;
            *newpos = bend;
            return 0;
        }
        return skip_dataobj(c, p, scope_path, newpos);
    }
    return skip_dataobj(c, p, scope_path, newpos);
}

/* Skip a package whose PkgLength is at pos (lead byte of PkgLength). */
static int skip_pkg(aml_ctx_t *c, u32 pkgpos, u32 *newpos) {
    u32 end, hdr;
    if (parse_pkglen(c, pkgpos, &end, &hdr)) return -1;
    c->out->pkgs_skipped++;
    *newpos = end;
    return 0;
}

static int walk_list(aml_ctx_t *c, u32 begin, u32 end,
                     const char *scope_path, int depth) {
    if (depth > AML_MAX_DEPTH) { set_err(c, AML_ERR_DEPTH, begin); return -1; }
    const u8 *b = c->b;
    u32 pos = begin;
    while (pos < end) {
        u8 op = b[pos];
        if (op == 0x5B) {                                    /* extended opcode */
            if (pos + 1 >= end) { set_err(c, AML_ERR_OPCODE, pos); return -1; }
            u8 op2 = b[pos + 1];
            if (op2 == 0x82) {                               /* DeviceOp */
                u32 pkg_end, hdr, p;
                if (parse_pkglen(c, pos + 2, &pkg_end, &hdr)) return -1;
                char devpath[AML_PATH_MAX];
                if (parse_namestring(c, pos + 2 + hdr, scope_path, devpath, &p)) return -1;
                if (c->dsp >= AML_MAX_DEPTH) { set_err(c, AML_ERR_DEPTH, pos); return -1; }
                aml_dev_rec_t *rec = &c->dstk[c->dsp];
                for (u32 i = 0; i < sizeof(*rec); i++) ((u8 *)rec)[i] = 0;
                xstrcpy(rec->path, devpath);
                if (c->dsp > 0) xstrcpy(rec->parent_path, c->dstk[c->dsp - 1].path);
                else xstrcpy(rec->parent_path, scope_path);
                rec->parent_is_dev = (c->dsp > 0);
                c->dsp++;
                int rc = walk_list(c, p, pkg_end, devpath, depth + 1);
                c->dsp--;
                if (rc) return -1;
                finalize_device(c, rec);
                pos = pkg_end;
                continue;
            }
            if (op2 == 0x01 || op2 == 0x02) {                /* Mutex / Event: NameString (+1 for Mutex) */
                char tmp[AML_PATH_MAX];
                u32 p;
                if (parse_namestring(c, pos + 2, scope_path, tmp, &p)) return -1;
                if (op2 == 0x01) {
                    if (p >= end) { set_err(c, AML_ERR_OPCODE, pos); return -1; }
                    p++;
                }
                pos = p;
                continue;
            }
            if (op2 == 0x80) {                               /* OperationRegion */
                char tmp[AML_PATH_MAX];
                u32 p;
                if (parse_namestring(c, pos + 2, scope_path, tmp, &p)) return -1;
                if (p >= end) { set_err(c, AML_ERR_OPCODE, pos); return -1; }
                p++;                                         /* region space byte */
                if (skip_termarg(c, p, scope_path, &p)) return -1;
                if (skip_termarg(c, p, scope_path, &p)) return -1;
                pos = p;
                continue;
            }
            if (op2 == 0x81 || op2 == 0x83 || op2 == 0x84 || op2 == 0x85 ||
                op2 == 0x86 || op2 == 0x87) {                /* Field/Processor/PowerRes/ThermalZone/IndexField/BankField */
                u32 np;
                if (skip_pkg(c, pos + 2, &np)) return -1;
                pos = np;
                continue;
            }
            set_err(c, AML_ERR_OPCODE, pos);
            return -1;
        }
        if (op == 0x10) {                                    /* ScopeOp */
            u32 pkg_end, hdr, p;
            if (parse_pkglen(c, pos + 1, &pkg_end, &hdr)) return -1;
            char npath[AML_PATH_MAX];
            if (parse_namestring(c, pos + 1 + hdr, scope_path, npath, &p)) return -1;
            if (walk_list(c, p, pkg_end, npath, depth + 1)) return -1;
            pos = pkg_end;
            continue;
        }
        if (op == 0x08) {                                    /* NameOp */
            u32 np;
            if (handle_name(c, pos, scope_path, &np)) return -1;
            pos = np;
            continue;
        }
        if (op == 0x14) {                                    /* MethodOp: skip; note _CRS methods */
            u32 pkg_end, hdr, p;
            if (parse_pkglen(c, pos + 1, &pkg_end, &hdr)) return -1;
            char mpath[AML_PATH_MAX];
            if (parse_namestring(c, pos + 1 + hdr, scope_path, mpath, &p)) return -1;
            if (c->dsp > 0) {
                const char *seg = path_last_seg(mpath);
                if (seg[0] == '_' && seg[1] == 'C' && seg[2] == 'R' && seg[3] == 'S')
                    c->dstk[c->dsp - 1].crs_is_method = 1;
            }
            c->out->pkgs_skipped++;
            pos = pkg_end;
            continue;
        }
        if (op == 0x06) {                                    /* AliasOp: two NameStrings */
            char tmp[AML_PATH_MAX];
            u32 p;
            if (parse_namestring(c, pos + 1, scope_path, tmp, &p)) return -1;
            if (parse_namestring(c, p, scope_path, tmp, &p)) return -1;
            pos = p;
            continue;
        }
        if (op == 0x15) {                                    /* ExternalOp */
            char tmp[AML_PATH_MAX];
            u32 p;
            if (parse_namestring(c, pos + 1, scope_path, tmp, &p)) return -1;
            if (p + 2 > end) { set_err(c, AML_ERR_OPCODE, pos); return -1; }
            pos = p + 2;
            continue;
        }
        if (op == 0x11 || op == 0x12 || op == 0x13 ||        /* Buffer/Package at term level */
            op == 0xA0 || op == 0xA1 || op == 0xA2) {        /* If/Else/While */
            u32 np;
            if (skip_pkg(c, pos + 1, &np)) return -1;
            pos = np;
            continue;
        }
        set_err(c, AML_ERR_OPCODE, pos);
        return -1;
    }
    if (pos != end) { set_err(c, AML_ERR_PKGLEN, pos); return -1; }
    return 0;
}

/* ---------------- public API ---------------- */

int aml_find_touchpad(const u8 *aml, u32 len, aml_tp_result_t *out) {
    if (!aml || !out || len < 36) {
        if (out) { for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0; out->err = AML_ERR_ARG; }
        return AML_ERR_ARG;
    }
    for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0;
    aml_ctx_t ctx;
    for (u32 i = 0; i < sizeof(ctx); i++) ((u8 *)&ctx)[i] = 0;
    ctx.b = aml;
    ctx.len = len;
    ctx.out = out;
    char root[2] = { '\\', 0 };
    walk_list(&ctx, 36, len, root, 0);
    if (out->err) return out->err;

    /* pick touchpad by priority ATML > ELAN > PNP0C50 */
    aml_dev_rec_t *tp = 0;
    int best = 99;
    for (int i = 0; i < ctx.n_interest; i++) {
        aml_dev_rec_t *r = &ctx.interest[i];
        int k = hid_kind(r->hid);
        int by = AML_MATCH_HID;
        if (k == AML_KIND_NONE) { k = hid_kind(r->cid); by = AML_MATCH_CID; }
        if (k != AML_KIND_NONE && k < best) { best = k; tp = r; out->matched_by = by; }
    }
    if (!tp) return AML_OK;                                  /* found=0 */
    out->found = 1;
    out->match_kind = best;
    xstrcpy(out->hid, (out->matched_by == AML_MATCH_HID) ? tp->hid : tp->cid);
    xstrcpy(out->dev_path, tp->path);
    xstrcpy(out->parent_path, tp->parent_path);
    out->parent_is_scope = tp->parent_is_dev ? 0 : 1;
    out->has_i2c = tp->has_i2c; out->i2c_addr = tp->i2c_addr;
    out->i2c_speed = tp->i2c_speed; out->i2c_10bit = tp->i2c_10bit;
    out->has_gpio = tp->has_gpio; out->gpio_pin = tp->gpio_pin; out->gpio_flags = tp->gpio_flags;
    out->crs_is_method = tp->crs_is_method;
    /* parent record: exact path match among interest records */
    for (int i = 0; i < ctx.n_interest; i++) {
        aml_dev_rec_t *r = &ctx.interest[i];
        if (r == tp) continue;
        const char *a = r->path, *w = tp->parent_path;
        int eq = 1;
        while (*a || *w) { if (*a++ != *w++) { eq = 0; break; } }
        if (eq) {
            xstrcpy(out->parent_hid, r->hid[0] ? r->hid : r->cid);
            out->has_mmio = r->has_mmio;
            out->mmio_base = r->mmio_base;
            out->mmio_len = r->mmio_len;
            break;
        }
    }
    return AML_OK;
}

/* ================= host self-test ================= */
#ifdef AML_WALKER_TEST
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- tiny AML builder ---- */
typedef struct { u8 buf[8192]; u32 n; } bld_t;
static void b8(bld_t *b, u8 v) { b->buf[b->n++] = v; }
static void bbytes(bld_t *b, const void *p, u32 n) { memcpy(b->buf + b->n, p, n); b->n += n; }
static void bseg(bld_t *b, const char *s) { /* NameSeg: exactly 4 chars, '_' padded */
    char seg[4] = { '_', '_', '_', '_' };
    for (int i = 0; i < 4 && s[i]; i++) seg[i] = s[i];
    bbytes(b, seg, 4);
}
static void bu16(bld_t *b, u16 v) { b8(b, v & 0xFF); b8(b, (v >> 8) & 0xFF); }
static void bu32(bld_t *b, u32 v) { bu16(b, v & 0xFFFF); bu16(b, (v >> 16) & 0xFFFF); }
/* Reserve a 2-byte-form PkgLength; returns patch position. Total must be < 4096. */
static u32 pkg_begin(bld_t *b) { u32 at = b->n; b8(b, 0); b8(b, 0); return at; }
static void pkg_end(bld_t *b, u32 at) {
    u32 total = b->n - at;
    b->buf[at] = (u8)(0x40 | (total & 0x0F));
    b->buf[at + 1] = (u8)((total >> 4) & 0xFF);
}
static void name_str(bld_t *b, const char *s) { b8(b, 0x0D); bbytes(b, s, (u32)strlen(s) + 1); }

/* Build the main synthetic DSDT:
 * \_SB (Scope) -> PCI0 (Scope) -> I2C1 (Device, HID 808622C1, CRS Memory32Fixed)
 *                              -> TCH0 (Device, HID ATML0000, CRS I2CSerialBus+GpioInt)
 *                              -> GPI0 (Device, HID INT344B -- decoy)
 *   plus an OperationRegion+Field and a Method with opcode-looking bytes,
 *   and a 1-byte-PkgLength Buffer name, all of which the walker must step over.
 * If variant==1, the touchpad HID is "XXXX0000" (expect found=0).
 * If variant==2, the touchpad _CRS is a Method (expect crs_is_method=1). */
static u32 build_sample(bld_t *b, int variant) {
    memset(b, 0, sizeof(*b));
    /* SDT header, 36 bytes */
    bbytes(b, "DSDT", 4); bu32(b, 0); /* length patched later */
    b8(b, 1); b8(b, 0); bbytes(b, "ALEXOS", 6); bbytes(b, "CELES   ", 8);
    bu32(b, 1); bbytes(b, "INTL", 4); bu32(b, 1);
    /* Scope (\_SB_) */
    b8(b, 0x10); u32 s1 = pkg_begin(b);
    b8(b, 0x5C); bseg(b, "_SB");
    /* Scope (PCI0) -- relative NameSeg */
    b8(b, 0x10); u32 s2 = pkg_begin(b);
    bseg(b, "PCI0");
    /* OperationRegion (SYSM, SystemMemory, 0x1000, 0x100) + Field: skip fodder */
    b8(b, 0x5B); b8(b, 0x80); bseg(b, "SYSM"); b8(b, 0x00);
    b8(b, 0x0C); bu32(b, 0x1000); b8(b, 0x0A); b8(b, 0xFF);
    b8(b, 0x5B); b8(b, 0x81); u32 f1 = pkg_begin(b);
    bseg(b, "SYSM"); b8(b, 0x00); b8(b, 0x01); /* field list junk, skipped by length */
    pkg_end(b, f1);
    /* Method (_INI) with device-op-looking bytes inside: must be skipped whole */
    b8(b, 0x14); u32 m1 = pkg_begin(b);
    bseg(b, "_INI"); b8(b, 0x00);
    b8(b, 0x5B); b8(b, 0x82); b8(b, 0x10); b8(b, 0x08); b8(b, 0xFF); b8(b, 0xFF);
    pkg_end(b, m1);
    /* Device (I2C1) */
    b8(b, 0x5B); b8(b, 0x82); u32 d1 = pkg_begin(b);
    bseg(b, "I2C1");
    /* Name (_HID, "808622C1") */
    b8(b, 0x08); bseg(b, "_HID"); name_str(b, "808622C1");
    /* Name (_CRS, ResourceTemplate { Memory32Fixed }) */
    b8(b, 0x08); bseg(b, "_CRS");
    b8(b, 0x11); u32 bf1 = pkg_begin(b);
    b8(b, 0x0A); b8(b, 14); /* buffer size = 14 (desc 12 + endtag 2) */
    b8(b, 0x86); bu16(b, 9); b8(b, 1); bu32(b, 0xFE200000); bu32(b, 0x1000);
    b8(b, 0x79); b8(b, 0x00);
    pkg_end(b, bf1);
    /* Device (TCH0) nested in I2C1 */
    b8(b, 0x5B); b8(b, 0x82); u32 d2 = pkg_begin(b);
    bseg(b, "TCH0");
    b8(b, 0x08); bseg(b, "_HID"); name_str(b, variant == 1 ? "XXXX0000" : "ATML0000");
    if (variant == 2) {
        /* Method (_CRS, 0) { Return (Buffer) {...} } -- body skipped whole */
        b8(b, 0x14); u32 mc = pkg_begin(b);
        bseg(b, "_CRS"); b8(b, 0x00); b8(b, 0xA4); b8(b, 0x11); b8(b, 0x03); b8(b, 0x0A); b8(b, 0x00);
        pkg_end(b, mc);
    } else {
        b8(b, 0x08); bseg(b, "_CRS");
        b8(b, 0x11); u32 bf2 = pkg_begin(b);
        /* buffer size: i2c desc 17 + gpio desc 23 + endtag 2 = 42 */
        b8(b, 0x0A); b8(b, 42);
        /* I2CSerialBus: len 14 -> total 17 */
        b8(b, 0x8E); bu16(b, 14);
        b8(b, 1); b8(b, 0); b8(b, 1); b8(b, 0); b8(b, 1); bu16(b, 6);
        bu32(b, 400000); bu16(b, 0x004B);
        b8(b, 0x00); /* empty resource source */
        /* GpioInt: len 20 -> total 23 */
        b8(b, 0x8C); bu16(b, 20);
        b8(b, 1); b8(b, 1); b8(b, 0); bu16(b, 0x0005); /* edge + active-low */
        b8(b, 0); bu16(b, 0); bu16(b, 20); b8(b, 0); bu16(b, 22); bu16(b, 23); bu16(b, 0);
        bu16(b, 0x001B); /* pin 27 */
        b8(b, 0x00);     /* resource source */
        b8(b, 0x79); b8(b, 0x00);
        pkg_end(b, bf2);
    }
    /* Name (BUF0, Buffer(3){1,2,3}) with 1-byte PkgLength: parser must accept both forms */
    b8(b, 0x08); bseg(b, "BUF0");
    b8(b, 0x11); b8(b, 0x06); b8(b, 0x0A); b8(b, 0x03); b8(b, 1); b8(b, 2); b8(b, 3);
    pkg_end(b, d2); /* end TCH0 */
    pkg_end(b, d1); /* end I2C1 */
    /* Device (GPI0) decoy: HID INT344B, not of interest */
    b8(b, 0x5B); b8(b, 0x82); u32 d3 = pkg_begin(b);
    bseg(b, "GPI0");
    b8(b, 0x08); bseg(b, "_HID"); name_str(b, "INT344B");
    pkg_end(b, d3);
    pkg_end(b, s2); /* end PCI0 scope */
    pkg_end(b, s1); /* end _SB scope */
    /* patch table length */
    b->buf[4] = (u8)(b->n & 0xFF); b->buf[5] = (u8)((b->n >> 8) & 0xFF);
    b->buf[6] = (u8)((b->n >> 16) & 0xFF); b->buf[7] = (u8)((b->n >> 24) & 0xFF);
    return b->n;
}

/* Variant 3 (merge fix): touchpad Device directly inside Scope(\_SB_)
 * with NO enclosing Device -- parent is a Scope, so the API must report
 * parent_is_scope=1, parent_path=\_SB_, no MMIO. */
static u32 build_sample_scope_parent(bld_t *b) {
    memset(b, 0, sizeof(*b));
    bbytes(b, "DSDT", 4); bu32(b, 0);
    b8(b, 1); b8(b, 0); bbytes(b, "ALEXOS", 6); bbytes(b, "CELES   ", 8);
    bu32(b, 1); bbytes(b, "INTL", 4); bu32(b, 1);
    b8(b, 0x10); u32 s1 = pkg_begin(b);
    b8(b, 0x5C); bseg(b, "_SB");
    b8(b, 0x5B); b8(b, 0x82); u32 d2 = pkg_begin(b);
    bseg(b, "TCH0");
    b8(b, 0x08); bseg(b, "_HID"); name_str(b, "ATML0000");
    b8(b, 0x08); bseg(b, "_CRS");
    b8(b, 0x11); u32 bf2 = pkg_begin(b);
    b8(b, 0x0A); b8(b, 19); /* i2c desc 17 + endtag 2 */
    b8(b, 0x8E); bu16(b, 14);
    b8(b, 1); b8(b, 0); b8(b, 1); b8(b, 0); b8(b, 1); bu16(b, 6);
    bu32(b, 400000); bu16(b, 0x004B);
    b8(b, 0x00);
    b8(b, 0x79); b8(b, 0x00);
    pkg_end(b, bf2);
    pkg_end(b, d2);
    pkg_end(b, s1);
    b->buf[4] = (u8)(b->n & 0xFF); b->buf[5] = (u8)((b->n >> 8) & 0xFF);
    b->buf[6] = (u8)((b->n >> 16) & 0xFF); b->buf[7] = (u8)((b->n >> 24) & 0xFF);
    return b->n;
}

static int g_pass = 0, g_total = 0;
#define CHECK(cond, msg) do { g_total++; if (cond) { g_pass++; printf("PASS %s\n", msg); } else { printf("FAIL %s\n", msg); } } while (0)

int main(void) {
    bld_t b;
    aml_tp_result_t r;
    u32 n = build_sample(&b, 0);
    int rc = aml_find_touchpad(b.buf, n, &r);
    CHECK(rc == AML_OK && r.err == AML_OK, "main sample: walk ok");
    CHECK(r.found == 1, "main sample: touchpad found");
    CHECK(strcmp(r.hid, "ATML0000") == 0, "main sample: hid == ATML0000");
    CHECK(r.match_kind == AML_KIND_ATML && r.matched_by == AML_MATCH_HID, "main sample: kind/by");
    CHECK(strcmp(r.dev_path, "\\_SB_.PCI0.I2C1.TCH0") == 0, "main sample: dev_path");
    CHECK(strcmp(r.parent_path, "\\_SB_.PCI0.I2C1") == 0, "main sample: parent_path is controller device");
    CHECK(strcmp(r.parent_hid, "808622C1") == 0, "main sample: parent_hid == 808622C1");
    CHECK(r.parent_is_scope == 0, "main sample: parent is device");
    CHECK(r.has_i2c && r.i2c_addr == 0x004B, "main sample: i2c addr 0x4B");
    CHECK(r.i2c_speed == 400000 && r.i2c_10bit == 0, "main sample: i2c 400kHz 7-bit");
    CHECK(r.has_gpio && r.gpio_pin == 27, "main sample: gpio pin 27");
    CHECK(r.gpio_flags == 0x0005, "main sample: gpio flags edge+activelow");
    CHECK(r.has_mmio && r.mmio_base == 0xFE200000 && r.mmio_len == 0x1000, "main sample: mmio");
    CHECK(r.crs_is_method == 0, "main sample: crs not method");
    CHECK(r.devices_seen == 3, "main sample: 3 devices seen");

    n = build_sample(&b, 1);
    rc = aml_find_touchpad(b.buf, n, &r);
    CHECK(rc == AML_OK && r.found == 0, "variant1: unknown HID -> found=0, no error");

    n = build_sample(&b, 2);
    rc = aml_find_touchpad(b.buf, n, &r);
    CHECK(rc == AML_OK && r.found == 1 && r.crs_is_method == 1 && r.has_i2c == 0,
          "variant2: _CRS method flagged, no i2c");

    n = build_sample(&b, 0);
    rc = aml_find_touchpad(b.buf, n - 7, &r); /* truncated mid-device */
    CHECK(rc != AML_OK && r.err != AML_OK, "truncated table: error, no crash");

    rc = aml_find_touchpad(b.buf, 20, &r);
    CHECK(rc == AML_ERR_ARG, "short table: AML_ERR_ARG");

    n = build_sample_scope_parent(&b);
    rc = aml_find_touchpad(b.buf, n, &r);
    CHECK(rc == AML_OK && r.found == 1, "variant3: scope-parent touchpad found");
    CHECK(r.parent_is_scope == 1, "variant3: parent_is_scope == 1");
    CHECK(strcmp(r.parent_path, "\\_SB_") == 0, "variant3: parent_path is scope");
    CHECK(r.has_mmio == 0 && r.has_i2c == 1 && r.i2c_addr == 0x004B,
          "variant3: no mmio, i2c parsed");

    printf("AMLW-SELFTEST %d/%d PASS\n", g_pass, g_total);
    return g_pass == g_total ? 0 : 1;
}
#endif /* AML_WALKER_TEST */
