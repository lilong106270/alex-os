#!/usr/bin/env python3
# o172 patch part 5: ctx/fam machinery + push/pop hooks + layout resets,
# page_bg, [SEL]/[EL] dump, prescan media basis.
PATH = "src/browser.c"

def load(p):
    with open(p, "r") as fh:
        return fh.read()

def save(p, s):
    with open(p, "w") as fh:
        fh.write(s)

def rep(src, old, new, cnt=1, tag=""):
    n = src.count(old)
    assert n == cnt, f"[{tag}] anchor count {n} != {cnt} for: {old[:80]!r}"
    return src.replace(old, new)

S = load(PATH)

# ---- ctx/fam helper block, inserted right before push_elem ----
HELP = r"""
/* ---------------- o172: parse-time context (families) ----------------
 * ctxstk[] mirrors sstack[] 1:1 (same pushes/pops, via ctx_note_push /
 * ctx_note_pop below). famstk[i] tracks the element children of
 * sstack[i] as they stream past: counts, same-tag counts and the last
 * few children's sdat -- everything combinators and structural
 * pseudo-classes need that a streaming parser can know at open time.
 * Totals (nsib/ntib) become final only when the parent closes; the
 * last child's style is then recomputed with final counts and its
 * paint-level results patched (see ctx_fixup_last, called from
 * pop_elem BEFORE the truncation). */
typedef struct {
    short nchild;
    char tagn[10][14]; short tagc[10]; short ntagn;
    sdat_t last[SEL_PSIB];     /* most recent children, newest first */
    short nlast;
    short last_elidx;
    char last_inl[512];
} fam_t;
static fam_t famstk[40];
static void sdat_init(sdat_t *d, const char *tag) {
    scopy(d->tag, tag, 14); d->cls[0] = 0; d->id[0] = 0; d->nat = 0;
    d->cix = -1; d->tix = -1; d->nsib = -1; d->ntib = -1; d->empty = true;
}
static void sdat_from(const char *rawtag, const char *tag, sdat_t *d) {
    sdat_init(d, tag);
    get_attr(rawtag, "class", d->cls, 96);
    get_attr(rawtag, "id", d->id, 48);
    /* generic attributes: walk the raw tag once, keep name=value
       pairs other than class/id/style (those have their own paths) */
    const char *r = rawtag + slen(tag);
    while (*r && d->nat < 6) {
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '/') r++;
        if (!*r || *r == '>') break;
        const char *ns = r;
        while (*r && *r != '=' && *r != ' ' && *r != '\t' && *r != '>' && *r != '/') r++;
        int nl = (int)(r - ns);
        if (nl <= 0) { r++; continue; }
        while (*r == ' ' || *r == '\t') r++;
        if (*r != '=') continue;   /* bare attribute: presence only */
        r++;
        while (*r == ' ' || *r == '\t') r++;
        char vb[48]; int vo = 0;
        if (*r == '"' || *r == '\'') {
            char q = *r; r++;
            while (*r && *r != q && vo < 47) vb[vo++] = *r++;
            if (*r) r++;
        } else {
            while (*r && *r != ' ' && *r != '\t' && *r != '>' && vo < 47) vb[vo++] = *r++;
        }
        vb[vo] = 0;
        char nm[20]; int no = 0;
        for (int k = 0; k < nl && no < 19; k++) { char c = ns[k]; if (c >= 'A' && c <= 'Z') c += 32; nm[no++] = c; }
        nm[no] = 0;
        if (ci_eq(nm, "class", no) || ci_eq(nm, "id", no) || ci_eq(nm, "style", no)) continue;
        scopy(d->at_name[d->nat], nm, 20);
        scopy(d->at_val[d->nat], vb, 48);
        d->nat++;
    }
}
/* presence marker for bare attributes (checked, hidden, ...) */
static void sdat_bare(const char *rawtag, const char *tag, sdat_t *d) {
    const char *r = rawtag + slen(tag);
    while (*r && d->nat < 6) {
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '/') r++;
        if (!*r || *r == '>') break;
        const char *ns = r;
        while (*r && *r != '=' && *r != ' ' && *r != '\t' && *r != '>' && *r != '/') r++;
        int nl = (int)(r - ns);
        const char *save = r;
        while (*r == ' ' || *r == '\t') r++;
        if (*r == '=') {   /* valued attribute: skip its value */
            r++;
            while (*r == ' ' || *r == '\t') r++;
            if (*r == '"' || *r == '\'') { char q = *r; r++; while (*r && *r != q) r++; if (*r) r++; }
            else while (*r && *r != ' ' && *r != '\t' && *r != '>') r++;
            continue;
        }
        r = save;
        if (nl <= 0) { r++; continue; }
        char nm[20]; int no = 0;
        for (int k = 0; k < nl && no < 19; k++) { char c = ns[k]; if (c >= 'A' && c <= 'Z') c += 32; nm[no++] = c; }
        nm[no] = 0;
        if (ci_eq(nm, "class", no) || ci_eq(nm, "id", no) || ci_eq(nm, "style", no)) continue;
        bool dup = false;
        for (int k = 0; k < d->nat; k++) if (ci_eq(d->at_name[k], nm, no) && (int)slen(d->at_name[k]) == no) dup = true;
        if (dup) continue;
        scopy(d->at_name[d->nat], nm, 20);
        d->at_val[d->nat][0] = 0;
        d->nat++;
    }
}
/* register a new element child in its parent's family; fills the
   child's sdat sibling fields and previous-sibling snapshots */
static void fam_child(fam_t *F, sdat_t *d) {
    d->cix = F->nchild;
    d->nsib = -1; d->ntib = -1;
    d->tix = 0;
    int ti = -1;
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d->tag)) { ti = k; break; }
    if (ti < 0 && F->ntagn < 10) { ti = F->ntagn++; scopy(F->tagn[ti], d->tag, 14); F->tagc[ti] = 0; }
    if (ti >= 0) { d->tix = F->tagc[ti]; F->tagc[ti]++; }
    F->nchild++;
}
static void fam_note_child(fam_t *F, const sdat_t *d, int elidx, const char *inl) {
    for (int k = SEL_PSIB - 1; k > 0; k--) F->last[k] = F->last[k - 1];
    F->last[0] = *d;
    if (F->nlast < SEL_PSIB) F->nlast++;
    F->last_elidx = (short)elidx;
    scopy(F->last_inl, inl ? inl : "", 512);
}
static void ctx_push(const sdat_t *d) {
    if (ctxdepth >= 40) return;
    cctx_t *c = &ctxstk[ctxdepth];
    c->s = *d; c->npsib = 0; c->ncust = 0; c->nicust = 0;
    ctxdepth++;
    fam_t *F = &famstk[ctxdepth - 1];
    F->nchild = 0; F->ntagn = 0; F->nlast = 0; F->last_elidx = -1; F->last_inl[0] = 0;
}
/* when stack frame `par` closes, its most recent child is final:
   recompute that child's style with the true sibling totals and
   patch paint-level results. Lines/boxes already emitted keep the
   provisional geometry (flow positions cannot be redone); the els[]
   computed style, the box border and matching line backgrounds --
   all read at render time -- do get the corrected values. */
static void ctx_fixup_last(int par) {
    fam_t *F = &famstk[par];
    if (F->last_elidx < 0 || F->nlast == 0) return;
    int el = F->last_elidx;
    if (el >= nels) return;
    sdat_t d = F->last[0];
    d.nsib = F->nchild;
    int ti = -1;
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d.tag)) { ti = k; break; }
    d.ntib = ti >= 0 ? F->tagc[ti] : d.tix + 1;
    /* full chain for the recompute: real ancestors + patched target */
    static cctx_t ch2[41];
    int dep = 0;
    for (int k = 0; k <= par && dep < 40; k++) ch2[dep++] = ctxstk[k];
    ch2[dep].s = d; ch2[dep].npsib = 0; ch2[dep].ncust = 0; ch2[dep].nicust = 0;
    for (int k = 0; k < F->nlast - 1 && k < SEL_PSIB; k++) ch2[dep].psib[ch2[dep].npsib++] = F->last[k + 1];
    dep++;
    const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
    cdelta old = els[el].st;
    cdelta nst;
    style_for(&nst, ch2, dep, F->last_inl[0] ? F->last_inl : 0, par_st);
    { int pfs = par > 0 ? sstack[par - 1].fspx : FS_DEFAULT; if (pfs <= 0) pfs = FS_DEFAULT; style_resolve(&nst, pfs); }
    elpatch_t *pt = patch_find(els[el].id[0] ? els[el].id : 0, layout_gen, el, false);
    if (pt && pt->has_st) delta_apply(&nst, &pt->st);
    els[el].st = nst;
    els[el].cix = d.cix; els[el].tix = d.tix;
    int bi = els[el].box;
    if (bi >= 0 && bi < nboxes) {
        box_t *b = &boxes[bi];
        b->bc = nst.bc;
        b->bw = (short)box_bw(&nst);
        b->bstyle = nst.bstyle;
    }
    if (old.bg != nst.bg && nst.bg != 0xFFFFFFFFu && els[el].line0 >= 0) {
        int l1 = els[el].line1 >= els[el].line0 ? els[el].line1 : els[el].line0;
        for (int l = els[el].line0; l <= l1 && l < MAXL; l++)
            if (linebg[l] == old.bg || old.bg == 0xFFFFFFFFu) linebg[l] = nst.bg;
    }
}

"""

