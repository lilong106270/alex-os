#!/usr/bin/env python3
# o172 patch part 4: cascade_pass + style_for rewrite.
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

OLD = """/* o168: rule matching for the four selector kinds done this step. */
static bool rule_match(const crule *r, const char *tag, const char *cls, const char *id) {
    if (r->kind == 0) return ci_eq(tag, r->sel, slen(r->sel)) && (int)slen(tag) == slen(r->sel);
    if (r->kind == 1) return cls && class_has(cls, r->sel);
    if (r->kind == 2) return id && ci_eq(id, r->sel, slen(r->sel)) && (int)slen(id) == slen(r->sel);
    /* kind 3: tag.cls compound: both parts must match */
    return ci_eq(tag, r->sel, slen(r->sel)) && (int)slen(tag) == slen(r->sel) && cls && class_has(cls, r->sel2);
}
/* o168: one cascade layer: matching rules applied in ascending
   specificity, source order inside one specificity level. */
static void cascade_pass(cdelta *eff, const char *tag, const char *cls, const char *id, bool imp) {
    static const short SPECS[4] = {1, 10, 11, 100};
    for (int s = 0; s < 4; s++)
        for (int i = 0; i < nrules; i++) {
            crule *r = &rules[i];
            if (r->spec != SPECS[s]) continue;
            if (rule_match(r, tag, cls, id)) delta_apply(eff, imp ? &r->di : &r->d);
        }
}
/* o168: real cascade. Order: UA defaults < author normal (specificity,
   then source order) < inline normal < author !important < inline
   !important. Inherited properties still unset afterwards are taken
   from the parent's computed style (parent = enclosing element). */
static void style_for(cdelta *eff, const char *tag, const char *cls, const char *id, const char *inline_style, const cdelta *parent) {
    delta_init(eff);"""

NEW = """/* o172: one cascade layer over the global (specificity, source)
   sequence. Matching is a full complex-selector match against the
   element's context chain. A rule's var()-carrying declarations
   (stored raw) are expanded and re-parsed at the rule's own cascade
   position, against the current element's environment. */
static void apply_raw(cdelta *eff, const char *raw) {
    if (!raw[0]) return;
    cdelta td; delta_init(&td);
    cdelta tdi; delta_init(&tdi);
    pd_expand = true;
    parse_decls(raw, slen(raw), &td, &tdi);
    pd_expand = false;
    delta_apply(eff, &td);
    delta_apply(eff, &tdi);
}
static void cascade_pass(cdelta *eff, cctx_t *ch, int depth, bool imp) {
    for (int oi = 0; oi < nrules; oi++) {
        crule *r = &rules[rule_order[oi]];
        if (!sel_match_chain(r, ch, depth)) continue;
        delta_apply(eff, imp ? &r->di : &r->d);
        apply_raw(eff, imp ? r->rawi : r->raw);
    }
}
/* o172: build the target element's rule-defined custom properties:
   every rule matching the target (in cascade order) contributes its
   --name declarations, later ones winning. Ancestors' stores were
   built when they were styled; ad-hoc chains rebuild them here. */
static void ctx_build_cust(cctx_t *ch, int depth) {
    for (int j = 0; j < depth; j++) {
        if (ch[j].ncust > 0) continue;   /* built when this ctx was the target (or by an earlier call) */
        for (int oi = 0; oi < nrules; oi++) {
            crule *r = &rules[rule_order[oi]];
            if (!r->ncust) continue;
            if (!sel_match_chain(r, ch, j + 1)) continue;
            for (int k = 0; k < r->ncust; k++)
                cust_set(ch[j].cust, ch[j].custv, &ch[j].ncust, r->cust[k], slen(r->cust[k]), r->custv[k], slen(r->custv[k]));
        }
    }
}
/* o168 cascade, o172 signature: the element is ch[depth-1] of a
   context chain (ancestors + previous siblings). Order: UA defaults
   < author normal (specificity, then source order) < inline normal
   < author !important < inline !important. Inherited properties
   still unset afterwards are taken from the parent's computed style
   (parent = enclosing element, a cdelta chain separate from ctx). */
static void style_for(cdelta *eff, cctx_t *ch, int depth, const char *inline_style, const cdelta *parent) {
    const char *tag = depth > 0 ? ch[depth - 1].s.tag : "";
    cctx_t *tgt = depth > 0 ? &ch[depth - 1] : 0;
    if (tgt && inline_style) cust_scan(inline_style, slen(inline_style), tgt->icust, tgt->icustv, &tgt->nicust);
    ctx_build_cust(ch, depth);
    g_vchain = ch; g_vdepth = depth;
    delta_init(eff);"""

S = rep(S, OLD, NEW, tag="cascade/style_for")

# inline parse inside style_for: surround with pd_expand
S = rep(S, """    cascade_pass(eff, tag, cls, id, false);
    cdelta di_n; delta_init(&di_n);
    cdelta di_i; delta_init(&di_i);
    if (inline_style) parse_decls(inline_style, slen(inline_style), &di_n, &di_i);
    delta_apply(eff, &di_n);
    cascade_pass(eff, tag, cls, id, true);
    delta_apply(eff, &di_i);""",
"""    cascade_pass(eff, ch, depth, false);
    cdelta di_n; delta_init(&di_n);
    cdelta di_i; delta_init(&di_i);
    if (inline_style) { pd_expand = true; parse_decls(inline_style, slen(inline_style), &di_n, &di_i); pd_expand = false; }
    delta_apply(eff, &di_n);
    cascade_pass(eff, ch, depth, true);
    delta_apply(eff, &di_i);
    g_vchain = 0; g_vdepth = 0;""", tag="inline-expand")

save(PATH, S)
print("S4b OK (cascade + style_for)")
