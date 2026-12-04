/* editor.c - a small text editor as a WM built-in app.
   Opens a file (default /USHRC.TXT), click to place the cursor,
   type to insert, arrows/Home/End/PgUp/PgDn move, F2 or the Save
   button writes it back. The path bar at the top opens other files. */
#include "types.h"
#include "fs.h"
#include "serial.h"
#include "keycode.h"
#include "ime.h"

extern void console_text(u64, u64, const char *, u32);
extern u32 console_bg(void);
extern void console_set_bg(u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);

#define FG     0xffffff
#define TXTC   0x00d8e2ea
#define DIMC   0x009fb6c2
#define PANEL  0x001f2d3d
#define ACCENT 0x0000c8c8
#define CURBG  0x002a4a6e
#define ERRC   0x00f08080
#define HLBG   0x00c8a018   /* find-match highlight (amber) */

static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }

static char path[128] = "/USHRC.TXT";
static char text[8192];
static int tlen;
static int cur;                       /* cursor byte offset */
static int top_row;                   /* first visible line */
static int hoff;                      /* horizontal scroll (chars) */
static bool loaded;
static bool modified;
static bool path_editing;
static char path_edit[128];
static char status[96] = "";

/* ---- undo (N4): snapshot ring taken before each edit. Consecutive
   single-char inserts coalesce into one snapshot (typing_run), so
   Ctrl+Z after typing a word removes the word, not one letter. ---- */
#define UNDO_N 24
static char undo_text[UNDO_N][8192];
static int undo_len[UNDO_N], undo_cur[UNDO_N];
static int undo_head, undo_count;
static bool typing_run;
static void undo_push(void) {
    int s = undo_head;
    for (int i = 0; i < tlen; i++) undo_text[s][i] = text[i];
    undo_text[s][tlen] = 0; undo_len[s] = tlen; undo_cur[s] = cur;
    undo_head = (undo_head + 1) % UNDO_N; if (undo_count < UNDO_N) undo_count++;
}
/* ---- redo (O10): mirror ring of the undo ring. Undo saves the
   present state here before restoring the past; redo does the same
   in reverse. Any NEW edit (insert/delete) clears the redo ring -
   the classic rule that a fresh edit invalidates the future. ---- */
static char redo_text[UNDO_N][8192];
static int redo_len[UNDO_N], redo_cur[UNDO_N];
static int redo_head, redo_count;
static void redo_clear(void) { redo_head = 0; redo_count = 0; }
static void redo_push(void) {
    int s = redo_head;
    for (int i = 0; i < tlen; i++) redo_text[s][i] = text[i];
    redo_text[s][tlen] = 0; redo_len[s] = tlen; redo_cur[s] = cur;
    redo_head = (redo_head + 1) % UNDO_N; if (redo_count < UNDO_N) redo_count++;
}
static void set_status(const char *s);
static void undo_pop(void) {
    if (!undo_count) { set_status("Nothing to undo"); return; }
    redo_push();
    undo_head = (undo_head + UNDO_N - 1) % UNDO_N; undo_count--;
    int s = undo_head;
    tlen = undo_len[s];
    for (int i = 0; i < tlen; i++) text[i] = undo_text[s][i];
    text[tlen] = 0;
    cur = undo_cur[s]; if (cur > tlen) cur = tlen;
    modified = true; typing_run = false;
    set_status("Undone");
    serial_text("[EDIT] undo\r\n");
}
static void redo_pop(void) {
    if (!redo_count) { set_status("Nothing to redo"); return; }
    undo_push();
    redo_head = (redo_head + UNDO_N - 1) % UNDO_N; redo_count--;
    int s = redo_head;
    tlen = redo_len[s];
    for (int i = 0; i < tlen; i++) text[i] = redo_text[s][i];
    text[tlen] = 0;
    cur = redo_cur[s]; if (cur > tlen) cur = tlen;
    modified = true; typing_run = false;
    set_status("Redone");
    serial_text("[EDIT] redo\r\n");
}

