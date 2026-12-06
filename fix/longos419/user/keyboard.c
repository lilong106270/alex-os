/* keyboard.c - C-3 键盘布局查看器：接现有键码表，画真布局图。
 *
 * 真机制（均已从源码核实，见 results/keyboard-layout-report.md §1）：
 *  - 唯一布局：PS/2 扫描码集 1，src/keyboard.c ps2_map()（主区）＋
 *    e0_map()（E0 前缀区：方向键/Home/End/PgUp/PgDn/Del/Ins/小键盘
 *    Enter 与斜杠），US QWERTY。树内无第二套布局、无切换机制。
 *  - 字符映射：键码 -> 字符与 src/shell.c asc() 同款（字母 a-z/A-Z、
 *    数字上档 !@#$%^&*()、标点 -_=+[{]}\|;:'"`,~<, .>/?）。本应用
 *    的 easc() 逐字同款；键帽同时标出上下档（"1 !"）。
 *  - 修饰键：修饰字节 L Ctrl=1、Shift=2、R Ctrl=16（keyboard.c
 *    cur_mods()）；R Shift 不单独上报。Alt（PS/2 0x38）在 ps2_map/
 *    e0_map 均无映射，按 Alt 无任何事件——界面如实标，不做假状态。
 *  - CapsLock 只作为按键发出（KEY_CAPSLOCK），内核不维护大小写状态；
 *    本应用在应用内跟踪 Caps 开关（仅本应用内有效），界面明示。
 * 分层绘制铁律从第一行代码起执行：fill_rect 进画布 -> canvas_show ->
 * 全部 text2 在合成之后画；expose 只重画文字层、绝不调 canvas_show。
 * 按键高亮走 text2-only 更新（改键帽标签颜色＋最近按键行，不调
 * canvas_show，避免 TCG 下全量重绘拖慢输入路径）。
 * 开机自检走真实处理路径（ps2_map/e0_map 副本、easc、键表几何），
 * 串口打印 KB-SELFTEST。
 */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
