#ifndef BROWSER_REND_H
#define BROWSER_REND_H

/* Shared browser types + cross-file decls (sandbox step 3 carve).
   browser.c and browser_rend.c both include this. */

#include "types.h"
#include "img.h"  /* bimg_t */

/* ---- shared macros (moved from browser.c) ---- */
#define PANEL_C   0x001f2d3du
#define FG        0x00d8e2eau
#define LINKC     0x0040d8f0u
#define TITLEFG   0x00ffffffu
#define BAR_BG    0x001b2634u
#define PAGE_CAP  2097152u /* o157b: 2 MiB -- a 616 KiB page was cut to 524287 B by the old 512 KiB cap */
#define LINEBYTES 208
#define MAXL      8192 /* o157b: layout lines -- a 616 KiB page needs ~6160 lines at ~100 cols */
#define MAXSEG    4096   /* o168: raised with the CSS/box work */
#define MAXLINK   512    /* o168: raised with the CSS/box work */
#define MAXIMG    10
#define MAXFORM 8
#define MAXFIELD 16
#define HIST_MAX 64
#define HISTPERSIST_MAGIC 0x48535431u  /* "HST1" */
#define BKM_MAX 64
#define BKMPERSIST_MAGIC 0x424b4d31u  /* "BKM1" */
#define TAB_MAX 8
#define TABPERSIST_MAGIC 0x54414231u  /* "TAB1" */
#define CSS_POOL 524288  /* o168: 64KiB -> 512KiB (framework stylesheets) */
#define MAXRULES 1024   /* o168: 128 -> 1024 */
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
#define MAXEL 1024   /* o172: 96 -> 1024 (o167 3.o172) */
#define MAXPATCH 256   /* o172: 48 -> 256 */
#define MAXSCRIPTS 12
#define LU_PX 0
#define LU_PC 1
#define LU_EM 2
#define LU_REM 3
#define LU_VW 4
#define LU_VH 5
#define LU_PT 6
#define LU_NUM 7
#define FS_DEFAULT 16
#define LU_FR 8
#define MAXBOX 1024
#define POSQ_MAX 16
#define POSSNAP_CAP 3072
#define MAXGITEM 32
#define MAXGCOL 16
#define MAXGROW 32
#define GD_DEPTH 4
#define VID_MAX 2
#define AUD_MAX 2
#define AUD_WAV_CAP (1024u * 1024u)
#define AUD_PCM_CAP (1024u * 1024u)
#define AUD_EVQ_N 8
#define MAXTCOL 32
#define MAXTSPAN 32
#define TBL_DEPTH 4
#define MAXFITEM 24
#define FX_DEPTH 4
#define OFF_NEG (1 << 27)
#define DL_MAX 32
#define DL_ST_IN_PROGRESS 0
#define DL_ST_DONE 1
#define DL_ST_FAILED 2
#define DL_ST_CANCELLED 3
#define DLPERSIST_MAGIC 0x444c4431u  /* "DLD1" */
#define FIND_HL 0x00E8D800u      /* o201: find-hit line highlight */
#define FIND_MAX_MATCH 256       /* stored matches; total may exceed */
#define DIMC 0x009fb6c2u

typedef struct { short line; short c0, c1; short link; u32 color; u8 bold; u8 fam; u8 ital; u8 web; u8 wfl; } seg_t;   /* o179: web/wfl ride the seg */

typedef struct { char url[256]; short line; short c0, c1; short form; short ffield; short dl; char dlname[96]; } link_t; /* o153: form>=0 => submit button for forms[form]; o186: ffield>=0 => file-field link (form = its form); o187: dl>=0 => <a download> link, dlname = suggested name ("" = URL fallback) */

typedef struct { char name[32]; char value[64]; u8 kind; /* o186: 0 text, 1 file */ char path[256]; /* o186: file field path (typed, never in value) */ } field_t;

typedef struct { char action[256]; int method; /* 0 GET, 1 POST */ int enctype; /* o186: 0 urlencoded, 1 multipart */ field_t fields[MAXFIELD]; int nfields; } form_t;

typedef struct { img_t im; int dw, dh; } bimg_t;

