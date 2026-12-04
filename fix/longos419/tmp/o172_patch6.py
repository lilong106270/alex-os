#!/usr/bin/env python3
# o172 patch part 6: call sites.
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

# ---- text/child emptiness helpers, before push_elem ----
S = rep(S, "static void push_elem(const char *tag, const cdelta *st, bool is_block) {",
"""static void ctx_note_elem_child(void) {
    /* the element just pushed is a child of ctxstk[depth-2]: that
       element is no longer :empty, in its live ctx and in the copy
       its own parent family keeps of it */
    if (ctxdepth >= 2) {
        ctxstk[ctxdepth - 2].s.empty = false;
        if (ctxdepth >= 3 && famstk[ctxdepth - 3].nlast > 0) famstk[ctxdepth - 3].last[0].empty = false;
    }
}
static void ctx_note_text(void) {
    /* a non-whitespace text run inside the innermost open element */
    if (ctxdepth > 0) ctxstk[ctxdepth - 1].s.empty = false;
    if (ctxdepth >= 2 && famstk[ctxdepth - 2].nlast > 0) famstk[ctxdepth - 2].last[0].empty = false;
}
static void push_elem(const char *tag, const cdelta *st, bool is_block) {""",
        tag="note-helpers")

# ---- tbl_spec_from ----
S = rep(S, """    char cls[128] = "", id[64] = "", inl[512] = "", wbuf[32] = "";
    get_attr(rawtag, "class", cls, 128);
    get_attr(rawtag, "id", id, 64);
    get_attr(rawtag, "style", inl, 512);
    cdelta cst; style_for(&cst, "td", cls, id, inl[0] ? inl : 0, 0);""",
"""    char inl[512] = "", wbuf[32] = "";
    get_attr(rawtag, "style", inl, 512);
    /* o172: chain = live parse chain + this cell as target (its
       sibling position inside the row is not tracked here) */
    static cctx_t ch3[41];
    int dep = 0;
    for (int k = 0; k < ctxdepth && dep < 40; k++) ch3[dep++] = ctxstk[k];
    { sdat_t sd; sdat_from(rawtag, "td", &sd); sdat_bare(rawtag, "td", &sd);
      ch3[dep].s = sd; ch3[dep].npsib = 0; ch3[dep].ncust = 0; ch3[dep].nicust = 0; dep++; }
    cdelta cst; style_for(&cst, ch3, dep, inl[0] ? inl : 0, 0);""",
        tag="tbl_spec_from")

# ---- fx_measure ----
S = rep(S, """            cdelta ist; style_for(&ist, tg, cls, id, inl[0] ? inl : 0, par);""",
"""            /* o172: chain = live parse chain + this child as target.
               The prescan does not push intermediate elements, so
               selectors reaching across prescan levels lose the
               intermediate ancestors here; the main flow restyles
               every element with the full chain. */
            static cctx_t ch4[41];
            int dep = 0;
            for (int k = 0; k < ctxdepth && dep < 40; k++) ch4[dep++] = ctxstk[k];
            { sdat_t sd; sdat_from(rawtag, tg, &sd); sdat_bare(rawtag, tg, &sd);
              ch4[dep].s = sd; ch4[dep].npsib = 0; ch4[dep].ncust = 0; ch4[dep].nicust = 0; dep++; }
            cdelta ist; style_for(&ist, ch4, dep, inl[0] ? inl : 0, par);""",
        tag="fx_measure")

# ---- fx_prescan ----
S = rep(S, """            cdelta ist; style_for(&ist, tg, cls, id, inl[0] ? inl : 0, cst);""",
"""            static cctx_t ch5[41];
            int dep = 0;
            for (int k = 0; k < ctxdepth && dep < 40; k++) ch5[dep++] = ctxstk[k];
            { sdat_t sd; sdat_from(rawtag, tg, &sd); sdat_bare(rawtag, tg, &sd);
              ch5[dep].s = sd; ch5[dep].npsib = 0; ch5[dep].ncust = 0; ch5[dep].nicust = 0; dep++; }
            cdelta ist; style_for(&ist, ch5, dep, inl[0] ? inl : 0, cst);""",
        tag="fx_prescan")

# ---- pos_pass2 fake ctx ----
S = rep(S, """        posent_t *E = &posq[qi];
        int saved_ssp = ssp;""",
"""        posent_t *E = &posq[qi];
        int saved_ssp = ssp;
        int saved_ctx = ctxdepth;""", tag="pos2-save")
S = rep(S, """        parse_content(E->snap);
        ssp = saved_ssp;""",
"""        { sdat_t fd; sdat_init(&fd, "div"); fd.cix = 0; fd.tix = 0; fd.nsib = 1; fd.ntib = 1; ctx_push(&fd); }
        parse_content(E->snap);
        ssp = saved_ssp;
        ctxdepth = saved_ctx;""", tag="pos2-ctx")

