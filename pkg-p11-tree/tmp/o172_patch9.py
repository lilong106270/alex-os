#!/usr/bin/env python3
# o172 patch part 9: generalize the close-time fixup to last-of-type
# candidates, gated on pages that use last-family pseudo-classes.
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

# gate flag, declared with the early counters
S = rep(S, """static int imp_n, imp_miss_n;
static int g_media_cols;""",
"""static int imp_n, imp_miss_n;
static int g_media_cols;
static bool g_fixup_needed;   /* page uses :last-child/:last-of-type/:nth-last-* */""",
        tag="gate-decl")

# set the flag when such a pseudo is parsed (incl. inside :not)
S = rep(S, """        if (ci_eq(nm, "last-child", slen(nm)) && slen(nm) == 10) { ss->op = PS_LAST; return j; }""",
"""        if (ci_eq(nm, "last-child", slen(nm)) && slen(nm) == 10) { ss->op = PS_LAST; g_fixup_needed = true; return j; }""",
        tag="gate-last")
S = rep(S, """        if (ci_eq(nm, "last-of-type", slen(nm)) && slen(nm) == 12) { ss->op = PS_LTYPE; return j; }""",
"""        if (ci_eq(nm, "last-of-type", slen(nm)) && slen(nm) == 12) { ss->op = PS_LTYPE; g_fixup_needed = true; return j; }""",
        tag="gate-ltype")
S = rep(S, """        if (ci_eq(nm, "nth-last-child", slen(nm)) && slen(nm) == 14 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLAST; return j; }""",
"""        if (ci_eq(nm, "nth-last-child", slen(nm)) && slen(nm) == 14 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLAST; g_fixup_needed = true; return j; }""",
        tag="gate-nlast")
S = rep(S, """        if (ci_eq(nm, "nth-last-of-type", slen(nm)) && slen(nm) == 16 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLTYPE; return j; }""",
"""        if (ci_eq(nm, "nth-last-of-type", slen(nm)) && slen(nm) == 16 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLTYPE; g_fixup_needed = true; return j; }""",
        tag="gate-nltype")

# reset per stylesheet parse
S = rep(S, """static void css_parse_block(const char *css, int n) {
    css_parse_region(css, n, 0);""",
"""static void css_parse_block(const char *css, int n) {
    g_fixup_needed = false;
    css_parse_region(css, n, 0);""",
        tag="gate-reset")

# fam_t: per-type last-child records
S = rep(S, """    sdat_t last[SEL_PSIB];     /* most recent children, newest first */
    short nlast;
    short last_elidx;
    char last_inl[512];
} fam_t;""",
"""    sdat_t last[SEL_PSIB];     /* most recent children, newest first */
    short nlast;
    short last_elidx;
    char last_inl[512];
    short lastt_el[10];        /* most recent child per tag (last-of-type fixup) */
    char lastt_inl[10][160];
} fam_t;""", tag="fam-types")
S = rep(S, """    fam_t *F = &famstk[ctxdepth - 1];
    F->nchild = 0; F->ntagn = 0; F->nlast = 0; F->last_elidx = -1; F->last_inl[0] = 0;""",
"""    fam_t *F = &famstk[ctxdepth - 1];
    F->nchild = 0; F->ntagn = 0; F->nlast = 0; F->last_elidx = -1; F->last_inl[0] = 0;
    for (int k = 0; k < 10; k++) { F->lastt_el[k] = -1; F->lastt_inl[k][0] = 0; }""",
        tag="fam-init")
S = rep(S, """static void fam_note_child(fam_t *F, const sdat_t *d, int elidx, const char *inl) {
    for (int k = SEL_PSIB - 1; k > 0; k--) F->last[k] = F->last[k - 1];
    F->last[0] = *d;
    if (F->nlast < SEL_PSIB) F->nlast++;
    F->last_elidx = (short)elidx;
    scopy(F->last_inl, inl ? inl : "", 512);
}""",
"""static void fam_note_child(fam_t *F, const sdat_t *d, int elidx, const char *inl) {
    for (int k = SEL_PSIB - 1; k > 0; k--) F->last[k] = F->last[k - 1];
    F->last[0] = *d;
    if (F->nlast < SEL_PSIB) F->nlast++;
    F->last_elidx = (short)elidx;
    scopy(F->last_inl, inl ? inl : "", 512);
    for (int k = 0; k < F->ntagn; k++) if (tag_eq(F->tagn[k], d->tag)) {
        F->lastt_el[k] = (short)elidx;
        scopy(F->lastt_inl[k], inl ? inl : "", 160);
        break;
    }
}""", tag="fam-note")