typedef struct { char url[256]; char title[64]; u32 ts; } hist_rec_t;

typedef struct { char url[2048]; char title[128]; hist_rec_t hist[HIST_MAX]; int hpos, hcount; int scroll; bool used; } tab_t;

typedef struct {
    u32 fg, bg;        /* 0xFFFFFFFF = unset */
    short bold;        /* -1 unset, 0/1 */
    short scale;       /* 0 unset, 1/2 */
    short align;       /* -1 unset, 0 left 1 center 2 right */
    short hide;        /* -1 unset, 0 show, 1 none (derived from disp, o168) */
    short mart, marb;  /* o168: margin-top/bottom in px, -1 unset */
    short marl, marr;  /* o168: margin-left/right in px, -1 unset */
    short padt, padr, padb, padl; /* o168: padding in px, -1 unset (padl was columns) */
    short bw;          /* o168: border width px (all sides), -1 unset */
    short bstyle;      /* o168: border style: -1 unset, 0 none, 1 solid (dashed/dotted drawn solid) */
    u32 bc;            /* o168: border color, 0xFFFFFFFF unset */
    short lh;          /* o168: line-height px, -1 unset */
    int width, height; /* o168: px-resolved cache, filled by style_resolve (o169); -1 = auto */
    /* o173: grid track specs (packed len_spec array) live in the
       cdelta and travel with the cascade's struct copies;
       gd_container_begin takes the container's computed style by
       value (G->cst = *st). (The o173 fr-track failure was first
       blamed on this copy; the real cause was gd_finalize's
       spec >= 0 guard discarding negative-packed LU_FR specs.) */
    /* o169: length specs. A spec packs (unit << 28) | value-in-tenths,
       -1 = unset. Units: 0 px, 1 %, 2 em, 3 rem, 4 vw, 5 vh, 6 pt.
       Value is the CSS number x10, so 12.5em and 33.3% survive. */
    int w_l, h_l;      /* width / height specs */
    int minw, maxw, minh, maxh; /* min/max width/height specs */
    int mart_l, marr_l, marb_l, marl_l; /* margin side specs (auto = flag) */
    int padt_l, padr_l, padb_l, padl_l; /* padding side specs */
    short mlauto, mrauto; /* o169: margin-left/right: auto (-1 unset) */
    int fs_l;          /* o169: font-size spec (resolved vs parent fs) */
    int lh_l;          /* o169: line-height spec: units as above + 7 = unitless x fs */
    int fspx;          /* o169: computed font-size in px (post-cascade) */
    short disp;        /* display: -1 unset, 0 block 1 inline 2 inline-block 3 flex 4 grid 5 none 6 other 7 table 8 table-row 9 table-cell (o169) */
    /* o170: flex properties. Factors are x100 fixed point. */
    short fdir;        /* flex-direction: -1 unset, 0 row, 1 row-reverse, 2 column, 3 column-reverse */
    short fwrap;       /* flex-wrap: -1 unset, 0 nowrap, 1 wrap */
    short fjust;       /* justify-content: -1 unset, 0 start, 1 center, 2 end, 3 space-between, 4 space-around, 5 space-evenly */
    short falign;      /* align-items: -1 unset, 0 stretch, 1 flex-start, 2 center, 3 flex-end, 4 baseline */
    short fself;       /* align-self: same encoding, -1 = auto (use container's align-items) */
    int fgrow, fshrink; /* flex-grow / flex-shrink x100, -1 unset */
    int fbasis;        /* flex-basis length spec, -1 = auto */
    int gapr_l, gapc_l; /* row-gap / column-gap length specs */
    /* o171: positioning / stacking / overflow */
    short pos;         /* position: -1 unset, 0 static 1 relative 2 absolute 3 fixed 4 sticky */
    int off_t, off_r, off_b, off_l; /* inset specs: -1 unset, -2 auto; value may pack negative tenths (see parse_off_len) */
    int zidx;          /* z-index value, valid only when zset */
    bool zset;         /* z-index explicitly set (else auto) */
    short ovf;         /* overflow: -1 unset, 0 visible 1 hidden 2 scroll 3 auto */
    /* o173: grid template + explicit placement. Track specs pack
       like length specs; unit 8 (LU_FR) = fr, tenths = weight x10,
       read only by the grid machinery (never fed to len_resolve).
       Placement: gcol_s/grow_s = start line (>=1) or -1 auto;
       gcol_e/grow_e = end line (>=1), -1 auto, <= -2 = span N
       encoded as -N. */
    int gtc[12]; short ngtc;
    int gtr[8]; short ngtr;
    int gcol_s, gcol_e, grow_s, grow_e;
    short jitems;      /* justify-items: -1 unset, 0 stretch, 1 start, 2 center, 3 end */
    short flt;         /* float: -1 unset, 0 none, 1 left, 2 right */
    short clr;         /* clear: -1 unset, 0 none, 1 left, 2 right, 3 both */
    /* o173: text items */
    short wsp;         /* white-space: -1 unset, 0 normal, 1 nowrap, 2 pre, 3 pre-wrap, 4 pre-line */
    short tov;         /* text-overflow: -1 unset, 0 clip, 1 ellipsis */
    short wbrk;        /* word-break/overflow-wrap: -1 unset, 0 normal, 1 break-all, 2 break-word */
    short valign;      /* vertical-align: -1 unset, 0 baseline, 1 top, 2 middle, 3 bottom, 4 sub, 5 super */
    int tind_l;        /* text-indent spec */
    int lsp_l;         /* letter-spacing spec (-2 = normal) */
    short lspx;        /* letter-spacing resolved to px at style_resolve */
    short fam;         /* o175/o178: font-family code: 0 unset, 1 serif, 2 sans-serif, 3 monospace, 4 cursive, 5 fantasy, 6 other-named */
    short style;       /* o178: font style: 0 unset, 1 normal,
                          2 italic, 3 oblique */
    short weight;      /* o178: font weight 100..900; 0 = unset */
    /* o179: named web font. famname = first named token of the
       font-family list ("" = none); famname_set = font-family was
       declared at all (even all-generic, so a later "serif"-only
       rule clears an earlier rule's name); webface = resolved
       web-font face id (TTF_FACE_WEB_BASE.., 0 = none); webfl bit0
       = weight-exact match, bit1 = style-exact match (the renderer
       suppresses synthetic bold/italic only on an exact match). */
    char famname[48];
    bool famname_set;
    short webface;
    short webfl;
    /* o173: ::first-letter / ::first-line paint subset (fg/bold/
       scale only), filled by the cascade from pseudo-element rules */
    u32 pfl_fg, pfn_fg;
    short pfl_bold, pfl_scale, pfn_bold, pfn_scale;
    bool has_pfl, has_pfn;
} cdelta;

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
    short pel;                 /* o173: 0 none, 1 ::first-letter, 2 ::first-line (selector tail) */
    cdelta d; cdelta di;         /* typed declarations (o168 cascade) */
} crule;