S = rep(S, "static void push_elem(const char *tag, const cdelta *st, bool is_block) {",
        HELP + "static void push_elem(const char *tag, const cdelta *st, bool is_block) {",
        tag="ctx-help")

# pop_elem: fixups before truncation + ctxdepth sync
S = rep(S, """            if (closed_out) *closed_out = sstack[i].st;
            bool was_block = sstack[i].is_block;""",
"""            if (closed_out) *closed_out = sstack[i].st;
            /* o172: parents being closed finalize their last child */
            for (int k = i; k < ssp; k++) ctx_fixup_last(k);
            ctxdepth = i;
            bool was_block = sstack[i].is_block;""", tag="pop-fixup")

# layout(): counter resets
S = rep(S, """    nposq = 0; pos_reparse = false; pos_part = 0;
    pos_rel_n = 0; pos_abs_n = 0; pos_fix_n = 0; pos_stky_n = 0; pos_clip_n = 0;""",
"""    nposq = 0; pos_reparse = false; pos_part = 0;
    pos_rel_n = 0; pos_abs_n = 0; pos_fix_n = 0; pos_stky_n = 0; pos_clip_n = 0;
    sel_desc_n = 0; sel_child_n = 0; sel_adj_n = 0; sel_sib_n = 0; sel_attr_n = 0; sel_pseudo_n = 0;
    sel_dyn_n = 0; sel_notx_n = 0; sel_bad_n = 0; el_over_n = 0;
    var_used_n = 0; var_fb_n = 0; var_bad_n = 0; var_cyc_n = 0;
    media_on_n = 0; media_off_n = 0; media_type_n = 0; media_unk_n = 0;
    imp_n = 0; imp_miss_n = 0;
    ctxdepth = 0; media_vw = cols_w * 8;""", tag="resets")