static char host_out[16384];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 16000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
    (void)a; (void)c; return 0;
}
#else
static inline i64 sc1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static inline i64 sc2(u64 n, u64 a, u64 b) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory"); return r;
}
static inline i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}
#endif

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }
static void mem_set(void *d, int v, u32 n) { u8 *p = (u8 *)d; for (u32 i = 0; i < n; i++) p[i] = (u8)v; }
static void mem_cpy(void *d, const void *s, u32 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }
static int seqn(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
static int seq(const char *a, const char *b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static void scpy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int sdec(char *b, u64 v) { char t[20]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } int o = 0; while (n) b[o++] = t[--n]; b[o] = 0; return o; }
static void scat(char *d, int cap, const char *s) { int n = slen(d); int i = 0; while (s[i] && n + 1 < cap) d[n++] = s[i++]; d[n] = 0; }
static void shex2(char *b, u32 v) { const char *h = "0123456789ABCDEF"; b[0] = h[(v >> 4) & 15]; b[1] = h[v & 15]; b[2] = 0; }

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_B 2
#define KC_C 3
#define KC_D 4
#define KC_E 5
#define KC_F 6
#define KC_G 7
#define KC_H 8
#define KC_I 9
#define KC_J 10
#define KC_K 11
#define KC_L 12
#define KC_M 13
#define KC_N 14
#define KC_O 15
#define KC_P 16
#define KC_Q 17
#define KC_R 18
#define KC_S 19
#define KC_T 20
#define KC_U 21
#define KC_V 22
#define KC_W 23
#define KC_X 24
#define KC_Y 25
#define KC_Z 26
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_6 32
#define KC_7 33
#define KC_8 34
#define KC_9 35
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_TAB 40
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_LBRACKET 44
#define KC_RBRACKET 45
#define KC_BACKSLASH 46
#define KC_SEMICOLON 47
#define KC_APOSTROPHE 48
#define KC_GRAVE 49
#define KC_COMMA 50
#define KC_DOT 51
#define KC_SLASH 52
#define KC_CAPSLOCK 53
#define KC_F1 54
#define KC_F2 55
#define KC_F3 56
#define KC_F4 57
#define KC_F5 58
#define KC_F6 59
#define KC_F7 60
#define KC_F8 61
#define KC_F9 62
#define KC_F10 63
#define KC_F11 64
#define KC_F12 65
#define KC_RIGHT 66
#define KC_LEFT 67
#define KC_DOWN 68
#define KC_UP 69
#define KC_DELETE 70
#define KC_HOME 71
#define KC_END 72
#define KC_PAGEUP 73
#define KC_PAGEDOWN 74
#define KC_INSERT 75

/* ---- keymap copies (verbatim logic from src/keyboard.c, for self-test) ---- */
static int ps2_map(u8 c) {
    static const u8 row1[10] = {KC_Q, KC_W, KC_E, KC_R, KC_T, KC_Y, KC_U, KC_I, KC_O, KC_P};
    static const u8 row2[9] = {KC_A, KC_S, KC_D, KC_F, KC_G, KC_H, KC_J, KC_K, KC_L};
    static const u8 row3[7] = {KC_Z, KC_X, KC_C, KC_V, KC_B, KC_N, KC_M};
    if (c >= 0x02 && c <= 0x0b) return KC_1 + (c - 0x02);
    if (c >= 0x10 && c <= 0x19) return row1[c - 0x10];
    if (c >= 0x1e && c <= 0x26) return row2[c - 0x1e];
    if (c >= 0x2c && c <= 0x32) return row3[c - 0x2c];
    if (c >= 0x3b && c <= 0x44) return KC_F1 + (c - 0x3b);
    switch (c) {
        case 0x01: return KC_ESC; case 0x0c: return KC_MINUS; case 0x0d: return KC_EQUAL;
        case 0x0e: return KC_BACKSPACE; case 0x0f: return KC_TAB;
        case 0x1a: return KC_LBRACKET; case 0x1b: return KC_RBRACKET; case 0x1c: return KC_ENTER;
        case 0x27: return KC_SEMICOLON; case 0x28: return KC_APOSTROPHE; case 0x29: return KC_GRAVE; case 0x2b: return KC_BACKSLASH;
        case 0x33: return KC_COMMA; case 0x34: return KC_DOT; case 0x35: return KC_SLASH;
        case 0x39: return KC_SPACE; case 0x3a: return KC_CAPSLOCK;
        case 0x57: return KC_F11; case 0x58: return KC_F12;
    }
    return 0;
}
static int e0_map(u8 c) {
    switch (c) {
        case 0x1c: return KC_ENTER;
        case 0x48: return KC_UP; case 0x50: return KC_DOWN;
        case 0x4b: return KC_LEFT; case 0x4d: return KC_RIGHT;
        case 0x47: return KC_HOME; case 0x4f: return KC_END;
        case 0x49: return KC_PAGEUP; case 0x51: return KC_PAGEDOWN;
        case 0x53: return KC_DELETE; case 0x52: return KC_INSERT;
        case 0x35: return KC_SLASH;
    }
    return 0;
}
/* char mapping, verbatim logic from src/shell.c asc() */
static char easc(u8 code, u8 mods) {
    int sh = (mods & 0x22) != 0;
    if (code >= KC_A && code <= KC_Z) { char c = (char)('a' + (code - KC_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KC_1 && code <= KC_1 + 8) return sh ? "!@#$%^&*("[code - KC_1] : (char)('1' + (code - KC_1));
    if (code == KC_0) return sh ? ')' : '0';
    if (code == KC_SPACE) return ' ';
    if (code == KC_MINUS) return sh ? '_' : '-';
    if (code == KC_EQUAL) return sh ? '+' : '=';
    if (code == KC_LBRACKET) return sh ? '{' : '[';
    if (code == KC_RBRACKET) return sh ? '}' : ']';
    if (code == KC_BACKSLASH) return sh ? '|' : '\\';
    if (code == KC_SEMICOLON) return sh ? ':' : ';';
    if (code == KC_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KC_GRAVE) return sh ? '~' : '`';
    if (code == KC_COMMA) return sh ? '<' : ',';
    if (code == KC_DOT) return sh ? '>' : '.';
    if (code == KC_SLASH) return sh ? '?' : '/';
    return 0;
}

/* ---- layout table (single source of truth for UI + self-test) ----
 * code 0 = static keycap (Shift/Ctrl/Alt: no keycode exists for them);
 * code 0xFF = horizontal gap of w px; end sentinel {0,0,0,0}.
 * lo = unshifted label, hi = shifted label (letters/specials: same).
 * Keycaps show both planes where they differ ("1 !"). */
typedef struct { u8 code; const char *lo; const char *hi; int w; } kdef_t;
#define GAP 0xFF
static const kdef_t row_f[] = {
    {KC_ESC, "Esc", "Esc", 36}, {GAP, 0, 0, 8},
    {KC_F1, "F1", "F1", 36}, {KC_F2, "F2", "F2", 36}, {KC_F3, "F3", "F3", 36}, {KC_F4, "F4", "F4", 36},
    {KC_F5, "F5", "F5", 36}, {KC_F6, "F6", "F6", 36}, {KC_F7, "F7", "F7", 36}, {KC_F8, "F8", "F8", 36},
    {KC_F9, "F9", "F9", 36}, {KC_F10, "F10", "F10", 36}, {KC_F11, "F11", "F11", 36}, {KC_F12, "F12", "F12", 36},
    {0, 0, 0, 0}
};
static const kdef_t row_num[] = {
    {KC_GRAVE, "`", "~", 36},
    {KC_1, "1", "!", 36}, {KC_2, "2", "@", 36}, {KC_3, "3", "#", 36}, {KC_4, "4", "$", 36},
    {KC_5, "5", "%", 36}, {KC_6, "6", "^", 36}, {KC_7, "7", "&", 36}, {KC_8, "8", "*", 36},
    {KC_9, "9", "(", 36}, {KC_0, "0", ")", 36},
    {KC_MINUS, "-", "_", 36}, {KC_EQUAL, "=", "+", 36},
    {KC_BACKSPACE, "Bksp", "Bksp", 76},
    {0, 0, 0, 0}
};
static const kdef_t row_q[] = {
    {KC_TAB, "Tab", "Tab", 56},
    {KC_Q, "Q", "Q", 36}, {KC_W, "W", "W", 36}, {KC_E, "E", "E", 36}, {KC_R, "R", "R", 36},
    {KC_T, "T", "T", 36}, {KC_Y, "Y", "Y", 36}, {KC_U, "U", "U", 36}, {KC_I, "I", "I", 36},
    {KC_O, "O", "O", 36}, {KC_P, "P", "P", 36},
    {KC_LBRACKET, "[", "{", 36}, {KC_RBRACKET, "]", "}", 36}, {KC_BACKSLASH, "\\", "|", 56},
    {0, 0, 0, 0}
};
static const kdef_t row_a[] = {
    {KC_CAPSLOCK, "Caps", "Caps", 64},
    {KC_A, "A", "A", 36}, {KC_S, "S", "S", 36}, {KC_D, "D", "D", 36}, {KC_F, "F", "F", 36},
    {KC_G, "G", "G", 36}, {KC_H, "H", "H", 36}, {KC_J, "J", "J", 36}, {KC_K, "K", "K", 36},
    {KC_L, "L", "L", 36},
    {KC_SEMICOLON, ";", ":", 36}, {KC_APOSTROPHE, "'", "\"", 36},
    {KC_ENTER, "Enter", "Enter", 84},
    {0, 0, 0, 0}
};
static const kdef_t row_z[] = {
    {0, "Shift", "Shift", 84},
    {KC_Z, "Z", "Z", 36}, {KC_X, "X", "X", 36}, {KC_C, "C", "C", 36}, {KC_V, "V", "V", 36},
    {KC_B, "B", "B", 36}, {KC_N, "N", "N", 36}, {KC_M, "M", "M", 36},
    {KC_COMMA, ",", "<", 36}, {KC_DOT, ".", ">", 36}, {KC_SLASH, "/", "?", 36},
    {0, "Shift", "Shift", 104},
    {0, 0, 0, 0}
};
static const kdef_t row_sp[] = {
    {0, "Ctrl", "Ctrl", 56}, {0, "Alt", "Alt", 56},
    {KC_SPACE, "Space", "Space", 216},
    {0, "Alt", "Alt", 56}, {0, "Ctrl", "Ctrl", 56},
    {0, 0, 0, 0}
};
static const kdef_t row_nav[] = {
    {KC_INSERT, "Ins", "Ins", 56}, {KC_HOME, "Home", "Home", 56}, {KC_PAGEUP, "PgUp", "PgUp", 56},
    {KC_DELETE, "Del", "Del", 56}, {KC_END, "End", "End", 56}, {KC_PAGEDOWN, "PgDn", "PgDn", 56},
    {GAP, 0, 0, 16},
    {KC_LEFT, "Left", "Left", 44}, {KC_UP, "Up", "Up", 44}, {KC_DOWN, "Down", "Down", 44}, {KC_RIGHT, "Right", "Right", 44},
    {0, 0, 0, 0}
};

/* computed keycap rects */
#define WW 640
#define WH 504
#define CH 480 /* content height = window height - 24 */
typedef struct { u8 code; int x, y, w, h; const char *lo; const char *hi; } krect_t;
static krect_t g_rects[96];
static int g_nrects;
static int g_idx_lshift = -1, g_idx_rshift = -1, g_idx_lctrl = -1, g_idx_rctrl = -1;
static int g_idx_lalt = -1, g_idx_ralt = -1;

static void lay_row(const kdef_t *row, int y, int h, int x0) {
    int x = x0;
    int i = 0;
    int n_static = 0;
    while (row[i].lo || row[i].code == GAP) {
        if (row[i].code == GAP) { x += row[i].w; i++; continue; }
        if (g_nrects >= 96) return;
        krect_t *r = &g_rects[g_nrects];
        r->code = row[i].code; r->x = x; r->y = y; r->w = row[i].w; r->h = h;
        r->lo = row[i].lo; r->hi = row[i].hi;
        if (row[i].code == 0) {
            /* static keycaps: identify by row + order for mods highlight */
            if (y == 246 && n_static == 0) g_idx_lshift = g_nrects;
            if (y == 246 && n_static == 1) g_idx_rshift = g_nrects;
            if (y == 288 && n_static == 0) g_idx_lctrl = g_nrects;
            if (y == 288 && n_static == 1) g_idx_lalt = g_nrects;
            if (y == 288 && n_static == 2) g_idx_ralt = g_nrects;
            if (y == 288 && n_static == 3) g_idx_rctrl = g_nrects;
            n_static++;
        }
        g_nrects++;
        x += row[i].w + 4;
        i++;
    }
}
static void build_layout(void) {
    g_nrects = 0;
    g_idx_lshift = g_idx_rshift = g_idx_lctrl = g_idx_rctrl = -1;
    g_idx_lalt = g_idx_ralt = -1;
    lay_row(row_f, 84, 30, 14);
    lay_row(row_num, 120, 36, 14);
    lay_row(row_q, 162, 36, 14);
    lay_row(row_a, 204, 36, 14);
    lay_row(row_z, 246, 36, 14);
    lay_row(row_sp, 288, 36, 84);
    lay_row(row_nav, 330, 36, 14);
}
static int rect_by_code(u8 code) {
    for (int i = 0; i < g_nrects; i++) if (g_rects[i].code == code) return i;
    return -1;
}
static int rect_at(int x, int y) {
    for (int i = 0; i < g_nrects; i++) {
        krect_t *r = &g_rects[i];
        if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) return i;
    }
    return -1;
}
/* dual-plane label: "1 !" / "A" / "Enter" (hi shown only when it differs) */
static void key_label(int i, char *out, int cap) {
    const krect_t *r = &g_rects[i];
    int o = 0;
    const char *p = r->lo;
    while (*p && o + 1 < cap) out[o++] = *p++;
    if (r->hi && r->hi[0] && !seq(r->lo, r->hi)) {
        if (o + 1 < cap) out[o++] = ' ';
        p = r->hi;
        while (*p && o + 1 < cap) out[o++] = *p++;
    }
    out[o] = 0;
}

/* ---- self-test (pure logic; host + guest) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("KB-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    st_pass = 0; st_total = 0;
    /* ps2_map vectors (scancode -> keycode, from src/keyboard.c) */
    st_check(ps2_map(0x02) == KC_1, "ps2-02-1");
    st_check(ps2_map(0x0b) == KC_0, "ps2-0b-0");
    st_check(ps2_map(0x10) == KC_Q, "ps2-10-q");
    st_check(ps2_map(0x19) == KC_P, "ps2-19-p");
    st_check(ps2_map(0x1e) == KC_A, "ps2-1e-a");
    st_check(ps2_map(0x26) == KC_L, "ps2-26-l");
    st_check(ps2_map(0x2c) == KC_Z, "ps2-2c-z");
    st_check(ps2_map(0x32) == KC_M, "ps2-32-m");
    st_check(ps2_map(0x3b) == KC_F1, "ps2-3b-f1");
    st_check(ps2_map(0x44) == KC_F10, "ps2-44-f10");
    st_check(ps2_map(0x01) == KC_ESC, "ps2-01-esc");
    st_check(ps2_map(0x0c) == KC_MINUS, "ps2-0c-minus");
    st_check(ps2_map(0x0d) == KC_EQUAL, "ps2-0d-equal");
    st_check(ps2_map(0x0e) == KC_BACKSPACE, "ps2-0e-bksp");
    st_check(ps2_map(0x0f) == KC_TAB, "ps2-0f-tab");
    st_check(ps2_map(0x1a) == KC_LBRACKET, "ps2-1a-lbracket");
    st_check(ps2_map(0x1b) == KC_RBRACKET, "ps2-1b-rbracket");
    st_check(ps2_map(0x1c) == KC_ENTER, "ps2-1c-enter");
    st_check(ps2_map(0x27) == KC_SEMICOLON, "ps2-27-semicolon");
    st_check(ps2_map(0x28) == KC_APOSTROPHE, "ps2-28-apos");
    st_check(ps2_map(0x29) == KC_GRAVE, "ps2-29-grave");
    st_check(ps2_map(0x2b) == KC_BACKSLASH, "ps2-2b-backslash");
    st_check(ps2_map(0x33) == KC_COMMA, "ps2-33-comma");
    st_check(ps2_map(0x34) == KC_DOT, "ps2-34-dot");
    st_check(ps2_map(0x35) == KC_SLASH, "ps2-35-slash");
    st_check(ps2_map(0x39) == KC_SPACE, "ps2-39-space");
    st_check(ps2_map(0x3a) == KC_CAPSLOCK, "ps2-3a-caps");
    st_check(ps2_map(0x57) == KC_F11, "ps2-57-f11");
    st_check(ps2_map(0x58) == KC_F12, "ps2-58-f12");
    st_check(ps2_map(0x00) == 0, "ps2-00-none");
    st_check(ps2_map(0x38) == 0, "ps2-38-alt-none");
    st_check(ps2_map(0xff) == 0, "ps2-ff-none");
    /* e0_map vectors */
    st_check(e0_map(0x1c) == KC_ENTER, "e0-1c-enter");
    st_check(e0_map(0x48) == KC_UP, "e0-48-up");
    st_check(e0_map(0x50) == KC_DOWN, "e0-50-down");
    st_check(e0_map(0x4b) == KC_LEFT, "e0-4b-left");
    st_check(e0_map(0x4d) == KC_RIGHT, "e0-4d-right");
    st_check(e0_map(0x47) == KC_HOME, "e0-47-home");
    st_check(e0_map(0x4f) == KC_END, "e0-4f-end");
    st_check(e0_map(0x49) == KC_PAGEUP, "e0-49-pgup");
    st_check(e0_map(0x51) == KC_PAGEDOWN, "e0-51-pgdn");
    st_check(e0_map(0x53) == KC_DELETE, "e0-53-del");
    st_check(e0_map(0x52) == KC_INSERT, "e0-52-ins");
    st_check(e0_map(0x35) == KC_SLASH, "e0-35-slash");
    st_check(e0_map(0x00) == 0, "e0-00-none");
    /* easc vectors (shell.c asc() parity) */
    st_check(easc(KC_A, 0) == 'a', "easc-a");
    st_check(easc(KC_A, 2) == 'A', "easc-A-shift");
    st_check(easc(KC_1, 0) == '1', "easc-1");
    st_check(easc(KC_1, 2) == '!', "easc-1-shift");
    st_check(easc(KC_0, 2) == ')', "easc-0-shift");
    st_check(easc(KC_MINUS, 0) == '-', "easc-minus");
    st_check(easc(KC_MINUS, 2) == '_', "easc-minus-shift");
    st_check(easc(KC_SLASH, 0) == '/', "easc-slash");
    st_check(easc(KC_SLASH, 2) == '?', "easc-slash-shift");
    st_check(easc(KC_SPACE, 0) == ' ', "easc-space");
    st_check(easc(KC_GRAVE, 2) == '~', "easc-grave-shift");
    st_check(easc(KC_F1, 0) == 0, "easc-f1-none");
    /* layout table: all 75 keycodes exactly once, labels present */
    build_layout();
    {
        int seen[76];
        for (int i = 0; i < 76; i++) seen[i] = 0;
        int coded = 0, ok_labels = 1;
        for (int i = 0; i < g_nrects; i++) {
            if (g_rects[i].code) {
                if (g_rects[i].code > 75 || seen[g_rects[i].code]) { ok_labels = 0; break; }
                seen[g_rects[i].code] = 1;
                coded++;
                if (!g_rects[i].lo || !g_rects[i].lo[0] || !g_rects[i].hi || !g_rects[i].hi[0]) { ok_labels = 0; break; }
            }
        }
        int all = 1;
        for (int c = 1; c <= 75; c++) if (!seen[c]) all = 0;
        st_check(coded == 75 && all, "table-75-once");
        st_check(ok_labels, "table-labels");
        /* geometry: in bounds, pairwise non-overlapping */
        int inb = 1, nov = 1;
        for (int i = 0; i < g_nrects; i++) {
            krect_t *r = &g_rects[i];
            if (r->x < 0 || r->y < 0 || r->x + r->w > WW || r->y + r->h > CH) inb = 0;
            for (int j = i + 1; j < g_nrects; j++) {
                krect_t *s = &g_rects[j];
                if (r->x < s->x + s->w && s->x < r->x + r->w && r->y < s->y + s->h && s->y < r->y + r->h) nov = 0;
            }
        }
        st_check(inb, "geom-bounds");
        st_check(nov, "geom-no-overlap");
        st_check(g_idx_lshift >= 0 && g_idx_rshift >= 0 && g_idx_lctrl >= 0 && g_idx_rctrl >= 0, "geom-mod-idx");
        st_check(g_idx_lalt >= 0 && g_idx_ralt >= 0, "geom-alt-idx");
        st_check(rect_by_code(KC_A) >= 0 && rect_by_code(KC_SPACE) >= 0 && rect_by_code(KC_F12) >= 0, "lookup-by-code");
        st_check(rect_at(20, 130) >= 0 && g_rects[rect_at(20, 130)].code == KC_GRAVE, "lookup-by-point");
        /* dual-plane labels */
        char lb[16];
        key_label(rect_by_code(KC_1), lb, sizeof(lb));
        st_check(seq(lb, "1 !"), "label-1-dual");
        key_label(rect_by_code(KC_A), lb, sizeof(lb));
        st_check(seq(lb, "A"), "label-a-single");
        key_label(rect_by_code(KC_ENTER), lb, sizeof(lb));
        st_check(seq(lb, "Enter"), "label-enter");
    }
    {
        char num[16]; sdec(num, (u64)st_pass);
        puts1("KB-SELFTEST PASS "); puts1(num); puts1("/"); sdec(num, (u64)st_total); puts1(num); puts1("\n");
    }
}

/* ---- GUI (native syscalls 40/80-84/44; layered drawing) ---- */
#define COL_BG 0x141C26u
#define COL_PANEL 0x1B2530u
#define COL_BTN 0x2E3947u
#define COL_BTN_ON 0x3D6B8Eu
#define COL_KEY 0x2E3947u
#define COL_KEY_ON 0x3D6B8Eu
#define COL_TEXT 0xF2F5F7u
#define COL_DIM 0x9FB6C2u
#define COL_GREEN 0x2E9E4Fu
#define COL_AMBER 0xD4A017u
#define COL_FIELD 0x0D141Bu
#define COL_BORDER 0x5B7A99u

static int gwin;
static u8 g_pressed[76];       /* per-keycode pressed state */
static int g_mouse_idx = -1;   /* rect index held by mouse */
static u8 g_mods;              /* last mods byte from key events */
static int g_caps;             /* app-tracked CapsLock toggle (this app only) */
static int g_last_code = -1;   /* last pressed keycode, -1 = none yet */
static u8 g_last_mods;
static int g_key_count;
static char g_status[160];
static char g_prev_last[160];  /* last-key line drawn (erase-before-redraw) */
static char g_prev_chip[4][32];

static void set_status(const char *s) { scpy(g_status, s, sizeof(g_status)); puts1("KB-STATUS "); puts1(s); puts1("\n"); }

static int gui_open(const char *title, int x, int y, int w, int h) {
    struct { char t[28]; int x, y, w, h; } rq;
    int i = 0; while (title[i] && i < 27) { rq.t[i] = title[i]; i++; } rq.t[i] = 0;
    rq.x = x; rq.y = y; rq.w = w; rq.h = h;
    return (int)sc3(40, 0, (u64)&rq, 0);
}
static int canvas_set(int win, int w, int h) { return (int)sc3(80, (u64)win, (u64)w, (u64)h); }
static int canvas_write(int win, int x, int y, int w, int h, const u32 *px) {
    int rq[4]; rq[0] = x; rq[1] = y; rq[2] = w; rq[3] = h;
    return (int)sc3(81, (u64)win, (u64)rq, (u64)px);
}
static int canvas_show(int win) { return (int)sc1(82, (u64)win); }
static int text2(int win, int x, int y, int size, u32 color, const char *s) {
    struct { int x, y, size; u32 color; char s[120]; } rq;
    rq.x = x; rq.y = y; rq.size = size; rq.color = color;
    int i = 0; while (s[i] && i < 119) { rq.s[i] = s[i]; i++; } rq.s[i] = 0;
    return (int)sc2(83, (u64)win, (u64)&rq);
}
static int evwait(int win, u32 *out, u64 timeout) { return (int)sc3(84, (u64)win, (u64)out, timeout); }
static int gui_close(int win) { return (int)sc1(44, (u64)win); }

static u32 band[WW * 16];
static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WW) w = WW - x;
    if (y + h > CH) h = CH - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band); /* band packed at stride w */
    }
}
static int in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* modifier chip geometry (content coords) */
#define CHIP_Y 48
#define CHIP_H 20
static const int chip_x[4] = {14, 122, 230, 338};
static const int chip_w[4] = {100, 100, 100, 150};
static const char *chip_name[4] = {"Shift", "Ctrl-L", "Ctrl-R", "Alt"};
static int chip_on(int i) {
    if (i == 0) return (g_mods & 0x22) != 0;
    if (i == 1) return (g_mods & 0x01) != 0;
    if (i == 2) return (g_mods & 0x10) != 0;
    return 0; /* Alt: kernel never reports it */
}
static void chip_text(int i, char *out, int cap) {
    int o = 0; const char *p = chip_name[i];
    while (*p && o + 1 < cap) out[o++] = *p++;
    const char *s = chip_on(i) ? ": ON" : ": OFF";
    p = s; while (*p && o + 1 < cap) out[o++] = *p++;
    out[o] = 0;
}

