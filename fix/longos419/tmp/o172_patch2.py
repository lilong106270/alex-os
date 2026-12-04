#!/usr/bin/env python3
# o172 patch part 2: var()/raw-decl machinery + parse_decls hooks +
# selector parser/matcher + css_parse_block rewrite + cascade/style_for.
import sys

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

# ---------------- S3a: pd globals + var machinery (before parse_decls) ----------------
HELPERS = r"""
/* ---------------- o172: var() + deferred declarations ----------------
 * Declarations whose value contains var() cannot be typed at
 * stylesheet parse time (their meaning depends on the element), so
 * parse_decls diverts them into pd_raw / pd_rawi text buffers while
 * css_parse_block runs (pd_raw_mode); the rule stores the text and
 * the cascade re-parses it per element with pd_expand set, which
 * substitutes var() against the element's custom-property
 * environment (g_vchain). Custom properties themselves are collected
 * into pd_cust as raw text and resolved at use time. */
static char pd_cust[SEL_MAXVAR][16];
static char pd_custv[SEL_MAXVAR][64];
static int pd_ncust;
static bool pd_raw_mode;
static char pd_raw[640];  static int pd_rawn;
static char pd_rawi[320]; static int pd_rawin;
static bool pd_expand;

static void pd_put(char *buf, int *pn, int cap, const char *s, int n) {
    for (int i = 0; i < n && *pn < cap - 1; i++) buf[(*pn)++] = s[i];
    buf[*pn] = 0;
}
static bool txt_has_var(const char *v, int n) {
    for (int i = 0; i + 3 < n; i++)
        if ((v[i] == 'v' || v[i] == 'V') && (v[i + 1] == 'a' || v[i + 1] == 'A') &&
            (v[i + 2] == 'r' || v[i + 2] == 'R') && v[i + 3] == '(') return true;
    return false;
}
/* find a custom property by name in one ctx store; returns index or -1 */
static int cust_find(char names[][16], int n, const char *name, int nl) {
    for (int i = 0; i < n; i++)
        if ((int)slen(names[i]) == nl && ci_eq(names[i], name, nl)) return i;
    return -1;
}
static void cust_set(char names[][16], char vals[][64], short *np, const char *name, int nl, const char *val, int vl) {
    if (nl > 15) nl = 15;
    if (vl > 63) vl = 63;
    int i = cust_find(names, *np, name, nl);
    if (i < 0) {
        if (*np >= SEL_MAXVAR) return;
        i = (*np)++;
    }
    for (int k = 0; k < nl; k++) names[i][k] = name[k];
    names[i][nl] = 0;
    for (int k = 0; k < vl; k++) vals[i][k] = val[k];
    vals[i][vl] = 0;
}
/* harvest "--name: value" pairs from a declaration text (inline
   styles) into a ctx store. Values keep any var() for use-time
   expansion. */
static void cust_scan(const char *s, int n, char names[][16], char vals[][64], short *np) {
    int i = 0;
    while (i + 1 < n) {
        if (s[i] == '-' && s[i + 1] == '-') {
            int ps = i; i += 2;
            while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') ||
                             (s[i] >= '0' && s[i] <= '9') || s[i] == '-' || s[i] == '_')) i++;
            int nl = i - ps;
            int j = i;
            while (j < n && s[j] == ' ') j++;
            if (j < n && s[j] == ':' && nl >= 3) {
                j++;
                while (j < n && s[j] == ' ') j++;
                int vs = j;
                while (j < n && s[j] != ';') j++;
                int vl = j - vs;
                while (vl > 0 && s[vs + vl - 1] == ' ') vl--;
                cust_set(names, vals, np, s + ps, nl, s + vs, vl);
                i = j;
                continue;
            }
            continue;
        }
        i++;
    }
}
/* resolve one custom property for the element at chain depth-1:
   nearest definition wins (inline store before rule store per level) */
static const char *var_lookup(const char *name, int nl) {
    if (!g_vchain) return 0;
    for (int j = g_vdepth - 1; j >= 0; j--) {
        cctx_t *c = &g_vchain[j];
        int i = cust_find(c->icust, c->nicust, name, nl);
        if (i >= 0) return c->icustv[i];
        i = cust_find(c->cust, c->ncust, name, nl);
        if (i >= 0) return c->custv[i];
    }
    return 0;
}
static bool var_expand_rec(const char *v, int n, char *out, int cap, char stack[][16], int depth);
/* expand the var() starting at v[0..] (v points at the 'v'); writes
   the replacement into out, returns chars consumed from v or -1 */
static int var_one(const char *v, int n, char *out, int cap, char stack[][16], int depth) {
    /* v[0..3] == "var(" ; find the matching close paren */
    int i = 4, d = 1;
    while (i < n && d > 0) {
        if (v[i] == '(') d++;
        else if (v[i] == ')') d--;
        i++;
    }
    if (d != 0) return -1;
    int inner = i - 5;             /* length between "var(" and ")" */
    const char *in = v + 4;
    /* first top-level comma splits name / fallback */
    int comma = -1; d = 0;
    for (int k = 0; k < inner; k++) {
        if (in[k] == '(') d++;
        else if (in[k] == ')') d--;
        else if (in[k] == ',' && d == 0) { comma = k; break; }
    }
    int nl = comma >= 0 ? comma : inner;
    while (nl > 0 && in[nl - 1] == ' ') nl--;
    int ns = 0;
    while (ns < nl && in[ns] == ' ') ns++;
    if (nl - ns < 3 || in[ns] != '-' || in[ns + 1] != '-') return -1;
    /* cycle guard: the same name already expanding above us */
    for (int k = 0; k < depth; k++)
        if ((int)slen(stack[k]) == nl - ns && ci_eq(stack[k], in + ns, nl - ns)) { var_cyc_n++; return -1; }
    const char *val = var_lookup(in + ns, nl - ns);
    if (val) {
        if (depth >= 8) { var_cyc_n++; return -1; }
        int cl = nl - ns < 15 ? nl - ns : 15;
        for (int k = 0; k < cl; k++) stack[depth][k] = in[ns + k];
        stack[depth][cl] = 0;
        if (!var_expand_rec(val, slen(val), out, cap, stack, depth + 1)) return -1;
        var_used_n++;
        return i;
    }
    if (comma >= 0) {   /* fallback, itself expandable */
        const char *fb = in + comma + 1;
        int fl = inner - comma - 1;
        while (fl > 0 && fb[0] == ' ') { fb++; fl--; }
        while (fl > 0 && fb[fl - 1] == ' ') fl--;
        if (!var_expand_rec(fb, fl, out, cap, stack, depth)) return -1;
        var_fb_n++;
        return i;
    }
    return -1;   /* undefined and no fallback: declaration is invalid */
}
static bool var_expand_rec(const char *v, int n, char *out, int cap, char stack[][16], int depth) {
    int o = 0;
    for (int i = 0; i < n;) {
        if (i + 3 < n && (v[i] == 'v' || v[i] == 'V') && (v[i + 1] == 'a' || v[i + 1] == 'A') &&
            (v[i + 2] == 'r' || v[i + 2] == 'R') && v[i + 3] == '(') {
            char tmp[512];
            int used = var_one(v + i, n - i, tmp, 512, stack, depth);
            if (used < 0) return false;
            int tl = slen(tmp);
            if (o + tl >= cap) return false;
            for (int k = 0; k < tl; k++) out[o++] = tmp[k];
            i += used;
        } else {
            if (o >= cap - 1) return false;
            out[o++] = v[i++];
        }
    }
    out[o] = 0;
    return true;
}
static bool var_expand(const char *v, int n, char *out, int cap) {
    char stack[8][16];
    return var_expand_rec(v, n, out, cap, stack, 0);
}
"""