# shared write-back + types fixup; refactor ctx_fixup_last's tail
S = rep(S, """    const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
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
}""",
"""    const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
    cdelta nst;
    style_for(&nst, ch2, dep, F->last_inl[0] ? F->last_inl : 0, par_st);
    fixup_write(par, el, &nst, &d);
}
/* write a fixup-recomputed style back: JS patch merge, els[] record,
   box border and line backgrounds (all render-time reads) */
static void fixup_write(int par, int el, cdelta *nst, const sdat_t *d) {
    { int pfs = par > 0 ? sstack[par - 1].fspx : FS_DEFAULT; if (pfs <= 0) pfs = FS_DEFAULT; style_resolve(nst, pfs); }
    cdelta old = els[el].st;
    elpatch_t *pt = patch_find(els[el].id[0] ? els[el].id : 0, layout_gen, el, false);
    if (pt && pt->has_st) delta_apply(nst, &pt->st);
    els[el].st = *nst;
    els[el].cix = d->cix; els[el].tix = d->tix;
    int bi = els[el].box;
    if (bi >= 0 && bi < nboxes) {
        box_t *b = &boxes[bi];
        b->bc = nst->bc;
        b->bw = (short)box_bw(nst);
        b->bstyle = nst->bstyle;
    }
    if (old.bg != nst->bg && nst->bg != 0xFFFFFFFFu && els[el].line0 >= 0) {
        int l1 = els[el].line1 >= els[el].line0 ? els[el].line1 : els[el].line0;
        for (int l = els[el].line0; l <= l1 && l < MAXL; l++)
            if (linebg[l] == old.bg || old.bg == 0xFFFFFFFFu) linebg[l] = nst->bg;
    }
}
/* last-of-type candidates: the most recent child of each tag is
   final when the parent closes, even if other tags follow it. The
   sdat is rebuilt from the els[] record (its :empty is approximated
   by "no text captured"; previous siblings are not replayed on this
   path, so sibling combinators do not re-match here). */
static void ctx_fixup_types(int par) {
    fam_t *F = &famstk[par];
    for (int ti = 0; ti < F->ntagn; ti++) {
        int el = F->lastt_el[ti];
        if (el < 0 || el >= nels || el == F->last_elidx) continue;
        elrec_t *er = &els[el];
        sdat_t d; sdat_init(&d, er->tag);
        scopy(d.cls, er->cls, 96); scopy(d.id, er->id, 48);
        d.nat = er->nat;
        for (int k = 0; k < er->nat; k++) { scopy(d.at_name[k], er->at_name[k], 20); scopy(d.at_val[k], er->at_val[k], 48); }
        d.cix = er->cix; d.tix = er->tix;
        d.nsib = F->nchild; d.ntib = F->tagc[ti];
        d.empty = er->text[0] == 0;
        static cctx_t ch3[41];
        int dep = 0;
        for (int k = 0; k <= par && dep < 40; k++) ch3[dep++] = ctxstk[k];
        ch3[dep].s = d; ch3[dep].npsib = 0; ch3[dep].ncust = 0; ch3[dep].nicust = 0;
        dep++;
        const cdelta *par_st = par > 0 ? &sstack[par - 1].st : 0;
        cdelta nst;
        style_for(&nst, ch3, dep, F->lastt_inl[ti][0] ? F->lastt_inl[ti] : 0, par_st);
        fixup_write(par, el, &nst, &d);
    }
}""", tag="fixup-types")

# forward declaration: fixup_write is used by ctx_fixup_last above its definition
S = rep(S, """static void ctx_fixup_last(int par) {""",
"""static void fixup_write(int par, int el, cdelta *nst, const sdat_t *d);
static void ctx_fixup_last(int par) {""", tag="fixup-fwd")

# pop_elem: run types fixup too, all gated
S = rep(S, """            /* o172: parents being closed finalize their last child */
            for (int k = i; k < ssp; k++) ctx_fixup_last(k);""",
"""            /* o172: parents being closed finalize their last child
               (and last-of-type children) -- only on pages whose
               stylesheet uses last-family pseudo-classes */
            if (g_fixup_needed) for (int k = i; k < ssp; k++) { ctx_fixup_last(k); ctx_fixup_types(k); }""",
        tag="pop-gate")

save(PATH, S)
print("S9 OK")