static void draw_rects(void) {
    fill_rect(0, 0, WW, CH, COL_BG);
    fill_rect(0, 24, WW, 2, COL_BORDER);
    fill_rect(0, 76, WW, 2, COL_BORDER);
    fill_rect(0, 372, WW, 2, COL_BORDER);
    /* modifier chips */
    for (int i = 0; i < 4; i++) fill_rect(chip_x[i], CHIP_Y, chip_w[i], CHIP_H, COL_BTN);
    /* keycaps */
    for (int i = 0; i < g_nrects; i++) {
        krect_t *r = &g_rects[i];
        fill_rect(r->x, r->y, r->w, r->h, COL_KEY);
        fill_rect(r->x, r->y, r->w, 2, COL_BORDER);
    }
}
/* key label position: centred horizontally, vertically centred */
static void label_xy(int i, int *tx, int *ty) {
    char lb[16];
    key_label(i, lb, sizeof(lb));
    int lw = slen(lb) * 8;
    krect_t *r = &g_rects[i];
    *tx = r->x + (r->w - lw) / 2;
    if (*tx < r->x + 2) *tx = r->x + 2;
    *ty = r->y + (r->h - 14) / 2;
}
/* is this rect visually pressed right now? (key event, mouse hold, or mods) */
static int rect_pressed(int i) {
    krect_t *r = &g_rects[i];
    if (r->code && g_pressed[r->code]) return 1;
    if (r->code == KC_CAPSLOCK && g_caps) return 1; /* app-tracked toggle */
    if (i == g_mouse_idx) return 1;
    if (i == g_idx_lshift || i == g_idx_rshift) return (g_mods & 0x22) != 0;
    if (i == g_idx_lctrl) return (g_mods & 0x01) != 0;
    if (i == g_idx_rctrl) return (g_mods & 0x10) != 0;
    return 0;
}
static void draw_key_label(int i) {
    char lb[16];
    key_label(i, lb, sizeof(lb));
    int tx, ty;
    label_xy(i, &tx, &ty);
    text2(gwin, tx, ty, 14, rect_pressed(i) ? COL_AMBER : COL_TEXT, lb);
}
static void build_last_line(char *b, int cap) {
    b[0] = 0;
    if (g_last_code < 0) { scat(b, cap, "最近按键：（尚未按键）"); return; }
    scat(b, cap, "最近按键：");
    int ri = rect_by_code((u8)g_last_code);
    if (ri >= 0) { char lb[16]; key_label(ri, lb, sizeof(lb)); scat(b, cap, lb); }
    else { char nb[16]; sdec(nb, (u64)g_last_code); scat(b, cap, "code="); scat(b, cap, nb); }
    scat(b, cap, " · code=");
    { char nb[16]; sdec(nb, (u64)g_last_code); scat(b, cap, nb); }
    scat(b, cap, " · mods=0x");
    { char hx[3]; shex2(hx, g_last_mods); scat(b, cap, hx); }
    scat(b, cap, " · 计数 ");
    { char nb[16]; sdec(nb, (u64)g_key_count); scat(b, cap, nb); }
}
static void draw_text(void) {
    char b[160];
    text2(gwin, 10, 6, 16, COL_TEXT, "键盘布局查看器");
    text2(gwin, 520, 8, 14, COL_DIM, "US QWERTY");
    text2(gwin, 10, 28, 14, COL_DIM, "布局：US QWERTY · PS/2 扫描码集 1 · 键码表 src/keyboard.c ps2_map/e0_map");
    /* modifier chips */
    for (int i = 0; i < 4; i++) {
        chip_text(i, b, sizeof(b));
        scpy(g_prev_chip[i], b, sizeof(g_prev_chip[i]));
        text2(gwin, chip_x[i] + 8, CHIP_Y + 3, 13, chip_on(i) ? COL_GREEN : COL_DIM, b);
    }
    text2(gwin, 500, 52, 13, COL_DIM, "取自事件 mods 字节");
    /* key labels */
    for (int i = 0; i < g_nrects; i++) draw_key_label(i);
    /* last-key line */
    build_last_line(b, sizeof(b));
    scpy(g_prev_last, b, sizeof(g_prev_last));
    text2(gwin, 14, 378, 14, COL_TEXT, b);
    /* footer */
    text2(gwin, 10, 404, 13, COL_DIM, "Alt 键：内核键码表未映射（PS/2 0x38 无对应键码），按 Alt 无事件；仅一套布局，无切换机制");
    text2(gwin, 10, 422, 13, COL_DIM, "CapsLock 状态由本应用内跟踪（仅本应用内有效）；点击键帽仅高亮，不输入");
    text2(gwin, 10, 446, 14, COL_AMBER, g_status);
}
static void draw_all(void) { draw_rects(); canvas_show(gwin); draw_text(); }