# layout(): root ctx push after push_elem("body", ...)
S = rep(S, """    cdelta root; delta_init(&root);
    push_elem("body", &root, true);
    if (ssp > 0) sstack[ssp - 1].boxidx = 0;""",
"""    cdelta root; delta_init(&root);
    push_elem("body", &root, true);
    { sdat_t rd; sdat_init(&rd, "body"); rd.cix = 0; rd.tix = 0; rd.nsib = 1; rd.ntib = 1; ctx_push(&rd); }
    if (ssp > 0) sstack[ssp - 1].boxidx = 0;""", tag="root-ctx")

# page_bg loop: old kind-0 selector check -> rule_is_tag
S = rep(S, """    for (int i = 0; i < nrules; i++) {
        if (rules[i].kind == 0 && rules[i].d.bg != 0xFFFFFFFFu && (tag_eq(rules[i].sel, "body") || tag_eq(rules[i].sel, "html"))) page_bg = rules[i].d.bg;
    }""",
"""    for (int i = 0; i < nrules; i++) {
        if (rules[i].d.bg != 0xFFFFFFFFu && (rule_is_tag(&rules[i], "body") || rule_is_tag(&rules[i], "html"))) page_bg = rules[i].d.bg;
    }""", tag="page_bg")

# prescan: media basis before parsing the pool
S = rep(S, """    css_pool[pooln] = 0;
    css_parse_block(css_pool, pooln);""",
"""    css_pool[pooln] = 0;
    media_vw = cols_w * 8;   /* o172: @media width basis for this page */
    css_parse_block(css_pool, pooln);""", tag="prescan-vw")