typedef struct {
    char id[48]; char tag[14]; char cls[96]; char onclick[192];
    short line0, line1;
    char text[224];
    cdelta st;                 /* computed style at registration */
    short box;                 /* o168: box tree index, -1 = none */
    short link;                /* o170: links[] index for <a> elements, -1 = none */
    /* o172: selector context -- generic attributes beyond id/class
       (those two live in their own fields and are served from there)
       plus the element's sibling position for structural pseudos */
    char at_name[6][20];
    char at_val[6][48];
    short nat;
    short cix, tix;            /* 0-based index among siblings / among same-tag siblings; -1 = unknown */
} elrec_t;

typedef struct {
    char id[48];               /* empty + gen/idx set = id-less element */
    int gen, idx;
    bool has_text, is_html;
    char text[1024];
    cdelta st; bool has_st;
    bool used;
} elpatch_t;

typedef struct { char src[256]; u32 off, len; bool external; } script_t;

typedef struct { const char *name; u32 cp; } ent_t;

typedef struct { char tag[14]; cdelta st; bool is_block; short elidx; short patch_idx; bool txt_done; short boxidx; int fspx; bool fln_done; bool pfl_done; } selem_t;   /* o173: fln_done/pfl_done = ::first-line / ::first-letter already painted */

typedef struct {
    short elidx;               /* els[] index or -1 */
    short parent;              /* containing block box or -1 */
    char tag[14];
    int x, y, w, h;            /* border box */
    int cx, cy, cw, ch;        /* content box */
    short mt, mr, mb, ml;      /* effective margins (px) */
    short bw;                  /* effective border width (0 unless style set) */
    u32 bc;                    /* border color (resolved) */
    short bstyle;
    u8 is_block;
    short disp;                /* computed display value (cdelta encoding) */
    short line0, line1;
    short bcol0, bcol1;        /* o170: byte range of an inline element's content on its line, -1 = unknown */
    short bx0;                 /* o170: line byte length at the moment this box began */
    int xoff;                  /* o170: exact content x for inline elements inside cells/items, -1 = derive */
    int def_h;                 /* o169: definite content height from height/min/max, -1 = auto */
    /* o171: positioning / stacking / overflow */
    short pos;                 /* computed position: 0 static 1 relative 2 absolute 3 fixed (sticky stored as 4, laid out static) */
    int zord;                  /* effective stacking order (z-index when set & positioned, else 0) */
    short ovf;                 /* computed overflow: 0 visible 1 hidden 2 scroll 3 auto */
    int poff_t, poff_r, poff_b, poff_l; /* insets resolved at box_begin vs the parent box, -1 = unset/auto */
    int visx, visy;            /* visual border-box origin (relative shift / abs anchor applied) */
    int pos_sx, pos_sy;        /* static position: where the box would sit in flow */
    short flt, clr;            /* o173: computed float / clear (cdelta encoding) */
    short deferred_ctx;        /* created inside the pass-2 reparse of a deferred subtree */
    short pos_done;            /* pos_finalize already ran */
    int sub_hi;                /* subtree box range end (pass-2 boxes), -1 = unknown */
} box_t;