/* ---- find (N4): Ctrl+F opens a query line in the path bar; Enter
   jumps to the next match (wrapping), F3 repeats the last search. ---- */
static bool find_editing;
static char find_buf[64];
static char last_find[64];
static int hl_pos = -1, hl_len = 0;   /* current match span (find highlight) */
static void find_next(const char *q) {
    int qn = slen(q);
    if (!qn) { set_status("Find: empty query"); return; }
    for (int pass = 0; pass < 2; pass++) {
        int from = pass == 0 ? cur + 1 : 0;
        int to = pass == 0 ? tlen - qn : cur;
        for (int i = from; i <= to; i++) {
            int k = 0; while (k < qn && text[i + k] == q[k]) k++;
            if (k == qn) {
                cur = i; typing_run = false;
                hl_pos = i; hl_len = qn;
                serial_text("[EDIT] find pos="); serial_hex32((u32)i); serial_text("\r\n");
                char sb[96]; int m = 0; const char *a = "Found at ";
                while (*a) sb[m++] = *a++;
                char tb[12]; int tn = 0; int v = i;
                if (!v) tb[tn++] = '0';
                char rv[12]; int rn = 0; while (v) { rv[rn++] = (char)('0' + v % 10); v /= 10; }
                while (rn) tb[tn++] = rv[--rn];
                for (int j = 0; j < tn; j++) sb[m++] = tb[j];
                sb[m] = 0; set_status(sb);
                return;
            }
        }
    }
    hl_pos = -1; hl_len = 0;
    char sb[96]; int m = 0; const char *a = "Not found: ";
    while (*a && m < 90) sb[m++] = *a++;
    for (int i = 0; q[i] && m < 92; i++) sb[m++] = q[i];
    sb[m] = 0; set_status(sb);
}

static int line_start(int row) {
    int r = 0, i = 0;
    while (r < row && i < tlen) { if (text[i] == '\n') r++; i++; }
    return i;
}
static int line_count(void) {
    int n = 1;
    for (int i = 0; i < tlen; i++) if (text[i] == '\n') n++;
    return n;
}
static void cur_row_col(int *row, int *col) {
    int r = 0, c = 0;
    for (int i = 0; i < cur && i < tlen; i++) { if (text[i] == '\n') { r++; c = 0; } else c++; }
    *row = r; *col = c;
}
static void set_status(const char *s) { scopy(status, s, 96); }

void editor_set_path(const char *p) {
    if (p && p[0]) { scopy(path, p, 128); loaded = false; }
}

static void editor_load(void) {
    u64 got = 0;
    if (fs_read_file(path, text, sizeof(text) - 1, &got)) {
        tlen = (int)got;
        set_status("Opened");
    } else {
        tlen = 0;
        set_status("New file (does not exist yet)");
    }
    text[tlen] = 0;
    cur = 0; top_row = 0; hoff = 0; modified = false; loaded = true;
    undo_head = 0; undo_count = 0; typing_run = false; find_editing = false;
    redo_clear(); hl_pos = -1; hl_len = 0;
    serial_text("[EDIT] open "); serial_text(path); serial_text(" bytes="); serial_hex32((u32)tlen); serial_text("\r\n");
}
static void editor_save(void) {
    bool dir; u32 size;
    if (!fs_path_info(path, &dir, &size)) fs_create_file(path, "", 0);
    if (fs_write_file(path, text, (u64)tlen)) {
        modified = false;
        set_status("Saved");
        serial_text("[EDIT] saved "); serial_text(path); serial_text(" bytes="); serial_hex32((u32)tlen); serial_text("\r\n");
    } else set_status("Error: save failed");
}

/* ---------------- pinyin IME (O16) ----------------
   Ctrl+Space toggles. While on, letters compose a pinyin string
   (shown in a bar above the status line); the longest syllable
   prefix resolves via ime.c. Digits/Space commit a candidate,
   - / = or PgUp/PgDn page, Esc cancels, Backspace edits the
   composition. Committed characters are inserted as UTF-8. */