# ---- main path: ctx build + style_for + registration ----
S = rep(S, """                const cdelta *par = ssp > 0 ? &sstack[ssp - 1].st : 0;
                cdelta st; style_for(&st, tag, cls, id, inl[0] ? inl : 0, par);""",
"""                const cdelta *par = ssp > 0 ? &sstack[ssp - 1].st : 0;
                /* o172: build the element's selector context. The
                   parent's family assigns sibling positions; previous
                   siblings are snapshotted after the push. A trailing
                   '/' (self-closing syntax) starts out :empty;
                   content and children clear it as they stream. */
                sdat_t sd; sdat_from(rawtag, tag, &sd); sdat_bare(rawtag, tag, &sd);
                { int rl2 = slen(rawtag); if (!(rl2 > 0 && rawtag[rl2 - 1] == '/')) sd.empty = false; }
                if (ctxdepth > 0 && ctxdepth <= 40) fam_child(&famstk[ctxdepth - 1], &sd);
                ctx_push(&sd);
                if (ctxdepth >= 2) {
                    fam_t *PF = &famstk[ctxdepth - 2];
                    cctx_t *nc = &ctxstk[ctxdepth - 1];
                    for (int k = 0; k < PF->nlast && k < SEL_PSIB; k++) nc->psib[nc->npsib++] = PF->last[k];
                }
                ctx_note_elem_child();
                cdelta st; style_for(&st, ctxstk, ctxdepth, inl[0] ? inl : 0, par);""",
        tag="main-ctx")

S = rep(S, """                    els[elidx].box = -1;
                    els[elidx].link = -1;""",
"""                    els[elidx].box = -1;
                    els[elidx].link = -1;
                    els[elidx].nat = sd.nat;
                    for (int k = 0; k < sd.nat; k++) { scopy(els[elidx].at_name[k], sd.at_name[k], 20); scopy(els[elidx].at_val[k], sd.at_val[k], 48); }
                    els[elidx].cix = sd.cix; els[elidx].tix = sd.tix;""",
        tag="main-reg")

S = rep(S, """                    els[elidx].st = st;
                }""",
"""                    els[elidx].st = st;
                }
                else el_over_n++;""", tag="main-over")

S = rep(S, """                if (st.hide == 1) { p = skip_element(after, tag); continue; }""",
"""                if (ctxdepth >= 2) fam_note_child(&famstk[ctxdepth - 2], &sd, elidx, inl);
                if (st.hide == 1) { p = skip_element(after, tag); continue; }""",
        tag="main-note")

# ---- text run: emptiness ----
S = rep(S, """            if (o) {
                tbuf[o] = 0;
                /* o170: a non-whitespace text run directly inside a""",
"""            if (o) {
                tbuf[o] = 0;
                for (int k = 0; k < o; k++) if (tbuf[k] != ' ' && tbuf[k] != '\\t' && tbuf[k] != '\\n' && tbuf[k] != '\\r') { ctx_note_text(); break; }
                /* o170: a non-whitespace text run directly inside a""",
        tag="text-note")

# ---- JS-side selector matching ----
S = rep(S, """static bool sel_match(const elrec_t *e, const char *sel) {
    if (sel[0] == '#') return e->id[0] && id_eq(e->id, sel + 1);
    if (sel[0] == '.') return class_has(e->cls, sel + 1);
    return tag_eq(e->tag, sel);
}""",
"""/* o172: querySelector shares the CSS engine's selector parser and
   matcher (o167 3.o172: one selector dialect, not two). The chain is
   rebuilt from the box tree; previous siblings are not reconstructed
   on this path, so sibling combinators do not match here (counted
   nowhere -- the [SEL] counters describe stylesheet parsing only). */
static bool sel_match(const elrec_t *e, const char *sel) {
    static crule tmp;
    int sv0 = sel_desc_n, sv1 = sel_child_n, sv2 = sel_adj_n, sv3 = sel_sib_n, sv4 = sel_attr_n, sv5 = sel_pseudo_n;
    int pr = sel_parse_complex(sel, slen(sel), &tmp);
    sel_desc_n = sv0; sel_child_n = sv1; sel_adj_n = sv2; sel_sib_n = sv3; sel_attr_n = sv4; sel_pseudo_n = sv5;
    if (pr != 1) return false;
    if (tmp.ncp == 1) {
        sdat_t d; sdat_init(&d, e->tag);
        scopy(d.cls, e->cls, 96); scopy(d.id, e->id, 48);
        d.nat = e->nat;
        for (int k = 0; k < e->nat; k++) { scopy(d.at_name[k], e->at_name[k], 20); scopy(d.at_val[k], e->at_val[k], 48); }
        d.cix = e->cix; d.tix = e->tix;
        return comp_match(&tmp.cp[0], &d);
    }
    int bi = e->box;
    if (bi < 0 || bi >= nboxes) return false;
    static cctx_t ch6[41];
    int path[41]; int np = 0;
    for (int b = bi; b >= 0 && np < 41; b = boxes[b].parent) path[np++] = b;
    int dep = 0;
    for (int k = np - 1; k >= 0 && dep < 41; k--) {
        box_t *b = &boxes[path[k]];
        cctx_t *c = &ch6[dep];
        c->npsib = 0; c->ncust = 0; c->nicust = 0;
        if (b->elidx >= 0 && b->elidx < nels) {
            elrec_t *er = &els[b->elidx];
            sdat_init(&c->s, er->tag);
            scopy(c->s.cls, er->cls, 96); scopy(c->s.id, er->id, 48);
            c->s.nat = er->nat;
            for (int m = 0; m < er->nat; m++) { scopy(c->s.at_name[m], er->at_name[m], 20); scopy(c->s.at_val[m], er->at_val[m], 48); }
            c->s.cix = er->cix; c->s.tix = er->tix;
        } else sdat_init(&c->s, b->tag);
        dep++;
    }
    return sel_match_chain(&tmp, ch6, dep);
}""", tag="js-sel")

save(PATH, S)
print("S6 OK")