typedef struct {
    char snap[POSSNAP_CAP];    /* "<tag ...>inner</tag>" rebuilt element */
    cdelta pst;                /* enclosing element's computed style at defer time */
    int pbox;                  /* nearest block ancestor box index */
    int sx, sy;                /* static position estimate (page px) */
    int box;                   /* root box of the reparsed subtree, -1 */
} posent_t;

typedef struct {
    bool is_text;              /* anonymous item (bare text run) */
    int measure;               /* max-content width estimate (px) */
    int wspec, hspec;          /* resolved width/height in px, -1 = auto */
    int ml, mr, mt, mb;        /* resolved margins */
    int pl, pr, pt, pb, bw;    /* resolved padding / border width */
    int minw, maxw, minh, maxh;
    short self;                /* align-self resolved at prescan (falign encoding) */
    int cs, ce, rs, re;        /* raw placement: start/end (line >= 1, -1 auto, <= -2 = span N) */
    int col, row, cspan, rspan; /* final placement */
    int x, cw;                 /* final content-box x / width */
    int defh;                  /* definite content height from the plan, -1 = auto */
    int box;                   /* laid-out box index, -1 until begun */
} gditem_t;

typedef struct {
    bool active;
    int cont_box;
    int ncol;
    int colw[MAXGCOL];         /* column track widths (border-box extent) */
    int nrowdef;
    int rowspec[MAXGROW];      /* definite row track heights, -1 = by content */
    int gap_r, gap_c;
    int jitems;                /* justify-items: 0 stretch, 1 start, 2 center, 3 end */
    int align;                 /* align-items (falign encoding): 0 stretch, 1 start, 2 center, 3 end */
    gditem_t items[MAXGITEM];
    int n_items, next_item, matched, overflow, part;
    int cur_item_box, cur_item_plan;
    int cur_row, line_start_line, shared_end, line_top, line_cross;
    int row_top[MAXGROW];      /* first-visit top y per row, -1 = unvisited */
    int line_items[MAXGITEM]; int line_plans[MAXGITEM]; int n_line_items;
    int cont_cx, cont_cw, cont_cy, cont_defh;
    cdelta cst;                /* container computed style */
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} gds_t;