static void insert_bytes(const char *ins, int n);   /* defined below */
static bool ime_on;
static char ime_comp[32];
static int ime_syl, ime_total, ime_page;
static ime_cand_t ime_cands[8];
static bool ime_assoc;          /* O34: association armed (comp empty) */
static u32 ime_assoc_cp;        /* O34: last committed codepoint */
#define IME_PAGE 8
static int utf8_encode(u32 cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F)); return 3;
}
static void ime_refresh(void) {
    ime_total = 0; ime_syl = 0;
    if (ime_comp[0]) {
        ime_assoc = false;
        ime_candidates(ime_comp, ime_page * IME_PAGE, ime_cands, IME_PAGE, &ime_total, &ime_syl);
    } else if (ime_assoc) {
        ime_associate(ime_assoc_cp, ime_page * IME_PAGE, ime_cands, IME_PAGE, &ime_total);
    } else return;
    if (ime_total && ime_page * IME_PAGE >= ime_total) {
        ime_page = 0;
        if (ime_comp[0]) ime_candidates(ime_comp, 0, ime_cands, IME_PAGE, &ime_total, &ime_syl);
        else ime_associate(ime_assoc_cp, 0, ime_cands, IME_PAGE, &ime_total);
    }
}
static void ime_cancel(void) { ime_comp[0] = 0; ime_page = 0; ime_total = 0; ime_syl = 0; ime_assoc = false; }
static void ime_commit(int idx) {
    if (idx < 0 || idx >= ime_total) return;
    ime_cand_t c; int t = 0, sl = 0; int got;
    if (ime_comp[0]) got = ime_candidates(ime_comp, idx, &c, 1, &t, &sl);
    else got = ime_associate(ime_assoc_cp, idx, &c, 1, &t);
    if (!got || !c.len) return;
    for (int j = 0; j < c.len; j++) {
        char enc[3]; int n = utf8_encode(c.cp[j], enc);
        insert_bytes(enc, n);
    }
    serial_text("[IME] commit U+"); serial_hex32(c.cp[0]);
    if (c.len > 1) { serial_text(" n="); serial_hex32((u32)c.len); }
    serial_text("\r\n");
    int rest = slen(ime_comp) - c.consume;
    if (rest < 0) rest = 0;
    for (int i = 0; i <= rest; i++) ime_comp[i] = ime_comp[i + c.consume];
    ime_page = 0;
    if (!ime_comp[0]) { ime_assoc = true; ime_assoc_cp = c.cp[c.len - 1]; }
    ime_refresh();
    typing_run = false;
}