# [SEL]/[EL] dump after the [CSS] position counter block
S = rep(S, """        int nb = nboxes < 64 ? nboxes : 64;""",
"""        if (sel_desc_n || sel_child_n || sel_adj_n || sel_sib_n || sel_attr_n || sel_pseudo_n ||
            sel_dyn_n || sel_notx_n || sel_bad_n || el_over_n || var_used_n || var_fb_n || var_bad_n || var_cyc_n ||
            media_on_n || media_off_n || media_type_n || media_unk_n || imp_n || imp_miss_n) {
            serial_text("[SEL] desc="); serial_hex32((u32)sel_desc_n);
            serial_text(" child="); serial_hex32((u32)sel_child_n);
            serial_text(" adj="); serial_hex32((u32)sel_adj_n);
            serial_text(" sib="); serial_hex32((u32)sel_sib_n);
            serial_text(" attr="); serial_hex32((u32)sel_attr_n);
            serial_text(" pseudo="); serial_hex32((u32)sel_pseudo_n);
            serial_text(" dyn-part="); serial_hex32((u32)sel_dyn_n);
            serial_text(" notx-part="); serial_hex32((u32)sel_notx_n);
            serial_text(" bad="); serial_hex32((u32)sel_bad_n);
            serial_text(" elover="); serial_hex32((u32)el_over_n);
            serial_text(" var="); serial_hex32((u32)var_used_n);
            serial_text(" varfb="); serial_hex32((u32)var_fb_n);
            serial_text(" varbad="); serial_hex32((u32)var_bad_n);
            serial_text(" varcyc="); serial_hex32((u32)var_cyc_n);
            serial_text(" medon="); serial_hex32((u32)media_on_n);
            serial_text(" medoff="); serial_hex32((u32)media_off_n);
            serial_text(" medtype="); serial_hex32((u32)media_type_n);
            serial_text(" medunk="); serial_hex32((u32)media_unk_n);
            serial_text(" imp="); serial_hex32((u32)imp_n);
            serial_text(" impmiss="); serial_hex32((u32)imp_miss_n);
            serial_text("\\r\\n");
        }
        /* o172: computed-style evidence for registered elements
           (covers inline elements and pages beyond the 64-box dump) */
        { int ne = nels < 96 ? nels : 96;
          for (int i = 0; i < ne; i++) {
            serial_text("[EL] i="); serial_hex32((u32)i);
            serial_text(" tag="); serial_text(els[i].tag);
            serial_text(" id="); serial_text(els[i].id[0] ? els[i].id : "-");
            serial_text(" fg="); serial_hex32(els[i].st.fg);
            serial_text(" bg="); serial_hex32(els[i].st.bg);
            serial_text(" bold="); serial_hex32((u32)(els[i].st.bold < 0 ? 0 : els[i].st.bold));
            serial_text(" cix="); serial_hex32((u32)els[i].cix);
            serial_text("\\r\\n");
          } }
        int nb = nboxes < 64 ? nboxes : 64;""", tag="sel-dump")

save(PATH, S)
print("S5 OK")
