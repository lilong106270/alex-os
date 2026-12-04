#!/usr/bin/env python3
# o172 patch part 7: declaration ordering -- early counters, forward
# declarations for tag_eq/box_bw, class_has moved before the engine.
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

# 1. early counter block, before parse_color
S = rep(S, """static u32 parse_color(const char *s, int n) {""",
"""/* o172: selector / var() / @media / @import accounting, declared
   early because the CSS machine below parse_color uses them; the
   layout epilogue prints them as one [SEL] line */
static int sel_desc_n, sel_child_n, sel_adj_n, sel_sib_n, sel_attr_n, sel_pseudo_n;
static int sel_dyn_n, sel_notx_n, sel_bad_n, el_over_n;
static int var_used_n, var_fb_n, var_bad_n, var_cyc_n;
static int media_on_n, media_off_n, media_type_n, media_unk_n;
static int imp_n, imp_miss_n;
static bool tag_eq(const char *t, const char *name);
static int box_bw(const cdelta *st);
static u32 parse_color(const char *s, int n) {""", tag="early-counters")

# 2. remove the late duplicate declarations
S = rep(S, """/* o172: selector / var() / @media / @import accounting, printed as
   [SEL] with the layout dump whenever anything is nonzero */
static int sel_desc_n, sel_child_n, sel_adj_n, sel_sib_n, sel_attr_n, sel_pseudo_n;
static int sel_dyn_n, sel_notx_n, sel_bad_n, el_over_n;
static int var_used_n, var_fb_n, var_bad_n, var_cyc_n;
static int media_on_n, media_off_n, media_type_n, media_unk_n;
static int imp_n, imp_miss_n;static int pos_cur_sx, pos_cur_sy;""",
"""static int pos_cur_sx, pos_cur_sy;""", tag="late-counters")

# 3. class_has: duplicate definition at old location removed
S = rep(S, """static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);""",
"""static bool class_has_fwd_note_never_called__(void);
#if 0
static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);""", tag="class-has-remove")
# close the #if 0 block right after the function's closing brace:
# the next thing in the file is the o172 cascade comment block
S = rep(S, """    return false;
}
/* o172: one cascade layer over the global (specificity, source)""",
"""    return false;
}
#endif
/* o172: one cascade layer over the global (specificity, source)""", tag="class-has-close")

# 4. insert the real class_has right before the selector parsing block
S = rep(S, """/* ---------------- o172: selector parsing + matching ---------------- */""",
"""static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);
    while (i < n) {
        while (i < n && (cls[i] == ' ' || cls[i] == '\\t')) i++;
        int s = i;
        while (i < n && cls[i] != ' ' && cls[i] != '\\t') i++;
        if (i - s == nl) {
            bool eq = true;
            for (int k = 0; k < nl; k++) if (cls[s + k] != name[k]) { eq = false; break; }
            if (eq) return true;
        }
    }
    return false;
}
/* ---------------- o172: selector parsing + matching ---------------- */""", tag="class-has-insert")

# 5. drop dead tail in media_query
S = rep(S, """    bool m = type_ok && have_type ? type_ok : type_ok;
    (void)m;
    return negate ? !type_ok : type_ok;""",
"""    return negate ? !type_ok : type_ok;""", tag="media-tail")

save(PATH, S)
print("S7 OK")