typedef struct {
    bool act, sealed;
    int side;                  /* 1 left, 2 right */
    int box, parent_box;
    int x0, x1, bot;           /* border-box extent / bottom (page px) */
    int fl0, fy, band_end, bcol;
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} flt_t;

typedef struct {
    bool used;
    int tag;            /* media tag, -1 = no stream */
    int elidx;          /* els[] index, -1 = none */
    int line;           /* frame line */
    int dw, dh;         /* display size */
    int natw, nath;     /* natural (decoded) frame size; 0 = unknown.
                           Kernel path: unused (front carries it). LX:
                           filled from MEDIA_STATE fw/fh (the renderer
                           never decodes, so front stays empty there). */
    img_t front, back;  /* decoded frames (front = displayed) */
    bool has_front;
    bool paused;
    u32 seq;            /* frames decoded */
    u32 dropped;        /* frames that failed to decode */
    u32 seek_base;      /* o215: nominal seconds at the last seek */
    u32 seek_seq;       /* o215: v->seq at the last seek */
    bool ended;         /* o193: finite stream finished (FIN seen) */
    bool error;         /* o193: stream failed (error event fired) */
    bool controls;      /* o193: <video controls> */
    int ctl_line;       /* o193: control-bar line, -1 = none */
    bool ctl_drawn;     /* o193: control bar painted at least once */
    char url[512];      /* o193: resolved stream URL (replay / src) */
    bool mse;           /* G4: src is an attached MediaSource (no net stream) */
    bool mse_has_dur;   /* G4: MediaSource duration latched */
    double mse_dur;     /* G4: MediaSource duration, seconds */
} vid_t;

typedef struct {
    bool used;
    int elidx;
    int line;           /* status line */
    char url[512];
    char name[48];      /* basename for the status line */
    u32 rate; u16 ch; u16 bits;
    u32 total_frames;
    u8 *pcm;            /* canonical s16 stereo @ rate */
    u32 pcm_len;        /* bytes */
    u32 sha;            /* FNV-1a of canonical PCM */
    bool paused;
    bool started;
    bool ended;
    bool error;
    bool controls;
    bool rate_ok;       /* rate == 48000: a backend can play it */
    bool dac_ok;        /* a backend accepted the format */
    bool dac_none;      /* no backend at all (silent sink) */
    bool dac_dead;      /* a DAC write failed: stay silent */
    u32 played;         /* canonical PCM bytes consumed (nominal clock) */
    u64 last_tick;      /* last pump tick */
    u32 dac_next;       /* byte offset of next chunk to submit */
    u32 dac_end;        /* end offset of submitted chunk, 0 = none */
    u32 dac_base;       /* start offset of submitted chunk (device pacing) */
    u32 dac_hw;         /* high-water mark of device position (monotonic) */
    u32 dac_last_raw;   /* last raw device position (wrap detection) */
    int volume;         /* 0..100; drives backend master volume when present */
    bool muted;
    u32 shown_sec;      /* last whole second shown on the status line */
    bool mse;           /* G4: src is an attached MediaSource (no net stream) */
    bool mse_has_dur;   /* G4: MediaSource duration latched */
    double mse_dur;     /* G4: MediaSource duration, seconds */
} aud_t;

typedef struct { int idx; int type; } aud_ev_t;

typedef struct {
    short nchild;
    char tagn[10][14]; short tagc[10]; short ntagn;
    sdat_t last[SEL_PSIB];     /* most recent children, newest first */
    short nlast;
    short last_elidx;
    char last_inl[512];
    short lastt_el[10];        /* most recent child per tag (last-of-type fixup) */
    char lastt_inl[10][160];
} fam_t;

typedef struct {
    bool active;
    int colw[MAXTCOL]; int ncols;
    int cols_l[MAXTCOL];       /* prescan length specs per column, -1 auto */
    int cols_span[MAXTCOL];    /* colspan of the cell covering this column */
    int table_box, row_box;
    int row_top_y, row_start_line;
    int cur_col;               /* column index of the next cell */
    int cur_cell_box;          /* box of the cell being laid out, -1 */
    int cell_pt, cell_pb;      /* current cell's vertical padding */
    int shared_end;            /* first line index not shared by this row */
    int row_lines;             /* line indices the row occupies (from content) */
    int row_hmax;              /* max cell outer height (px) */
    int cell_boxes[MAXTSPAN]; int cell_ptb[MAXTSPAN]; int cell_pbb[MAXTSPAN]; int ncells;
    bool saved_incell; int saved_cx, saved_cy, saved_top, saved_end, saved_bcol;
    int row_fallback_mt;       /* non-cell children spilled: pending mt */
} tbl_t;