S = rep(S, "static bool parse_off_len(const char *V, int vlen, int *spec);   /* o171: defined with the box machinery */\n",
        "static bool parse_off_len(const char *V, int vlen, int *spec);   /* o171: defined with the box machinery */\n" + HELPERS,
        tag="helpers")

# ---------------- S3b: parse_decls hooks ----------------
# entry: reset pd collectors in raw mode
S = rep(S, """static void parse_decls(const char *s, int n, cdelta *d, cdelta *dimp) {
    int i = 0;""",
"""static void parse_decls(const char *s, int n, cdelta *d, cdelta *dimp) {
    if (pd_raw_mode) { pd_ncust = 0; pd_rawn = 0; pd_rawin = 0; pd_raw[0] = 0; pd_rawi[0] = 0; }
    int i = 0;""", tag="pd-entry")

# value handling: custom properties + var() diversion/expansion.
# Anchor: the !important handling block ends with choosing T; hook right after.
S = rep(S, """        const char *P = s + ps, *V = s + vs;
        cdelta *T = d;
        if (vlen >= 10 && ci_eq(V + vlen - 10, "!important", 10)) {
            T = dimp; vlen -= 10;
            while (vlen > 0 && V[vlen - 1] == ' ') vlen--;
        }
""",
"""        const char *P = s + ps, *V = s + vs;
        cdelta *T = d;
        if (vlen >= 10 && ci_eq(V + vlen - 10, "!important", 10)) {
            T = dimp; vlen -= 10;
            while (vlen > 0 && V[vlen - 1] == ' ') vlen--;
        }
        /* o172: custom property definition: keep name (case-sensitive)
           and raw value for use-time expansion */
        if (plen >= 3 && P[0] == '-' && P[1] == '-') {
            if (pd_ncust < SEL_MAXVAR) {
                int nl2 = plen < 15 ? plen : 15;
                for (int k = 0; k < nl2; k++) pd_cust[pd_ncust][k] = P[k];
                pd_cust[pd_ncust][nl2] = 0;
                int vl2 = vlen < 63 ? vlen : 63;
                for (int k = 0; k < vl2; k++) pd_custv[pd_ncust][k] = V[k];
                pd_custv[pd_ncust][vl2] = 0;
                pd_ncust++;
            }
            continue;
        }
        /* o172: var() in a value: divert to the rule's raw store at
           stylesheet parse time; expand against the element when the
           cascade re-parses with pd_expand; without an environment
           the declaration is invalid (counted, never faked) */
        if (txt_has_var(V, vlen)) {
            if (pd_raw_mode) {
                if (T == dimp) { pd_put(pd_rawi, &pd_rawin, 320, P, plen); pd_put(pd_rawi, &pd_rawin, 320, ":", 1); pd_put(pd_rawi, &pd_rawin, 320, V, vlen); pd_put(pd_rawi, &pd_rawin, 320, ";", 1); }
                else { pd_put(pd_raw, &pd_rawn, 640, P, plen); pd_put(pd_raw, &pd_rawn, 640, ":", 1); pd_put(pd_raw, &pd_rawn, 640, V, vlen); pd_put(pd_raw, &pd_rawn, 640, ";", 1); }
                continue;
            }
            if (pd_expand) {
                static char expbuf[512];
                if (!var_expand(V, vlen, expbuf, 512)) { var_bad_n++; continue; }
                V = expbuf; vlen = slen(expbuf);
            } else { var_bad_n++; continue; }
        }
""", tag="pd-var")

save(PATH, S)
print("S3 OK")
