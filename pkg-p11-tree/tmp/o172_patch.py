#!/usr/bin/env python3
# o172 patch applier: each step asserts its anchor, replaces, writes.
import sys

PATH = "src/browser.c"
JSPATH = "src/jsdom.c"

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

# ---------------- S1: capacity ----------------
S = rep(S, "#define MAXEL 96\n", "#define MAXEL 1024   /* o172: 96 -> 1024 (o167 3.o172) */\n", tag="MAXEL")
S = rep(S, "#define MAXPATCH 48\n", "#define MAXPATCH 256   /* o172: 48 -> 256 */\n", tag="MAXPATCH")

# elrec_t: o172 selector-context fields
S = rep(S, """    short box;                 /* o168: box tree index, -1 = none */
    short link;                /* o170: links[] index for <a> elements, -1 = none */
} elrec_t;""",
"""    short box;                 /* o168: box tree index, -1 = none */
    short link;                /* o170: links[] index for <a> elements, -1 = none */
    /* o172: selector context -- generic attributes beyond id/class
       (those two live in their own fields and are served from there)
       plus the element's sibling position for structural pseudos */
    char at_name[6][20];
    char at_val[6][48];
    short nat;
    short cix, tix;            /* 0-based index among siblings / among same-tag siblings; -1 = unknown */
} elrec_t;""", tag="elrec")

# o172 counters, next to the o171 position counters
S = rep(S, "static int pos_rel_n, pos_abs_n, pos_fix_n, pos_stky_n, pos_clip_n;\n",
"""static int pos_rel_n, pos_abs_n, pos_fix_n, pos_stky_n, pos_clip_n;
/* o172: selector / var() / @media / @import accounting, printed as
   [SEL] with the layout dump whenever anything is nonzero */
static int sel_desc_n, sel_child_n, sel_adj_n, sel_sib_n, sel_attr_n, sel_pseudo_n;
static int sel_dyn_n, sel_notx_n, sel_bad_n, el_over_n;
static int var_used_n, var_fb_n, var_bad_n, var_cyc_n;
static int media_on_n, media_off_n, media_type_n, media_unk_n;
static int imp_n, imp_miss_n;""", tag="counters")

# ---------------- S2: selector types + crule ----------------
S = rep(S, """typedef struct { char sel[44]; char sel2[44]; u8 kind; short spec; cdelta d; cdelta di; } crule;
/* kind: 0 tag, 1 class, 2 id, 3 tag.cls compound (o168). spec: specificity
   (tag 1, class 10, compound 11, id 100). d = normal declarations,
   di = !important declarations (o168 real cascade). */""",
"""/* o172: selectors are parsed once into compounds joined by
   combinators. A compound is a list of simple selectors (tag / class
   / id / attribute / structural pseudo-class); a complex selector is
   up to SEL_MAXCOMP compounds, matched right-to-left against the
   element's parse-time context chain (ancestors + previous siblings).
   Specificity: id 100 + class/attribute/pseudo-class 10 + tag 1,
   summed over the whole complex selector (:not() contributes its
   argument's specificity); the cascade walks rules in one global
   (specificity, source-order) sequence (rule_order). */
#define SEL_MAXSS 6
#define SEL_MAXCOMP 4
#define SEL_MAXVAR 16
#define SEL_STR 40
#define SEL_PSIB 3
#define SS_TAG 1
#define SS_CLS 2
#define SS_ID  3
#define SS_ATR 4
#define SS_PSE 5
/* structural pseudo codes (dynamic pseudos never reach storage) */
#define PS_FIRST 1   /* :first-child */
#define PS_LAST  2   /* :last-child */
#define PS_NTH   3   /* :nth-child(an+b) */
#define PS_FTYPE 4   /* :first-of-type */
#define PS_LTYPE 5   /* :last-of-type */
#define PS_NTYPE 6   /* :nth-of-type(an+b) */
#define PS_EMPTY 7   /* :empty */
#define PS_ROOT  8   /* :root */
#define PS_NOT   9   /* :not(simple) */
#define PS_NLAST 10  /* :nth-last-child(an+b) */
#define PS_NLTYPE 11 /* :nth-last-of-type(an+b) */
typedef struct {
    u8 kind;             /* SS_* */
    u8 op;               /* SS_ATR: 0 exists 1 = 2 ~= 3 |= 4 ^= 5 $= 6 *= ; SS_PSE: PS_* code */
    u8 inner;            /* 1 = this entry is the argument of a :not() (via sub), not a standalone condition */
    char name[SEL_STR];  /* tag (lowercased) / class / id / attribute name (lowercased) */
    char val[SEL_STR];   /* attribute value */
    short na, nb;        /* an+b coefficients for nth pseudos */
    short sub;           /* PS_NOT: index+1 of the inner simple selector in the same compound */
} ssel_t;
typedef struct {
    ssel_t ss[SEL_MAXSS];
    short nss;
    u8 comb;             /* combinator to the compound on the LEFT: 0 first, 1 descendant, 2 child, 3 adjacent, 4 general sibling */
} scomp_t;
/* matchable element data: one element, or one previous sibling */
typedef struct {
    char tag[14]; char cls[96]; char id[48];
    char at_name[6][20]; char at_val[6][48]; short nat;
    short cix, tix;      /* 0-based sibling / same-tag index, -1 = unknown */
    short nsib, ntib;    /* sibling / same-tag totals, -1 = not final yet */
    bool empty;          /* no element children and no non-whitespace text (parser's streaming view) */
} sdat_t;
typedef struct {
    sdat_t s;                  /* the element itself */
    sdat_t psib[SEL_PSIB];     /* previous siblings, nearest first */
    short npsib;
    char cust[SEL_MAXVAR][16];   /* custom properties from matching rules (cascade order, later wins) */
    char custv[SEL_MAXVAR][64];
    short ncust;
    char icust[SEL_MAXVAR][16];  /* custom properties from the inline style */
    char icustv[SEL_MAXVAR][64];
    short nicust;
} cctx_t;
typedef struct {
    scomp_t cp[SEL_MAXCOMP];
    short ncp;
    int spec;                  /* specificity, summed over all compounds */
    char cust[SEL_MAXVAR][16];   /* custom property names this rule declares */
    char custv[SEL_MAXVAR][64];  /* raw values (var() expands at use, in the using element's context) */
    short ncust;
    char raw[640];               /* declarations whose values contain var(): normal layer, re-parsed per element */
    char rawi[320];              /* same, !important layer */
    cdelta d; cdelta di;         /* typed declarations (o168 cascade) */
} crule;
static int rule_order[MAXRULES];   /* rule indices in (specificity, source) order */
static cctx_t ctxstk[40];          /* parse-time element context chain, mirrors sstack 1:1 */
static int ctxdepth;
static cctx_t *g_vchain;           /* var() environment of the style_for in progress */
static int g_vdepth;
static int media_vw;               /* @media width basis: root content px width of this page */""", tag="crule")

save(PATH, S)

J = load(JSPATH)
J = rep(J, "#define MAXELC 96\n", "#define MAXELC 1024   /* o172: sync with browser.c MAXEL */\n", tag="MAXELC")
save(JSPATH, J)
print("S1+S2 OK")