typedef struct {
    bool is_text;              /* anonymous item (bare text run) */
    int grow, shrink;          /* x100 factors */
    int base;                  /* flex base content main size, -1 = auto */
    int base_c;                /* base after auto->measure substitution (row) */
    int measure;               /* max-content width estimate (px) */
    int cross_spec;            /* column direction: resolved width spec, -1 = auto */
    int main_c;                /* final content main size (row: width; column: height, -1 = natural) */
    int cw;                    /* column direction: final content width */
    int x;                     /* final border-box x */
    int ml, mr, mt, mb;        /* resolved margins (row main margins are final: auto already distributed) */
    bool mla, mra;             /* margin-left/right: auto */
    int pl, pr, pt, pb, bw;    /* resolved padding / border width */
    int minw, maxw, minh, maxh;
    short line;                /* flex line index (row direction) */
    short fself;               /* align-self, -1 = auto */
    int box;                   /* laid-out box index, -1 until begun */
} fxitem_t;

typedef struct {
    bool active, row, wrap;
    int cont_box;
    int just, align;
    int gap_m, gap_x;          /* main-axis gap / cross-axis gap (px) */
    int cont_cx, cont_cw, cont_cy, cont_defh;
    cdelta cst;                /* container computed style (gap spacers) */
    fxitem_t items[MAXFITEM];
    int n_items, next_item, matched, overflow, part;
    int cur_item_box, cur_item_plan;
    int line_start_line, shared_end, line_top, line_cross;
    int cur_line_idx;
    int line_items[MAXFITEM]; int line_plans[MAXFITEM]; int n_line_items;
    int lead, extra_between;   /* column justify results */
    bool saved_incell; int saved_cx, saved_end, saved_bcol;
} fxs_t;

typedef struct {
    char url[256];
    char filename[128];
    char path[176];
    u64 bytes;
    u64 total;
    bool has_total;
    int status;      /* 0 in-progress, 1 done, 2 failed, 3 cancelled */
    u32 ts;
    char sha[65];
    int tag;         /* pump tag while in flight, -1 once settled */
    bool is_download;
    u8 hops;
    u8 attempts;
    char force_name[128];
    bool is_nav;
    bool used;
} dl_rec_t;

typedef struct {
    int kind;
    char url[512];
    char name[128];
    char path[256];
    int form, field;
    int method, mp_mode;
    char query[512];
    int nfields;
    field_t fields[MAXFIELD];
} sbx_act_t;


/* ---- cross-file externs (added by later slices) ---- */
int atoi_s(const char *s, int n);
void browser_resolve_ws(const char *rel, char *out, int cap);
u32 fetch_binary(const char *url, u8 *out, u32 cap);
int hexv(char c);
const char *prepare_doc(void);
int str_cols(const char *s, int n);
void utf8_put(char *dst, u32 *o, u32 cap, u32 cp);
extern char sbx_page[PAGE_CAP];
extern u32 sbx_pagelen;
extern char sbx_cur_url[512];

