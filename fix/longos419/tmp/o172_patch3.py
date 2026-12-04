#!/usr/bin/env python3
# o172 patch part 3: selector parser + matcher + media + css_parse_block
# rewrite + cascade_pass/style_for rewrite.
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

# ---------- selector parser + matcher (inserted before css_parse_block) ----------
SELPARSE = r"""
/* ---------------- o172: selector parsing + matching ---------------- */
static bool ss_ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}
static int ss_read_ident(const char *s, int n, int i, char *out, bool lower) {
    int o = 0;
    while (i < n && ss_ident_char(s[i]) && o < SEL_STR - 1) {
        char c = s[i];
        if (lower && c >= 'A' && c <= 'Z') c += 32;
        out[o++] = c; i++;
    }
    out[o] = 0;
    return i;
}
/* an+b micro-grammar: odd | even | <int> | [+-]?[a]n [+- b]? */
static bool ss_parse_nth(const char *s, int n, short *oa, short *ob) {
    char buf[24]; int m = n < 23 ? n : 23, o = 0;
    for (int i = 0; i < m; i++) if (s[i] != ' ' && s[i] != '\t') { char c = s[i]; if (c >= 'A' && c <= 'Z') c += 32; buf[o++] = c; }
    buf[o] = 0; n = o;
    if (n == 3 && ci_eq(buf, "odd", 3)) { *oa = 2; *ob = 1; return true; }
    if (n == 4 && ci_eq(buf, "even", 4)) { *oa = 2; *ob = 0; return true; }
    int ni = -1;
    for (int i = 0; i < n; i++) if (buf[i] == 'n') { ni = i; break; }
    if (ni < 0) {   /* plain integer: a = 0, b = value */
        int v = 0, i = 0; bool neg = false, any = false;
        if (i < n && (buf[i] == '+' || buf[i] == '-')) { neg = buf[i] == '-'; i++; }
        while (i < n && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != n) return false;
        *oa = 0; *ob = (short)(neg ? -v : v);
        return true;
    }
    int a;
    if (ni == 0 || (ni == 1 && buf[0] == '+')) a = 1;
    else if (ni == 1 && buf[0] == '-') a = -1;
    else {
        int v = 0, i = 0; bool neg = false;
        if (buf[i] == '+' || buf[i] == '-') { neg = buf[i] == '-'; i++; }
        bool any = false;
        while (i < ni && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != ni) return false;
        a = neg ? -v : v;
    }
    int b = 0;
    if (ni + 1 < n) {
        int i = ni + 1; bool neg = false;
        if (buf[i] == '+' || buf[i] == '-') { neg = buf[i] == '-'; i++; } else return false;
        int v = 0; bool any = false;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); i++; any = true; }
        if (!any || i != n) return false;
        b = neg ? -v : v;
    }
    *oa = (short)a; *ob = (short)b;
    return true;
}
/* parse one simple selector at s[i] into ss. Returns new i, or -1 on
   failure, or -2 when a dynamic pseudo-class is found (the whole
   rule is then counted and skipped: no interaction-state pipeline
   exists, so :hover & friends must never pretend to match). */
static int ss_parse_one(const char *s, int n, int i, ssel_t *ss, scomp_t *comp) {
    ss->kind = 0; ss->op = 0; ss->inner = 0; ss->name[0] = 0; ss->val[0] = 0; ss->na = 0; ss->nb = 0; ss->sub = 0;
    char c = s[i];
    if (c == '*') return i + 1;   /* universal: no condition, no specificity */
    if (c == '.') { ss->kind = SS_CLS; return ss_read_ident(s, n, i + 1, ss->name, false); }
    if (c == '#') { ss->kind = SS_ID; return ss_read_ident(s, n, i + 1, ss->name, false); }
    if (c == '[') {
        int j = i + 1;
        while (j < n && s[j] == ' ') j++;
        j = ss_read_ident(s, n, j, ss->name, true);
        if (!ss->name[0]) return -1;
        while (j < n && s[j] == ' ') j++;
        ss->kind = SS_ATR; ss->op = 0;
        if (j < n && s[j] == ']') return j + 1;
        if (j < n && s[j] == '=') { ss->op = 1; j++; }
        else if (j + 1 < n && s[j + 1] == '=') {
            if (s[j] == '~') ss->op = 2;
            else if (s[j] == '|') ss->op = 3;
            else if (s[j] == '^') ss->op = 4;
            else if (s[j] == '$') ss->op = 5;
            else if (s[j] == '*') ss->op = 6;
            else return -1;
            j += 2;
        } else return -1;
        while (j < n && s[j] == ' ') j++;
        if (j < n && (s[j] == '"' || s[j] == '\'')) {
            char q = s[j]; j++;
            int o = 0;
            while (j < n && s[j] != q && o < SEL_STR - 1) ss->val[o++] = s[j++];
            ss->val[o] = 0;
            if (j < n) j++;
        } else {
            int o = 0;
            while (j < n && s[j] != ']' && s[j] != ' ' && o < SEL_STR - 1) ss->val[o++] = s[j++];
            ss->val[o] = 0;
        }
        while (j < n && s[j] == ' ') j++;
        if (j < n && (s[j] == 'i' || s[j] == 'I' || s[j] == 's' || s[j] == 'S')) { j++; while (j < n && s[j] == ' ') j++; }  /* case flag: values compare case-sensitively anyway; accepted and noted */
        if (j < n && s[j] == ']') return j + 1;
        return -1;
    }
    if (c == ':') {
        if (i + 1 < n && s[i + 1] == ':') return -1;   /* pseudo-elements unsupported */
        char nm[24];
        int j = ss_read_ident(s, n, i + 1, nm, true);
        if (!nm[0]) return -1;
        /* argument in parens, if present */
        char arg[40]; int argn = -1;
        if (j < n && s[j] == '(') {
            int d = 1, k = j + 1; argn = 0;
            while (k < n && d > 0) {
                if (s[k] == '(') d++;
                else if (s[k] == ')') { d--; if (d == 0) break; }
                if (d > 0 && argn < 39) arg[argn++] = s[k];
                k++;
            }
            if (d != 0) return -1;
            arg[argn] = 0;
            j = k + 1;
        }
        ss->kind = SS_PSE;
        if (ci_eq(nm, "first-child", slen(nm)) && slen(nm) == 11) { ss->op = PS_FIRST; return j; }
        if (ci_eq(nm, "last-child", slen(nm)) && slen(nm) == 10) { ss->op = PS_LAST; return j; }
        if (ci_eq(nm, "first-of-type", slen(nm)) && slen(nm) == 13) { ss->op = PS_FTYPE; return j; }
        if (ci_eq(nm, "last-of-type", slen(nm)) && slen(nm) == 12) { ss->op = PS_LTYPE; return j; }
        if (ci_eq(nm, "empty", slen(nm)) && slen(nm) == 5) { ss->op = PS_EMPTY; return j; }
        if (ci_eq(nm, "root", slen(nm)) && slen(nm) == 4) { ss->op = PS_ROOT; return j; }
        if (ci_eq(nm, "nth-child", slen(nm)) && slen(nm) == 9 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NTH; return j; }
        if (ci_eq(nm, "nth-last-child", slen(nm)) && slen(nm) == 14 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLAST; return j; }
        if (ci_eq(nm, "nth-of-type", slen(nm)) && slen(nm) == 11 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NTYPE; return j; }
        if (ci_eq(nm, "nth-last-of-type", slen(nm)) && slen(nm) == 16 && argn >= 0) { if (!ss_parse_nth(arg, argn, &ss->na, &ss->nb)) return -1; ss->op = PS_NLTYPE; return j; }
        if (ci_eq(nm, "not", slen(nm)) && slen(nm) == 3 && argn >= 0) {
            /* argument: exactly one simple selector; compound/complex
               arguments are counted and the rule is skipped */
            ssel_t in; int used = ss_parse_one(arg, argn, 0, &in, comp);
            if (used != argn || in.kind == 0) { sel_notx_n++; return -1; }
            if (in.kind == SS_PSE && in.op == PS_NOT) { sel_notx_n++; return -1; }
            if (comp->nss >= SEL_MAXSS - 1) return -1;
            int slot = comp->nss;
            comp->ss[slot] = in;
            comp->ss[slot].inner = 1;
            comp->nss++;
            ss->op = PS_NOT; ss->sub = (short)(slot + 1);
            return j;
        }
        static const char *DYN[] = {"hover", "active", "focus", "focus-visible", "focus-within", "visited", "link", "target", "checked", "disabled", "enabled", "required", "optional", "read-only", "read-write", "placeholder-shown", "autofill", "default", "indeterminate", "valid", "invalid", "in-range", "out-of-range", "user-valid", "user-invalid", 0};
        for (int k = 0; DYN[k]; k++) if (ci_eq(nm, DYN[k], slen(nm)) && (int)slen(nm) == (int)slen(DYN[k])) return -2;
        return -1;   /* unknown pseudo-class: unsupported here, e.g. :nth-col, :has, :is, :where */
    }
    if (ss_ident_char(c) && !(c >= '0' && c <= '9')) {
        ss->kind = SS_TAG;
        return ss_read_ident(s, n, i, ss->name, true);
    }
    return -1;
}
static int ss_spec(const ssel_t *ss, const scomp_t *comp) {
    if (ss->kind == SS_ID) return 100;
    if (ss->kind == SS_CLS || ss->kind == SS_ATR) return 10;
    if (ss->kind == SS_TAG) return 1;
    if (ss->kind == SS_PSE) {
        if (ss->op == PS_NOT && ss->sub > 0) return ss_spec(&comp->ss[ss->sub - 1], comp);
        return 10;
    }
    return 0;
}
/* parse one complex selector into r (selector part only).
   Returns 1 ok, 0 unsupported/invalid, -1 dynamic (skip + count). */
static int sel_parse_complex(const char *s, int n, crule *r) {
    r->ncp = 0; r->spec = 0;
    int i = 0;
    u8 pending = 0; bool have_pending = false;
    while (i < n) {
        bool ws = false;
        while (i < n && (s[i] == ' ' || s[i] == '\t')) { i++; ws = true; }
        if (i >= n) break;
        if (s[i] == '>' || s[i] == '+' || s[i] == '~') {
            pending = s[i] == '>' ? 2 : s[i] == '+' ? 3 : 4;
            have_pending = true;
            i++;
            continue;
        }
        if (r->ncp > 0 && !have_pending) {
            if (!ws) return 0;   /* two compounds with no combinator */
            pending = 1; have_pending = true;
        }
        if (r->ncp >= SEL_MAXCOMP) return 0;
        scomp_t *c = &r->cp[r->ncp];
        c->nss = 0; c->comb = r->ncp == 0 ? 0 : pending;
        bool any = false;
        while (i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '>' && s[i] != '+' && s[i] != '~') {
            if (c->nss >= SEL_MAXSS) return 0;
            ssel_t *ss = &c->ss[c->nss];
            int ni = ss_parse_one(s, n, i, ss, c);
            if (ni == -2) return -1;
            if (ni < 0) return 0;
            if (ss->kind != 0) {   /* '*' leaves kind 0: fills no slot */
                r->spec += ss_spec(ss, c);
                c->nss++;
            }
            i = ni;
            any = true;
        }
        if (!any) return 0;
        if (c->comb == 1) sel_desc_n++;
        else if (c->comb == 2) sel_child_n++;
        else if (c->comb == 3) sel_adj_n++;
        else if (c->comb == 4) sel_sib_n++;
        for (int k = 0; k < c->nss; k++) {
            if (c->ss[k].kind == SS_ATR) sel_attr_n++;
            if (c->ss[k].kind == SS_PSE) sel_pseudo_n++;
        }
        r->ncp++;
        have_pending = false;
    }
    return r->ncp > 0 ? 1 : 0;
}
/* attribute value of an element context (id/class served from their
   own fields); 0 when the attribute is absent */
static const char *ctx_attr(const sdat_t *c, const char *name) {
    if (ci_eq(name, "id", 2) && !name[2]) return c->id[0] ? c->id : 0;
    if (ci_eq(name, "class", 5) && !name[5]) return c->cls[0] ? c->cls : 0;
    for (int i = 0; i < c->nat; i++)
        if (ci_eq(c->at_name[i], name, slen(name)) && (int)slen(c->at_name[i]) == slen(name)) return c->at_val[i];
    return 0;
}
static bool nth_match(int a, int b, int pos) {
    if (pos < 1) return false;
    if (a == 0) return pos == b;
    int d = pos - b;
    if (d % a != 0) return false;
    return d / a >= 0;
}
static bool ss_match(const ssel_t *ss, const sdat_t *c, const scomp_t *comp);
static bool comp_match(const scomp_t *cp, const sdat_t *c) {
    for (int i = 0; i < cp->nss; i++) {
        if (cp->ss[i].inner) continue;
        if (!ss_match(&cp->ss[i], c, cp)) return false;
    }
    return true;
}
static bool ss_match(const ssel_t *ss, const sdat_t *c, const scomp_t *comp) {
    switch (ss->kind) {
    case SS_TAG: return tag_eq(c->tag, ss->name);
    case SS_CLS: return c->cls[0] && class_has(c->cls, ss->name);
    case SS_ID: return c->id[0] && ci_eq(c->id, ss->name, slen(ss->name)) && (int)slen(c->id) == slen(ss->name);
    case SS_ATR: {
        const char *v = ctx_attr(c, ss->name);
        if (!v) return false;
        if (ss->op == 0) return true;
        int vl = slen(v), ql = slen(ss->val);
        if (ss->op == 1) return vl == ql && ci_eq(v, ss->val, ql);
        if (ss->op == 2) return class_has(v, ss->val);
        if (ss->op == 3) return (vl == ql && ci_eq(v, ss->val, ql)) || (vl > ql && ci_eq(v, ss->val, ql) && v[ql] == '-');
        if (ss->op == 4) return ql <= vl && ci_eq(v, ss->val, ql);
        if (ss->op == 5) return ql <= vl && ci_eq(v + vl - ql, ss->val, ql);
        if (ss->op == 6) {
            if (ql == 0) return false;
            for (int i = 0; i + ql <= vl; i++) if (ci_eq(v + i, ss->val, ql)) return true;
            return false;
        }
        return false;
    }
    case SS_PSE:
        switch (ss->op) {
        case PS_FIRST: return c->cix == 0;
        case PS_LAST: return c->nsib > 0 && c->cix == c->nsib - 1;
        case PS_NTH: return c->cix >= 0 && nth_match(ss->na, ss->nb, c->cix + 1);
        case PS_NLAST: return c->nsib > 0 && nth_match(ss->na, ss->nb, c->nsib - c->cix);
        case PS_FTYPE: return c->tix == 0;
        case PS_LTYPE: return c->ntib > 0 && c->tix == c->ntib - 1;
        case PS_NTYPE: return c->tix >= 0 && nth_match(ss->na, ss->nb, c->tix + 1);
        case PS_NLTYPE: return c->ntib > 0 && nth_match(ss->na, ss->nb, c->ntib - c->tix);
        case PS_EMPTY: return c->empty;
        case PS_ROOT: return tag_eq(c->tag, "html");
        case PS_NOT: return ss->sub > 0 && !ss_match(&comp->ss[ss->sub - 1], c, comp);
        }
        return false;
    }
    return false;
}
/* right-to-left complex match. ch[0..depth-1] is the ancestor chain
   with the element itself last; previous siblings ride in the
   element's own ctx (psib). After a sibling jump the ancestor walk
   continues from the shared parent level, and further sibling
   combinators keep walking the same psib list. */
static bool sel_match_chain(const crule *r, const cctx_t *ch, int depth) {
    if (depth <= 0 || r->ncp <= 0) return false;
    const cctx_t *tgt = &ch[depth - 1];
    int ci = r->ncp - 1;
    if (!comp_match(&r->cp[ci], &tgt->s)) return false;
    int ei = depth - 1, pi = -1;
    while (ci > 0) {
        u8 comb = r->cp[ci].comb;
        ci--;
        if (comb == 1) {
            if (pi >= 0) { ei = depth - 2; pi = -1; } else ei--;
            bool ok = false;
            while (ei >= 0) { if (comp_match(&r->cp[ci], &ch[ei].s)) { ok = true; break; } ei--; }
            if (!ok) return false;
        } else if (comb == 2) {
            if (pi >= 0) { ei = depth - 2; pi = -1; } else ei--;
            if (ei < 0) return false;
            if (!comp_match(&r->cp[ci], &ch[ei].s)) return false;
        } else if (comb == 3) {
            pi = pi < 0 ? 0 : pi + 1;
            if (pi >= tgt->npsib) return false;
            if (!comp_match(&r->cp[ci], &tgt->psib[pi])) return false;
        } else if (comb == 4) {
            pi = pi < 0 ? 0 : pi + 1;
            bool ok = false;
            while (pi < tgt->npsib) { if (comp_match(&r->cp[ci], &tgt->psib[pi])) { ok = true; break; } pi++; }
            if (!ok) return false;
        } else return false;
    }
    return true;
}
/* a rule that is exactly one compound with a single tag selector */
static bool rule_is_tag(const crule *r, const char *name) {
    return r->ncp == 1 && r->cp[0].nss == 1 && r->cp[0].ss[0].kind == SS_TAG && tag_eq(r->cp[0].ss[0].name, name);
}

/* ---------------- o172: @media evaluation ----------------
 * Width basis is media_vw (root content px width of this page).
 * A query list matches when ANY query matches; a query is an
 * optional type (all/screen match; print and friends never do) plus
 * and-joined (feature: value) terms. Unknown features make the query
 * not match and are counted -- never silently enabled. */
static bool media_query(const char *q, int n, bool *saw_type, bool *saw_unk) {
    int i = 0;
    bool negate = false, type_ok = true, have_type = false;
    while (i < n) {
        while (i < n && (q[i] == ' ' || q[i] == '\t')) i++;
        if (i >= n) break;
        if (q[i] == '(') {
            int d = 1, j = i + 1;
            while (j < n && d > 0) { if (q[j] == '(') d++; else if (q[j] == ')') d--; j++; }
            const char *f = q + i + 1; int fl = (j - 1) - (i + 1);
            /* feature name [: value] */
            int colon = -1;
            for (int k = 0; k < fl; k++) if (f[k] == ':') { colon = k; break; }
            char fname[24]; int fo = 0;
            int fend = colon >= 0 ? colon : fl;
            while (fend > 0 && f[fend - 1] == ' ') fend--;
            for (int k = 0; k < fend && fo < 23; k++) { char c = f[k]; if (c >= 'A' && c <= 'Z') c += 32; fname[fo++] = c; }
            fname[fo] = 0;
            int val = -1; bool valok = false;
            if (colon >= 0) {
                const char *vs = f + colon + 1; int vl = fl - colon - 1;
                while (vl > 0 && vs[0] == ' ') { vs++; vl--; }
                int sp;
                if (parse_len(vs, vl, &sp)) {
                    int unit = (sp >> 28) & 7, t = sp & 0x0FFFFFFF;
                    if (unit == 0) { val = t / 10; valok = true; }
                    else if (unit == 2 || unit == 3) { val = t * 16 / 10; valok = true; }   /* em/rem vs the 16px default */
                }
            }
            bool fok;
            if (ci_eq(fname, "min-width", fo) && fo == 9) fok = valok && media_vw >= val;
            else if (ci_eq(fname, "max-width", fo) && fo == 9) fok = valok && media_vw <= val;
            else if (ci_eq(fname, "width", fo) && fo == 5) fok = valok && media_vw == val;
            else { *saw_unk = true; fok = false; }
            if (!fok) return negate;
            i = j;
            continue;
        }
        /* bare word: only/not/and or a media type */
        char w[20]; int wo = 0;
        while (i < n && q[i] != ' ' && q[i] != '\t' && q[i] != '(' && wo < 19) { char c = q[i]; if (c >= 'A' && c <= 'Z') c += 32; w[wo++] = c; i++; }
        w[wo] = 0;
        if (wo == 0) { i++; continue; }
        if (ci_eq(w, "and", wo) && wo == 3) continue;
        if (ci_eq(w, "only", wo) && wo == 4) continue;
        if (ci_eq(w, "not", wo) && wo == 3) { negate = true; continue; }
        have_type = true;
        if (ci_eq(w, "all", wo) && wo == 3) type_ok = true;
        else if (ci_eq(w, "screen", wo) && wo == 6) type_ok = true;
        else { *saw_type = true; type_ok = false; }
    }
    bool m = type_ok && have_type ? type_ok : type_ok;
    (void)m;
    return negate ? !type_ok : type_ok;
}
static int media_eval(const char *q, int n) {
    /* returns 1 = applies, 0 = does not apply (feature false),
       2 = does not apply (media type), 3 = does not apply (unknown feature) */
    bool any_type = false, any_unk = false;
    int i = 0;
    while (i <= n) {
        int qs = i;
        while (i < n && q[i] != ',') i++;
        int ql = i - qs; i++;
        bool st = false, su = false;
        if (media_query(q + qs, ql, &st, &su)) return 1;
        if (st) any_type = true;
        if (su) any_unk = true;
    }
    if (any_unk) return 3;
    if (any_type) return 2;
    return 0;
}
/* skip a balanced { ... } block; i points just past the '{'.
   Returns the index just past the matching '}'. */
static int css_skip_block(const char *css, int n, int i) {
    int d = 1;
    while (i < n && d > 0) {
        if (css[i] == '/' && i + 1 < n && css[i + 1] == '*') { while (i + 1 < n && !(css[i] == '*' && css[i + 1] == '/')) i++; i += 2; continue; }
        if (css[i] == '{') d++;
        else if (css[i] == '}') d--;
        i++;
    }
    return i;
}
static void css_parse_region(const char *css, int n, int depth);
static void css_add_rule(const char *sel, int sl, const char *ds, int dl) {
    cdelta d; delta_init(&d);
    cdelta di; delta_init(&di);
    pd_raw_mode = true;
    parse_decls(ds, dl, &d, &di);
    pd_raw_mode = false;
    int j = 0;
    while (j <= sl) {
        int ts = j;
        while (j < sl && sel[j] != ',') j++;
        int tl = j - ts; j++;
        while (tl > 0 && sel[ts] == ' ') { ts++; tl--; }
        while (tl > 0 && sel[ts + tl - 1] == ' ') tl--;
        if (tl <= 0) continue;
        if (nrules >= MAXRULES) { sel_bad_n++; continue; }
        crule *r = &rules[nrules];
        int pr = sel_parse_complex(sel + ts, tl, r);
        if (pr == -1) { sel_dyn_n++; continue; }
        if (pr == 0) { sel_bad_n++; continue; }
        r->d = d; r->di = di;
        r->ncust = (short)pd_ncust;
        for (int k = 0; k < pd_ncust; k++) {
            scopy(r->cust[k], pd_cust[k], 16);
            scopy(r->custv[k], pd_custv[k], 64);
        }
        scopy(r->raw, pd_raw, 640);
        scopy(r->rawi, pd_rawi, 320);
        nrules++;
    }
}
static void css_import(const char *pre, int n) {
    /* @import url(...) / @import "..." : fetch and parse the sheet in
       place (its rules take this source position). Depth-guarded. */
    char href[256] = "";
    int i = 0;
    while (i < n && pre[i] == ' ') i++;
    if (i + 3 < n && ci_n_eq(pre + i, "url")) {
        i += 3;
        while (i < n && (pre[i] == ' ' || pre[i] == '(')) i++;
    }
    if (i < n && (pre[i] == '"' || pre[i] == '\'')) {
        char q = pre[i]; i++;
        int o = 0;
        while (i < n && pre[i] != q && o < 254) href[o++] = pre[i++];
        href[o] = 0;
    } else {
        int o = 0;
        while (i < n && pre[i] != ' ' && pre[i] != ')' && pre[i] != ';' && o < 254) href[o++] = pre[i++];
        href[o] = 0;
    }
    if (!href[0]) { imp_miss_n++; return; }
    char full[512]; resolve_url(cur_url, href, full, 512);
    u32 got = fetch_binary(full, imgfetch, CSS_POOL);
    if (!got) { imp_miss_n++; return; }
    imp_n++;
    serial_text("[CSS] import "); serial_text(full); serial_text("\r\n");
    css_parse_region((const char *)imgfetch, (int)got, 3);
}
static void css_parse_region(const char *css, int n, int depth) {
    int i = 0;
    while (i < n) {
        while (i < n && (css[i] == ' ' || css[i] == '\n' || css[i] == '\r' || css[i] == '\t')) i++;
        if (i + 1 < n && css[i] == '/' && css[i + 1] == '*') { while (i + 1 < n && !(css[i] == '*' && css[i + 1] == '/')) i++; i += 2; continue; }
        if (i >= n) break;
        if (css[i] == '@') {
            int as = i + 1, j = as;
            while (j < n && ss_ident_char(css[j])) j++;
            char anm[20]; int ao = 0;
            for (int k = as; k < j && ao < 19; k++) { char c = css[k]; if (c >= 'A' && c <= 'Z') c += 32; anm[ao++] = c; }
            anm[ao] = 0;
            int ps = j;
            while (j < n && css[j] != '{' && css[j] != ';') j++;
            if (j >= n) break;
            if (css[j] == ';') {
                if (ci_eq(anm, "import", ao) && ao == 6 && depth < 3) css_import(css + ps, j - ps);
                i = j + 1;
                continue;
            }
            int bs = j + 1;
            int be = css_skip_block(css, n, bs);
            if (ci_eq(anm, "media", ao) && ao == 5) {
                int mv = media_eval(css + ps, j - ps);
                if (mv == 1) { media_on_n++; if (depth < 4) css_parse_region(css + bs, be - 1 - bs, depth + 1); }
                else if (mv == 2) media_type_n++;
                else if (mv == 3) media_unk_n++;
                else media_off_n++;
            }
            /* every other block at-rule (@font-face, @keyframes,
               @supports, ...) is skipped whole, by design */
            i = be;
            continue;
        }
        int ss0 = i;
        while (i < n && css[i] != '{' && css[i] != '}') i++;
        if (i >= n || css[i] != '{') { i++; continue; }
        int sl = i - ss0; i++;
        int ds = i;
        while (i < n && css[i] != '}') i++;
        int dl = i - ds;
        if (i < n) i++;
        css_add_rule(css + ss0, sl, css + ds, dl);
    }
}
"""

S = rep(S, "static void css_parse_block(const char *css, int n) {",
        SELPARSE + "static void css_parse_block(const char *css, int n) {",
        tag="selparse-insert")

# ---------- replace css_parse_block body with the region driver ----------
import re
start = S.index("static void css_parse_block(const char *css, int n) {")
end_marker = "static bool class_has(const char *cls, const char *name) {"
end = S.index(end_marker)
old_body = S[start:end]
assert "at-rules: skipped in v1" in old_body, "old css_parse_block body not as expected"
NEWBODY = """static void css_parse_block(const char *css, int n) {
    css_parse_region(css, n, 0);
    /* one global cascade sequence: (specificity, source order) */
    for (int i = 0; i < nrules; i++) rule_order[i] = i;
    for (int i = 1; i < nrules; i++) {
        int v = rule_order[i], vs = rules[v].spec, j = i - 1;
        while (j >= 0 && rules[rule_order[j]].spec > vs) { rule_order[j + 1] = rule_order[j]; j--; }
        rule_order[j + 1] = v;
    }
}
"""
S = S[:start] + NEWBODY + S[end:]

save(PATH, S)
print("S4a OK (selector engine + parse block)")