/* ---------------- render ---------------- */
void editor_render(int x, int y, int w, int h) {
    if (!loaded) editor_load();
    int by = y + 24;
    /* path bar (doubles as the find-query line while finding) */
    rect(x + 8, by + 4, w - 104, 22, (path_editing || find_editing) ? 0x002a3c4c : PANEL);
    char pb[160]; int m = 0; const char *s = find_editing ? "Find: " : "File: ";
    while (*s) pb[m++] = *s++;
    const char *pp = find_editing ? find_buf : (path_editing ? path_edit : path);
    for (int i = 0; pp[i] && m < 150; i++) pb[m++] = pp[i];
    if (path_editing || find_editing) pb[m++] = '_';
    pb[m] = 0;
    txt(x + 14, by + 7, pb, FG);
    rect(x + w - 88, by + 4, 80, 22, modified ? ACCENT : PANEL);
    txt(x + w - 62, by + 7, "Save", FG);
    /* text area */
    int rows = (h - 24 - 40 - 18) / 16; if (rows < 1) rows = 1;
    int cols = (w - 28) / 8; if (cols > 110) cols = 110;
    int crow, ccol; cur_row_col(&crow, &ccol);
    if (crow < top_row) top_row = crow;
    if (crow >= top_row + rows) top_row = crow - rows + 1;
    if (ccol < hoff) hoff = ccol;
    if (ccol >= hoff + cols) hoff = ccol - cols + 1;
    int hl_row = -1, hl_col = 0;
    if (hl_pos >= 0) { int rr = 0, cc = 0; for (int i = 0; i < hl_pos && i < tlen; i++) { if (text[i] == '\n') { rr++; cc = 0; } else cc++; } hl_row = rr; hl_col = cc; }
    for (int r = 0; r < rows; r++) {
        int row = top_row + r;
        if (row >= line_count()) break;
        int ls = line_start(row);
        int le = ls; while (le < tlen && text[le] != '\n') le++;
        char buf[112]; int bn = 0;
        for (int q = ls + hoff; q < le && bn < cols && bn < 111; q++) buf[bn++] = text[q];
        buf[bn] = 0;
        if (row == hl_row) {
            /* console_text fills each cell's background with the
               global bg color, so a pre-painted rect would be erased
               by the text itself. Draw the line in three segments
               instead, switching the bg color for the match span
               (and restoring it immediately - other windows share
               the same global). */
            int c0 = hl_col < hoff ? hoff : hl_col;
            int c1 = hl_col + hl_len > hoff + cols ? hoff + cols : hl_col + hl_len;
            int s0 = c0 - hoff, s1 = c1 - hoff;
            if (s1 > s0 && s0 < bn) {
                char seg[112]; int sn;
                sn = 0; for (int j = 0; j < s0 && j < bn; j++) seg[sn++] = buf[j]; seg[sn] = 0;
                if (sn) txt(x + 14, by + 36 + r * 16, seg, TXTC);
                sn = 0; for (int j = s0; j < s1 && j < bn; j++) seg[sn++] = buf[j]; seg[sn] = 0;
                u32 save_bg = console_bg();
                console_set_bg(HLBG);
                txt(x + 14 + s0 * 8, by + 36 + r * 16, seg, 0x00101820);
                console_set_bg(save_bg);
                sn = 0; for (int j = s1; j < bn; j++) seg[sn++] = buf[j]; seg[sn] = 0;
                if (sn) txt(x + 14 + s1 * 8, by + 36 + r * 16, seg, TXTC);
            } else {
                txt(x + 14, by + 36 + r * 16, buf, TXTC);
            }
        } else {
            txt(x + 14, by + 36 + r * 16, buf, TXTC);
        }
    }
    /* cursor */
    if (!path_editing && crow >= top_row && crow < top_row + rows && ccol >= hoff && ccol < hoff + cols) {
        int cxp = x + 14 + (ccol - hoff) * 8, cyp = by + 36 + (crow - top_row) * 16;
        rect(cxp, cyp, 8, 16, CURBG);
        int ls = line_start(crow);
        if (ls + ccol < tlen && text[ls + ccol] != '\n') {
            char c2[2]; c2[0] = text[ls + ccol]; c2[1] = 0;
            txt(cxp, cyp, c2, FG);
        }
    }
    /* IME candidate bar */
    if (ime_comp[0] || ime_assoc) {
        rect(x + 2, y + h - 34, w - 4, 16, 0x002a3c4c);
        char cb[200]; int cm = 0;
        for (int i = 0; ime_comp[i] && cm < 30; i++) cb[cm++] = ime_comp[i];
        cb[cm++] = ' '; cb[cm++] = ' ';
        for (int i = 0; i < IME_PAGE; i++) {
            if (ime_page * IME_PAGE + i >= ime_total) break;
            cb[cm++] = (char)('1' + i); cb[cm++] = '.';
            for (int j = 0; j < ime_cands[i].len; j++) {
                char enc[3]; int en = utf8_encode(ime_cands[i].cp[j], enc);
                for (int k = 0; k < en; k++) cb[cm++] = enc[k];
            }
            cb[cm++] = ' ';
        }
        if (ime_total > IME_PAGE) {
            int pages = (ime_total + IME_PAGE - 1) / IME_PAGE;
            cb[cm++] = '(';
            cb[cm++] = (char)('0' + ime_page + 1);
            cb[cm++] = '/';
            if (pages < 10) cb[cm++] = (char)('0' + pages);
            else { cb[cm++] = (char)('0' + pages / 10); cb[cm++] = (char)('0' + pages % 10); }
            cb[cm++] = ')';
        }
        cb[cm] = 0;
        txt(x + 8, y + h - 33, cb, FG);
    }
    /* status */
    rect(x + 2, y + h - 18, w - 4, 16, PANEL);
    char sb[160]; m = 0;
    for (int i = 0; status[i] && m < 60; i++) sb[m++] = status[i];
    if (modified) { const char *ms = "  [modified - F2 saves]"; while (*ms && m < 150) sb[m++] = *ms++; }
    if (ime_on) { const char *im = "  [IME \xe6\x8b\xbc\xe9\x9f\xb3]"; while (*im && m < 150) sb[m++] = *im++; }
    const char *hs = "  F2 Save  Ctrl+Z Undo  Ctrl+Y Redo  Ctrl+F Find  F3 Next";
    while (*hs && m < 155) sb[m++] = *hs++;
    sb[m] = 0;
    txt(x + 8, y + h - 17, sb, DIMC);
}

