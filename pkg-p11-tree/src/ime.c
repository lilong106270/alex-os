/* ime.c - pinyin resolution for the editor's input method (O16).
   The dictionary (pinyin_dict.h, generated from Unihan kMandarin
   readings by tools/build_pinyin.py) maps each of 403 toneless
   syllables to its characters - common ones first. Resolution is a
   longest-prefix match: for "nihao" the syllable is "ni", and after
   a character is committed the remainder "hao" resolves again, so
   text can be typed continuously without explicit segmentation. */
#include "ime.h"
#include "pinyin_dict.h"

static int syl_cmp(int idx, const char *p, int n) {
    const char *s = py_syl_str + py_syl_off[idx];
    int i = 0;
    while (i < n && s[i]) {
        if (s[i] != p[i]) return (u8)s[i] < (u8)p[i] ? -1 : 1;
        i++;
    }
    if (s[i] == 0 && i == n) return 0;          /* exact length match */
    return i == n ? 1 : -1;                    /* table syllable is longer */
}

static int syl_find(const char *p, int n) {
    int lo = 0, hi = PY_NSYL - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = syl_cmp(mid, p, n);
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

int ime_resolve(const char *comp, int start, u32 *cps, int max, int *total, int *syl_len) {
    int clen = 0;
    while (comp[clen]) clen++;
    *total = 0; *syl_len = 0;
    if (!clen) return 0;
    int maxlen = clen > 6 ? 6 : clen;          /* longest syllable: 6 (zhuang) */
    for (int n = maxlen; n >= 1; n--) {
        int idx = syl_find(comp, n);
        if (idx < 0) continue;
        int cnt = (int)py_cand_off[idx + 1] - (int)py_cand_off[idx];
        *total = cnt; *syl_len = n;
        int filled = 0;
        for (int i = start; i < cnt && filled < max; i++)
            cps[filled++] = py_cand_cp[py_cand_off[idx] + i];
        return filled;
    }
    return 0;
}

/* ---------------- O34: phrase candidates + association ------------- */
#include "phrases.h"

/* Collect the phrase entries whose pinyin prefixes comp into idx[]
   (longest pinyin first, table order within a length). Returns the
   count; caps the collection at maxc entries. */
static int phrase_matches(const char *comp, int clen, int *idx, int maxc) {
    int n = 0;
    for (int i = 0; i < PH_N; i++) {
        if (ph_word_len[i] < 2) continue;
        const char *p = ph_py_str + ph_py_off[i];
        int pl = 0; while (p[pl]) pl++;
        if (pl > clen) continue;
        int eq = 1;
        for (int j = 0; j < pl; j++) if (p[j] != comp[j]) { eq = 0; break; }
        if (!eq) continue;
        /* insertion: keep idx sorted by pinyin length descending */
        int pos = n;
        while (pos > 0) {
            const char *q = ph_py_str + ph_py_off[idx[pos - 1]];
            int ql = 0; while (q[ql]) ql++;
            if (ql >= pl) break;
            if (pos < maxc) idx[pos] = idx[pos - 1];
            pos--;
        }
        if (pos < maxc) { idx[pos] = i; if (n < maxc) n++; }
    }
    return n;
}

static void fill_phrase(ime_cand_t *c, int pi, u8 consume) {
    c->len = ph_word_len[pi];
    c->consume = consume;
    for (int j = 0; j < c->len && j < 4; j++)
        c->cp[j] = ph_cp[ph_cp_off[pi] + j];
    for (int j = c->len; j < 4; j++) c->cp[j] = 0;
}

int ime_candidates(const char *comp, int start, ime_cand_t *out, int max, int *total, int *syl_len) {
    int clen = 0; while (comp[clen]) clen++;
    *total = 0; *syl_len = 0;
    if (!clen) return 0;
    int midx[24];
    int pcnt = phrase_matches(comp, clen, midx, 24);
    /* syllable chars via the classic resolver */
    u32 one[1]; int ctotal = 0, sl = 0;
    ime_resolve(comp, 0, one, 0, &ctotal, &sl);
    *syl_len = sl;
    *total = pcnt + ctotal;
    int filled = 0;
    for (int i = start; i < *total && filled < max; i++) {
        ime_cand_t *c = &out[filled++];
        if (i < pcnt) {
            const char *p = ph_py_str + ph_py_off[midx[i]];
            int pl = 0; while (p[pl]) pl++;
            fill_phrase(c, midx[i], (u8)pl);
        } else {
            u32 cp = 0; int t2 = 0, s2 = 0;
            ime_resolve(comp, i - pcnt, &cp, 1, &t2, &s2);
            c->cp[0] = cp; c->cp[1] = c->cp[2] = c->cp[3] = 0;
            c->len = 1; c->consume = (u8)sl;
        }
    }
    return filled;
}

int ime_associate(u32 cp, int start, ime_cand_t *out, int max, int *total) {
    *total = 0;
    int filled = 0;
    for (int i = 0; i < PH_N; i++) {
        if (ph_word_len[i] < 2) continue;
        if (ph_cp[ph_cp_off[i]] != cp) continue;
        int idx = (*total)++;
        if (idx >= start && filled < max) fill_phrase(&out[filled++], i, 0);
    }
    return filled;
}