/* ---- text2-only updates (no canvas_show: fast, no text wipe) ----
 * erase old glyphs by redrawing them in the background colour first
 * (software.c draw_field_line precedent: solid glyph cores blend to
 * exactly the background colour). */
static void redraw_key_label(int i) {
    char lb[16];
    key_label(i, lb, sizeof(lb));
    int tx, ty;
    label_xy(i, &tx, &ty);
    text2(gwin, tx, ty, 14, COL_KEY, lb); /* erase */
    text2(gwin, tx, ty, 14, rect_pressed(i) ? COL_AMBER : COL_TEXT, lb);
}
static void redraw_chip(int i) {
    char b[32];
    text2(gwin, chip_x[i] + 8, CHIP_Y + 3, 13, COL_BTN, g_prev_chip[i]); /* erase */
    chip_text(i, b, sizeof(b));
    scpy(g_prev_chip[i], b, sizeof(g_prev_chip[i]));
    text2(gwin, chip_x[i] + 8, CHIP_Y + 3, 13, chip_on(i) ? COL_GREEN : COL_DIM, b);
}
static void redraw_last_line(void) {
    char b[160];
    text2(gwin, 14, 378, 14, COL_BG, g_prev_last); /* erase */
    build_last_line(b, sizeof(b));
    scpy(g_prev_last, b, sizeof(g_prev_last));
    text2(gwin, 14, 378, 14, COL_TEXT, b);
}