/* ---------------- input ---------------- */
static void insert_bytes(const char *ins, int n) {
    if (tlen + n >= (int)sizeof(text) - 1) return;
    redo_clear(); hl_pos = -1; hl_len = 0;
    if (!(n == 1 && typing_run)) undo_push();
    for (int i = tlen; i >= cur; i--) text[i + n] = text[i];
    for (int i = 0; i < n; i++) text[cur + i] = ins[i];
    tlen += n; cur += n; text[tlen] = 0; modified = true;
    typing_run = (n == 1 && ins[0] != '\n');
}
static void delete_span(int pos, int n) {
    if (pos < 0 || n <= 0 || pos + n > tlen) return;
    redo_clear(); hl_pos = -1; hl_len = 0;
    undo_push(); typing_run = false;
    for (int i = pos; i + n < tlen; i++) text[i] = text[i + n];
    tlen -= n; text[tlen] = 0; modified = true;
}
static int utf8_len_at(int pos) {          /* length of the char at pos */
    u8 b = (u8)text[pos];
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;
}
static int utf8_prev_len(int pos) {        /* length of the char ending at pos */
    int n = 0;
    while (pos - n > 0 && n < 3 && ((u8)text[pos - n - 1] & 0xC0) == 0x80) n++;
    return n + 1;
}
static void move_line(int delta) {
    int row, col; cur_row_col(&row, &col);
    int target = row + delta;
    if (target < 0 || target >= line_count()) return;
    int ls = line_start(target);
    int le = ls; while (le < tlen && text[le] != '\n') le++;
    int want = ls + col;
    cur = want < le ? want : le;
}