const cdelta *block_style(void);
int box_bw(const cdelta *st);
bool comp_match(const scomp_t *cp, const sdat_t *c);
void css_prescan(const char *doc);
int cur_content_x(void);
int decode_entity(const char *s, u32 *cp);
void delta_apply(cdelta *eff, const cdelta *d);
void delta_init(cdelta *d);
const cdelta *eff_style(void);
int famx_line(int li);
int famx_of(const cdelta *st);
int famx_seg(seg_t *s);
void flush_if_content(void);
void flush_line(void);
const box_t *inner_block_box(void);
bool is_block_tag(const char *t);
bool is_styled_inline(const char *t);
int len_resolve(int spec, int cbw, int cbh, int fs, bool vert);
int len_spec(int unit, int tenths);
void line_append(const char *chunk, int n, int *col);
void parse_decls(const char *s, int n, cdelta *d, cdelta *dimp);
elpatch_t *patch_find(const char *id, int gen, int idx, bool create);
int patch_index_of(elpatch_t *p);
bool rule_is_tag(const crule *r, const char *name);
bool sel_match_chain(const crule *r, const cctx_t *ch, int depth);
int sel_parse_complex(const char *s, int n, crule *r);
void spacer_line(int px, u32 bg);
void style_for(cdelta *eff, cctx_t *ch, int depth, const char *inline_style, const cdelta *parent);
void style_resolve(cdelta *eff, int parent_fs);
bool tag_eq(const char *t, const char *name);
void webface_resolve(cdelta *eff);
int zoom_fs(int fs);
int zoom_unscale(int fs);
extern char lines[MAXL][LINEBYTES];
extern short linelen[MAXL];
extern u32 linebg[MAXL];
extern u8 linealign[MAXL];
extern u16 lineh[MAXL];
extern u16 linefs[MAXL];
extern u8 linefam[MAXL];
extern u8 lineital[MAXL];
extern u8 lineweb[MAXL];
extern u8 linewfl[MAXL];
extern u32 page_bg;
extern short lineimg[MAXL];
extern short linevid[MAXL];
extern short linectl[MAXL];
extern short linels[MAXL];
extern short linex[MAXL];
extern u32   line_y[MAXL];
extern seg_t segs[MAXSEG];
extern int nsegs;
extern link_t links[MAXLINK];
extern int media_vw;
extern crule rules[MAXRULES];
extern int nrules;
extern elpatch_t patches[MAXPATCH];
extern int sel_desc_n, sel_child_n, sel_adj_n, sel_sib_n, sel_attr_n, sel_pseudo_n;
extern int sel_dyn_n, sel_notx_n, sel_bad_n, el_over_n;
extern int var_used_n, var_fb_n, var_bad_n, var_cyc_n;
extern int media_on_n, media_off_n, media_type_n, media_unk_n;
extern int imp_n, imp_miss_n;
extern int webfont_ok_n, webfont_miss_n, webfont_woff2_n, webfont_big_n, webfont_bad_n;
extern int gd_tpl_part;
extern int txt_part_n;
extern int g_media_cols;
extern bool g_fixup_needed;
extern int g_root_fs;
extern int g_zoom;
extern int g_vp_w;
extern u8 imgfetch[3145728];
extern selem_t sstack[40];
extern int ssp;
extern int cur_line;
extern int pend_indent, pend_indent_box;
extern bool pending_space;
extern box_t boxes[MAXBOX];
extern int page_y;
extern bool in_cell;
extern int tbl_row_cx, tbl_row_cy, tbl_row_top_y, tbl_shared_end;
extern int cur_link;

void aud_ev_push(int idx, int type);
void aud_line_text(aud_t *a);
void aud_set_paused(aud_t *a, bool paused);
void do_audio(const char *rawtag);
void do_video(const char *rawtag);
void emit_text(const char *s, int n);
bool get_attr(const char *raw, const char *name, char *out, int cap);
bool has_attr(const char *raw, const char *name);
void vid_set_paused(vid_t *v, bool paused);
extern elrec_t els[MAXEL];
extern int nels;
extern bool emitting_patch;
extern int cols_w;
extern int cur_cell_bcol;
extern int cl_line, cl_bcol, cl_base;
extern flt_t flt;
extern int pre_mode, in_title;
extern vid_t vids[VID_MAX];
extern aud_t auds[AUD_MAX];
/* G5 (MSE presentation): install a converted frame (kmalloc'd px,
 * ownership transferred) as the element's displayed frame, with
 * the MJPEG pump's front/back swap semantics. */
void browser_vid_mse_frame(int elidx, img_t *im);
void browser_med_mse_set_ended(int elidx, bool is_audio);
void browser_med_mse_set_error(int elidx, bool is_audio);
/* Stage 5 (LX): note the host engine's parsed-frame count into the
 * video slot (nominal clock: 1 frame = 1 s). */