/* ---- events ---- */
static void key_marker(u32 code, u8 mods, int pressed) {
    char b[96]; int n = 0;
    const char *p = "KB-KEY code="; while (*p) b[n++] = *p++;
    char t[16]; sdec(t, (u64)code); for (int i = 0; t[i]; i++) b[n++] = t[i];
    p = " mods=0x"; while (*p) b[n++] = *p++;
    { char hx[3]; shex2(hx, mods); b[n++] = hx[0]; b[n++] = hx[1]; }
    p = pressed ? " press=1\n" : " press=0\n"; while (*p) b[n++] = *p++;
    b[n] = 0; puts1(b);
}
static void on_key(u32 code, u32 mods, int pressed) {
    u8 old_mods = g_mods;
    g_mods = (u8)mods;
    if (code == KC_CAPSLOCK && pressed) {
        g_caps = !g_caps;
        puts1(g_caps ? "KB-CAPS on\n" : "KB-CAPS off\n");
    }
    if (code >= 1 && code <= 75) {
        if (pressed) {
            g_pressed[code] = 1;
            g_last_code = (int)code; g_last_mods = (u8)mods; g_key_count++;
        } else {
            g_pressed[code] = 0;
        }
        key_marker(code, (u8)mods, pressed);
        int ri = rect_by_code((u8)code);
        if (ri >= 0) redraw_key_label(ri);
        redraw_last_line();
    } else {
        /* no keycode (should not happen: kernel only emits 1..75) */
        key_marker(code, (u8)mods, pressed);
    }
    /* modifier chips follow the mods byte (Shift/Ctrl have no key events
     * of their own: kernel kb_decode only flips state, so chips update on
     * the next key event carrying the new mods) */
    for (int i = 0; i < 3; i++) {
        int mask = i == 0 ? 0x22 : (i == 1 ? 0x01 : 0x10);
        if (((old_mods & mask) != 0) != ((g_mods & mask) != 0)) redraw_chip(i);
    }
    /* Shift/Ctrl keycaps follow mods too */
    if (((old_mods & 0x22) != 0) != ((g_mods & 0x22) != 0)) {
        if (g_idx_lshift >= 0) redraw_key_label(g_idx_lshift);
        if (g_idx_rshift >= 0) redraw_key_label(g_idx_rshift);
    }
    if (((old_mods & 0x01) != 0) != ((g_mods & 0x01) != 0) && g_idx_lctrl >= 0) redraw_key_label(g_idx_lctrl);
    if (((old_mods & 0x10) != 0) != ((g_mods & 0x10) != 0) && g_idx_rctrl >= 0) redraw_key_label(g_idx_rctrl);
}
static void on_click(int x, int y, int btns) {
    if (btns & 1) {
        int ri = rect_at(x, y);
        if (ri >= 0) {
            g_mouse_idx = ri;
            char b[64]; int n = 0;
            const char *p = "KB-CLICK code="; while (*p) b[n++] = *p++;
            char t[16]; sdec(t, (u64)g_rects[ri].code); for (int i = 0; t[i]; i++) b[n++] = t[i];
            p = "\n"; while (*p) b[n++] = *p++;
            b[n] = 0; puts1(b);
            redraw_key_label(ri);
        }
    } else if (g_mouse_idx >= 0) {
        int ri = g_mouse_idx;
        g_mouse_idx = -1;
        redraw_key_label(ri);
    }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("KEYBOARD start\n");
    selftest();
    /* explicit state init (never trust .bss on this boot chain) */
    gwin = -1; g_mods = 0; g_caps = 0; g_last_code = -1; g_last_mods = 0; g_key_count = 0;
    g_mouse_idx = -1; g_status[0] = 0; g_prev_last[0] = 0;
    for (int i = 0; i < 76; i++) g_pressed[i] = 0;
    for (int i = 0; i < 4; i++) g_prev_chip[i][0] = 0;
    build_layout();
    set_status("布局：US QWERTY（唯一）· 点键/按键实时高亮");
    int win = gui_open("Keyboard", 200, 80, WW, WH);
    if (win < 0) { puts1("KEYBOARD nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("KEYBOARD canvas fail\n");
    draw_all();
    puts1("KEYBOARD-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3];
            on_click(ex, ey, btns);
        } else if (r == 3) {
            on_key(ev[3], ev[2], ev[1] == 1);
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "KEYBOARD break r=";
        while (*p) b[n++] = *p++;
        char t[12]; sdec(t, (u64)r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("KEYBOARD closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    selftest();
    __builtin_printf("%s", host_out);
    __builtin_printf("host selftest: %d/%d\n", st_pass, st_total);
    return st_pass == st_total ? 0 : 1;
}
#endif