static char easc(u8 code, u8 mods) {
    bool sh = (mods & 0x22) != 0;
    if (code >= KEY_A && code <= KEY_Z) { char c = (char)('a' + (code - KEY_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KEY_1 && code <= KEY_9) return sh ? "!@#$%^&*("[code - KEY_1] : (char)('1' + (code - KEY_1));
    if (code == KEY_0) return sh ? ')' : '0';
    if (code == KEY_SPACE) return ' ';
    if (code == KEY_MINUS) return sh ? '_' : '-';
    if (code == KEY_EQUAL) return sh ? '+' : '=';
    if (code == KEY_LBRACKET) return sh ? '{' : '[';
    if (code == KEY_RBRACKET) return sh ? '}' : ']';
    if (code == KEY_BACKSLASH) return sh ? '|' : '\\';
    if (code == KEY_SEMICOLON) return sh ? ':' : ';';
    if (code == KEY_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KEY_GRAVE) return sh ? '~' : '`';
    if (code == KEY_COMMA) return sh ? '<' : ',';
    if (code == KEY_DOT) return sh ? '>' : '.';
    if (code == KEY_SLASH) return sh ? '?' : '/';
    return 0;
}

bool editor_key(u8 code, u8 mods) {
    bool ctrl = (mods & 0x11) != 0;
    if (find_editing) {
        if (code == KEY_ENTER) {
            find_editing = false;
            scopy(last_find, find_buf, 64);
            find_next(find_buf);
            return true;
        }
        if (code == KEY_ESC) { find_editing = false; return true; }
        if (code == KEY_BACKSPACE) { int n = slen(find_buf); if (n) find_buf[n - 1] = 0; return true; }
        if (!ctrl) {
            char c = easc(code, mods);
            if (c) { int n = slen(find_buf); if (n < 62) { find_buf[n] = c; find_buf[n + 1] = 0; } }
        }
        return true;
    }
    if (path_editing) {
        if (code == KEY_ENTER) { path_editing = false; scopy(path, path_edit, 128); editor_load(); return true; }
        if (code == KEY_ESC) { path_editing = false; return true; }
        if (code == KEY_BACKSPACE) { int n = slen(path_edit); if (n) path_edit[n - 1] = 0; return true; }
        char c = easc(code, mods);
        if (c) { int n = slen(path_edit); if (n < 126) { path_edit[n] = c; path_edit[n + 1] = 0; } }
        return true;
    }
    if (ctrl && code == KEY_SPACE) {
        ime_on = !ime_on; ime_cancel();
        set_status(ime_on ? "IME on - type pinyin, digits pick, Ctrl+Space exits" : "IME off");
        serial_text(ime_on ? "[IME] on\r\n" : "[IME] off\r\n");
        return true;
    }
    if (ime_on) {
        bool letter = code >= KEY_A && code <= KEY_Z && !ctrl;
        if (!ime_comp[0] && ime_assoc && ime_total) {
            /* O34: association candidates on an empty composition */
            if (code == KEY_SPACE) { ime_commit(ime_page * IME_PAGE); return true; }
            if (code >= KEY_1 && code <= KEY_1 + IME_PAGE - 1 && !(mods & 0x22)) {
                ime_commit(ime_page * IME_PAGE + (code - KEY_1));
                return true;
            }
            if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !(mods & 0x22))) {
                if ((ime_page + 1) * IME_PAGE < ime_total) { ime_page++; ime_refresh(); }
                return true;
            }
            if (code == KEY_PAGEUP || (code == KEY_MINUS && !(mods & 0x22))) {
                if (ime_page > 0) { ime_page--; ime_refresh(); }
                return true;
            }
            if (code == KEY_ESC || code == KEY_BACKSPACE) { ime_assoc = false; ime_total = 0; return true; }
            ime_assoc = false; ime_total = 0;   /* letters start a new composition; other keys fall through */
        }
        if (ime_comp[0]) {
            if (letter) {
                int n = slen(ime_comp);
                if (n < 30) { ime_comp[n] = (char)('a' + (code - KEY_A)); ime_comp[n + 1] = 0; ime_page = 0; ime_refresh(); }
                return true;
            }
            if (code == KEY_BACKSPACE) { int n = slen(ime_comp); if (n) ime_comp[n - 1] = 0; ime_page = 0; ime_refresh(); return true; }
            if (code == KEY_ESC) { ime_cancel(); return true; }
            if (code == KEY_SPACE) {
                if (ime_total) ime_commit(ime_page * IME_PAGE);
                else { ime_cancel(); insert_bytes(" ", 1); }
                return true;
            }
            if (code >= KEY_1 && code <= KEY_1 + IME_PAGE - 1 && !(mods & 0x22)) {
                ime_commit(ime_page * IME_PAGE + (code - KEY_1));
                return true;
            }
            if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !(mods & 0x22))) {
                if ((ime_page + 1) * IME_PAGE < ime_total) { ime_page++; ime_refresh(); }
                return true;
            }
            if (code == KEY_PAGEUP || (code == KEY_MINUS && !(mods & 0x22))) {
                if (ime_page > 0) { ime_page--; ime_refresh(); }
                return true;
            }
            if (code == KEY_ENTER) { if (ime_total) ime_commit(ime_page * IME_PAGE); else ime_cancel(); return true; }
            ime_cancel();   /* any other key drops the composition, then applies */
        } else if (letter) {
            ime_comp[0] = (char)('a' + (code - KEY_A)); ime_comp[1] = 0;
            ime_page = 0; ime_refresh();
            return true;
        }
    }
    if (ctrl && code == KEY_Z && (mods & 0x22)) { redo_pop(); return true; }
    if (ctrl && code == KEY_Z) { undo_pop(); return true; }
    if (ctrl && code == KEY_Y) { redo_pop(); return true; }
    if (ctrl && code == KEY_F) { find_editing = true; scopy(find_buf, last_find, 64); return true; }
    if (code == KEY_F3) { if (last_find[0]) find_next(last_find); else set_status("No previous search (Ctrl+F)"); return true; }
    if (code == KEY_F2) { editor_save(); return true; }
    if (code == KEY_ENTER) { insert_bytes("\n", 1); return true; }
    if (code == KEY_BACKSPACE) { if (cur > 0) { int n = utf8_prev_len(cur); cur -= n; delete_span(cur, n); } return true; }
    if (code == KEY_DELETE) { if (cur < tlen) delete_span(cur, utf8_len_at(cur)); return true; }
    if (code == KEY_LEFT) { typing_run = false; if (cur > 0) cur -= utf8_prev_len(cur); return true; }
    if (code == KEY_RIGHT) { typing_run = false; if (cur < tlen) { cur += utf8_len_at(cur); if (cur > tlen) cur = tlen; } return true; }
    if (code == KEY_UP) { typing_run = false; move_line(-1); return true; }
    if (code == KEY_DOWN) { typing_run = false; move_line(1); return true; }
    if (code == KEY_PAGEUP) { typing_run = false; for (int i = 0; i < 10; i++) move_line(-1); return true; }
    if (code == KEY_PAGEDOWN) { typing_run = false; for (int i = 0; i < 10; i++) move_line(1); return true; }
    if (code == KEY_HOME) { typing_run = false; int r, c; cur_row_col(&r, &c); cur = line_start(r); return true; }
    if (code == KEY_END) { typing_run = false; int r, c; cur_row_col(&r, &c); int ls = line_start(r); int le = ls; while (le < tlen && text[le] != '\n') le++; cur = le; return true; }
    if (code == KEY_TAB) { insert_bytes("  ", 2); return true; }
    if (ctrl) return true;                    /* swallow other Ctrl combos */
    char c = easc(code, mods);
    if (c) { insert_bytes(&c, 1); return true; }
    return false;
}

void editor_wheel(int dz) {   /* wheel moves the cursor by lines; dz > 0: down */
    typing_run = false;
    int d = dz * 3;
    while (d > 0) { move_line(1); d--; }
    while (d < 0) { move_line(-1); d++; }
}

void editor_click(int rx, int ry, int w, int h) {
    (void)h;
    typing_run = false; find_editing = false;
    if (ry >= 4 && ry < 28) {
        if (rx >= w - 88) { editor_save(); return; }
        path_editing = true; scopy(path_edit, path, 128);
        return;
    }
    path_editing = false;
    int rows = (h - 24 - 40 - 18) / 16; if (rows < 1) rows = 1;
    int row = top_row + (ry - 36) / 16;
    if (row < 0) row = 0;
    if (row >= line_count()) row = line_count() - 1;
    int col = hoff + (rx - 14) / 8;
    int ls = line_start(row);
    int le = ls; while (le < tlen && text[le] != '\n') le++;
    int want = ls + col;
    cur = want < le ? want : le;
}