void browser_vid_note_frames(int tag, u32 frames);
void browser_vid_note_dims(int tag, int w, int h);
extern int aud_ev_head, aud_ev_tail;

/* host functions called from renderer code (were local externs in
   browser.c; jsdom.c has no header, desktop.h is not included here) */
void wm_redraw(void);
extern void js_lock(void);
extern void js_unlock(void);
void browser_aud_close_all(void);
extern void console_text(u64, u64, const char *, u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);
extern void console_put_pixel(u64, u64, u32);
extern void console_blend_pixel(u64, u64, u32, int);
extern u32 console_bg(void);
extern const unsigned char *console_cjk_glyph(unsigned int);
extern void jsdom_begin_page(void);
extern bool jsdom_eval(const char *code, u32 len, const char *name);
extern bool jsdom_crash_pending(void);
extern bool jsdom_on_click(int elidx);
extern bool jsdom_el_has_handler(int elidx);
extern void jsdom_pump(void);
extern bool jsdom_timers_pending(void);
extern bool jsdom_nav_peek(void);
extern bool jsdom_nav_pending(char *out, int cap);

void find_apply_hl(void);
void find_clear_hl(void);
void find_close(void);
void find_jump(int dir);
void find_scan(void);
void layout(void);
bool line_has_own(int li);
int line_text_px(const char *s, int n, int fspx, int fam);
int line_text_px_run(const char *s, int n, int fspx, int li);
void patches_clear(void);
void sdat_init(sdat_t *d, const char *tag);
extern char pagetitle[128];
extern char sbx_findbuf[128];
extern int sbx_find_open;
extern int g_ls_px;
extern int nlines;
extern form_t forms[MAXFORM];
extern int nforms;
extern bimg_t bimgs[MAXIMG];
extern int scroll_lines;
extern int layout_gen;
extern bool js_dirty;
extern bool scripts_pending;
extern int nboxes;
extern int diag_budget;
extern u8 linepos_arr[MAXL];
extern short lineclip_arr[MAXL];
extern u8 linehide_arr[MAXL];
extern int find_nmatch;
extern int find_total;
extern int find_idx;

void draw_text_run(int x, int y, const char *s, int n, u32 fg, int bold, int px, int fam, int ital);
void rect(int x, int y, int w, int h, u32 c);
void sbx_encode_content(void);
void sbx_flush_tx(void);
void sbx_rend_click(sbx_r_t *r);
void sbx_rend_doc(sbx_r_t *r);
void sbx_rend_find(sbx_r_t *r);
void sbx_rend_file_commit(sbx_r_t *r);
void sbx_rend_key(sbx_r_t *r);
void sbx_rend_scroll(sbx_r_t *r);
void sbx_rend_scroll_page(sbx_r_t *r);
void sbx_rend_scroll_to(sbx_r_t *r);
void sbx_rend_tick(void);
void sbx_rend_viewport(sbx_r_t *r);
void sbx_rend_zoom(sbx_r_t *r);
void txt(int x, int y, const char *s, u32 c);
extern int sbx_crash_reason;
extern char sbx_cookie_cache[1024];
extern char sbx_cookie_origin[256];
extern int sbx_view_x, sbx_view_y, sbx_view_w, sbx_view_h;
extern int sbx_view_seen;
extern int sbx_last_cols;
extern u32 sbx_present_gen;
extern u32 sbx_present_max_bytes;
extern u32 sbx_present_max_cmds;
extern volatile int sbx_capture;
/* Stage 4 (LX renderer): pixel-memfd console shims, defined in
   tools/sbx-lx/lx_shim.c; only called under #ifdef SBX_LX. */
void lx_console_next_buffer(void);
u32 lx_console_which(void);
void lx_console_clear(u32 color);
extern int sbx_cmd_overflow;
extern u32 sbx_seq_rh;
extern u32 sbx_tx_len;
extern int sbx_tx_ready;
extern int sbx_rend_tid;

extern volatile int sbx_rend_started;

/* renderer thread entry, started by host sbx_rend_start via
   thread_create (function-pointer reference, not a direct call) */
void sbx_rend_thread(void *arg);

#endif /* BROWSER_REND_H */