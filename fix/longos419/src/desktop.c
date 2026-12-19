#include "desktop.h"
#include "version.h"
#include "types.h"
#include "memory.h"
#include "sched.h"
#include "vfs.h"
#include "fs.h"
#include "shell.h"
#include "input_dev.h"
#include "mouse.h"
#include "serial.h"
#include "power.h"
#include "acpi.h"
#include "rtc.h"
#include "net.h"
#include "sha256.h"
#include "block.h"
#include "cpuinfo.h"
#include "hda.h"
#include "audio.h"
#include "ehci.h"
#include "bt.h"
#include "wifi.h"
#include "virtio_gpu.h"
#include "hpet.h"
#include "accounts.h"
#include "geph.h"
#include "fontm.h"   /* N4: gui_text2 true-type faces (pulls in ttf.h) */
#include "process.h"   /* N8: spawn_detached_path + process_path_of_tid */
#include "appreg.h"    /* N8: desktop icons enumerate the app registry */
extern bool xhci_summary(char *buf, u32 cap);
#include "klog.h"
#include "ime_service.h"   /* D2: system IME candidate overlay */

extern void console_text(u64, u64, const char *, u32);
extern void console_set_bg(u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);
extern void console_put_pixel(u64, u64, u32);
extern void console_blend_pixel(u64, u64, u32, int);   /* N4: gui_text2 alpha blit */
extern u64 console_width(void);
extern u64 console_height(void);
extern u32 console_bg(void);

/* built-in app modules (browser.c / store.c) */
extern const char *browser_title(void);
extern void browser_render(int x, int y, int w, int h);
extern void browser_tick(void);
extern void browser_click(int rx, int ry, int w, int h);
extern bool browser_key(u8 code, u8 mods);
extern void store_render(int x, int y, int w, int h);
extern void store_click(int rx, int ry, int w, int h);
extern bool store_key(u8 code, u8 mods);
extern void editor_render(int x, int y, int w, int h);
extern void editor_click(int rx, int ry, int w, int h);
extern void editor_set_path(const char *path);
extern bool editor_key(u8 code, u8 mods);
extern void browser_wheel(int dz);
extern void editor_wheel(int dz);
extern void ai_render(int x, int y, int w, int h);
extern void ai_click(int rx, int ry, int w, int h);
extern bool ai_key(u8 code, u8 mods);
extern void ai_wheel(int dz);
extern void ai_cfg_set(int field, const char *v);
extern const char *ai_cfg_get(int field);
/* user tty surface (process.c) */
extern void tty_render_full(void);
extern void tty_scroll(int delta);
extern void tty_set_view(int x, int y, int w, int rows);
extern void tty_set_visible(bool v);

#define BAR_BG    0x001b2634
#define BAR_FG    0xffffff
static u32 accent_cur = 0x0000c8c8;   /* theme accent (O13 Settings) */
static u32 title_cur  = 0x000e6b74;     /* theme active-title color */
#define ACCENT    accent_cur
#define FRAME     0x003e5064
#define TITLE_ACT title_cur
#define TITLE_INA 0x0027313d
#define PANEL     0x001f2d3d
#define PANEL_ACT 0x002c4258
#define DIM       0x009fb6c2
#define GOLD      0x00c8a028
#define SHADOW    0x000a0e13   /* P11: solid offset shade (no alpha in this renderer) */

/* ---------------- small string helpers ---------------- */
static u32 dec(char *d, u64 v) {
    char t[20]; u32 n = 0;
    do { t[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    for (u32 i = 0; i < n; i++) d[i] = t[n - 1 - i];
    return n;
}
static u32 cats(char *d, u32 n, const char *s) { while (*s) d[n++] = *s++; d[n] = 0; return n; }
static u32 catu(char *d, u32 n, u64 v) { n += dec(d + n, v); d[n] = 0; return n; }
static u32 catu2(char *b, u32 n, u64 v) { if (v < 10) b[n++] = '0'; return catu(b, n, v); }
static bool locked;                /* O22 state, defined in the lock block below */
static int unread;
static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
static void border(int x, int y, int w, int h, u32 c) {
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c);
    rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}
static void border_rounded(int x, int y, int w, int h, u32 c);   /* P11: fwd (window/lock rounded rings) */
static void wm_log(const char *msg) { serial_text("[WM] "); serial_text(msg); serial_text("\r\n"); }

/* ---------------- layout ---------------- */
static int scr_w(void) { return (int)console_width(); }
static int scr_h(void) { return (int)console_height(); }
static int task_y(void) { return scr_h() - 30; }
static void icon_rect(int i, int *x, int *y, int *w, int *h) {
    if (i < 4) { *x = scr_w() - 104; *y = 44 + i * 80; }
    else if (i < 7) { *x = scr_w() - 208; *y = 44 + (i - 4) * 80; }   /* second column: Browser, Store */
    else {   /* N8: registered apps, columns 3+ with 6 rows each */
        int k = i - 7;
        *x = scr_w() - 104 * (3 + k / 6);
        *y = 44 + (k % 6) * 80;
    }
    *w = 88; *h = 72;
}
/* N8: the icon strip is the registry: 7 built-ins (indices 0..6,
   hand-drawn glyphs below) followed by one icon per registered
   disk app. */
static int icon_count(void) {
    int n = appreg_count();
    return n > APPREG_MAX ? APPREG_MAX : n;
}
static void task_rect(int i, int *x, int *y, int *w, int *h) {
    *y = task_y() + 4; *h = 22;
    if (i == 0) { *x = 100; *w = 110; }
    else if (i == 1) { *x = 214; *w = 110; }
    else { *x = 328 + (i - 2) * 104; *w = 100; }
}
/* task items: 0 Terminal, 1 User Shell, 2 Files, 3 System, 4 Help */

/* ---------------- window state ---------------- */
enum { W_FILES = 0, W_SYSTEM = 1, W_HELP = 2, W_BROWSER = 3, W_STORE = 4, W_EDITOR = 5, W_SETTINGS = 6, W_TERM = 7, W_AI = 8, W_USER0 = 9, W_USER1 = 10, W_USER2 = 11, W_USER3 = 12, W_USER4 = 13, W_USER5 = 14, W_USER6 = 15, W_USER7 = 16, W_COUNT = 17 };   /* N4: user slots 2 -> 8 */
/* N4: extended event queue entry (gui_event_wait, syscall 84).
   type 3 = key (key = keycode, x = pressed 1/0, y = modifiers),
   type 4 = mouse (x/y = content coords, key = button bitmask),
   type 5 = close-request (all fields 0). Types 1/2 keep the legacy
   slots below and are only synthesized by wm_gui_event_pop. */
typedef struct { u32 type, x, y, key; } gui_ev_t;
typedef struct { int x, y, w, h, z; bool open, minimized; const char *title; const char *key;
                 int owner; bool ev_expose, ev_click; int ev_x, ev_y; char titlebuf[28];
                 int rx, ry, rw, rh; bool maxed; u32* canvas; int cw, ch;
                 gui_ev_t evq[16]; u8 evq_h, evq_t; bool ev_ext; } win_t;   /* o110: presented pixel surface (kernel-owned copy); N4: evq/ev_ext */
static win_t wins[W_COUNT];
static void evq_push(win_t* wn, u32 type, u32 x, u32 y, u32 key);        /* N4 (defined with the user-window API below) */
static void evq_push_mouse(win_t* wn, u32 x, u32 y, u32 btns, bool moved_only);
static bool wm_ready;
static int z_top;
static int active_win = -1;     /* overlay window with focus, -1 = none */
static int sel_icon = -1;       /* selected desktop icon (O18) */
static int di_icon = -1, di_x, di_y; static u64 di_tick;   /* icon double-click tracking */
static int drag_win = -1, drag_dx, drag_dy;
static bool menu_open;   /* start menu (O12b), drawn by render_menu */
static bool clock_seconds = true;   /* taskbar clock shows :SS (Settings can hide) */

/* ---------------- settings: themes + /SYS.CFG (O13) ---------------- */
static const struct { u32 accent, title; const char *name; } themes[4] = {
    { 0x0000c8c8, 0x000e6b74, "青" },
    { 0x00c8a028, 0x006e5410, "金" },
    { 0x0030c860, 0x00145a2c, "绿" },
    { 0x009060e0, 0x00402a6e, "紫" },
};
static int theme_idx;
static bool cfg_loaded;
/* Desktop backgrounds, persisted as bg=N in /SYS.CFG (O21 solids;
   wallpaper step: 6 solids + 3 procedural patterns, no image assets).
   console_bg() always holds the entry's base color - window
   interiors, terminal cells and settings self-refresh keep a solid
   fill; only the bare desktop is painted by bg_paint_rect(), which
   renders the patterns. Patterns are pure functions of absolute
   screen coordinates, so a partial repaint lands exactly on the
   full-screen image. */
#define BG_COUNT 9
#define BG_FIRST_PATTERN 6
static const u32 bg_colors[BG_COUNT] = {
    0x00101820, 0x00000000, 0x00242028, 0x00301028, 0x00121f16, 0x00220f14,
    0x00183048, 0x000a0e18, 0x000d1622
};
static const char *bg_names[BG_COUNT] = {
    "深蓝", "纯黑", "暖灰", "深紫", "墨绿", "深红", "暮光", "星野", "山峦"
};
static int bg_idx;

static u32 bg_lerp(u32 a, u32 b, int t, int span) {
    if (span <= 0) return b;
    if (t < 0) t = 0; else if (t > span) t = span;
    int ar = (int)((a >> 16) & 255), ag = (int)((a >> 8) & 255), ab = (int)(a & 255);
    int br = (int)((b >> 16) & 255), bgc = (int)((b >> 8) & 255), bb = (int)(b & 255);
    int r = ar + (br - ar) * t / span;
    int g = ag + (bgc - ag) * t / span;
    int bl = ab + (bb - ab) * t / span;
    return ((u32)r << 16) | ((u32)g << 8) | (u32)bl;
}
/* 暮光 Twilight: vertical three-stop gradient. */
static u32 twilight_at(int y) {
    int H = scr_h(); if (H <= 0) H = 1;
    int mid = H * 55 / 100;
    if (y < mid) return bg_lerp(0x00081024, 0x00183a5e, y, mid);
    return bg_lerp(0x00183a5e, 0x000e5a6e, y - mid, H - mid);
}
static const u8 bg_sin[256] = {
    128, 131, 134, 137, 140, 143, 146, 149, 152, 155, 158, 162, 165, 167, 170, 173,
    176, 179, 182, 185, 188, 190, 193, 196, 198, 201, 203, 206, 208, 211, 213, 215,
    218, 220, 222, 224, 226, 228, 230, 232, 234, 235, 237, 238, 240, 241, 243, 244,
    245, 246, 248, 249, 250, 250, 251, 252, 253, 253, 254, 254, 254, 255, 255, 255,
    255, 255, 255, 255, 254, 254, 254, 253, 253, 252, 251, 250, 250, 249, 248, 246,
    245, 244, 243, 241, 240, 238, 237, 235, 234, 232, 230, 228, 226, 224, 222, 220,
    218, 215, 213, 211, 208, 206, 203, 201, 198, 196, 193, 190, 188, 185, 182, 179,
    176, 173, 170, 167, 165, 162, 158, 155, 152, 149, 146, 143, 140, 137, 134, 131,
    128, 124, 121, 118, 115, 112, 109, 106, 103, 100, 97, 93, 90, 88, 85, 82,
    79, 76, 73, 70, 67, 65, 62, 59, 57, 54, 52, 49, 47, 44, 42, 40,
    37, 35, 33, 31, 29, 27, 25, 23, 21, 20, 18, 17, 15, 14, 12, 11,
    10, 9, 7, 6, 5, 5, 4, 3, 2, 2, 1, 1, 1, 0, 0, 0,
    0, 0, 0, 0, 1, 1, 1, 2, 2, 3, 4, 5, 5, 6, 7, 9,
    10, 11, 12, 14, 15, 17, 18, 20, 21, 23, 25, 27, 29, 31, 33, 35,
    37, 40, 42, 44, 47, 49, 52, 54, 57, 59, 62, 65, 67, 70, 73, 76,
    79, 82, 85, 88, 90, 93, 97, 100, 103, 106, 109, 112, 115, 118, 121, 124
};
/* 山峦 Hills: ridge height at column x (sum of two sines). */
static int bg_ridge(int x, int base, int amp, int sh1, int ph1, int sh2, int ph2) {
    int s = (int)bg_sin[((x >> sh1) + ph1) & 255] + (int)bg_sin[((x >> sh2) + ph2) & 255];
    return base + (s - 255) * amp / 255;
}
static void bg_seg(int xx, int r, int y, int h, u32 col) {
    if (r >= y + h) return;
    int t = r < y ? y : r;
    rect(xx, t, 1, y + h - t, col);
}
static void bg_paint_hills(int x, int y, int w, int h) {
    int H = scr_h();
    for (int yy = y; yy < y + h; yy++)
        rect(x, yy, w, 1, bg_lerp(0x000d1622, 0x001c3049, yy, H));
    int b1 = H * 58 / 100, b2 = H * 70 / 100, b3 = H * 82 / 100;
    int a1 = H / 30 + 8, a2 = H / 24 + 8, a3 = H / 20 + 8;
    for (int xx = x; xx < x + w; xx++) {
        bg_seg(xx, bg_ridge(xx, b1, a1, 3, 17, 5, 91), y, h, 0x001b2f47);
        bg_seg(xx, bg_ridge(xx, b2, a2, 2, 133, 4, 47), y, h, 0x00142630);
        bg_seg(xx, bg_ridge(xx, b3, a3, 2, 201, 3, 77), y, h, 0x000c1a14);
    }
}
/* 星野 Starfield: dark base, 64px grid, hashed star dots. */
static void bg_paint_stars(int x, int y, int w, int h) {
    rect(x, y, w, h, 0x000a0e18);
    for (int gx = (x + 63) / 64 * 64; gx < x + w; gx += 64) rect(gx, y, 1, h, 0x00162430);
    for (int gy = (y + 63) / 64 * 64; gy < y + h; gy += 64) rect(x, gy, w, 1, 0x00162430);
    for (int cyi = y / 97; cyi <= (y + h - 1) / 97; cyi++)
        for (int cxi = x / 113; cxi <= (x + w - 1) / 113; cxi++) {
            u32 hh = (u32)(cxi * 73856093) ^ (u32)(cyi * 19349663);
            int sx = cxi * 113 + (int)(hh % 89) + 8;
            int sy = cyi * 97 + (int)((hh >> 8) % 73) + 8;
            if (sx < x || sx >= x + w || sy < y || sy >= y + h) continue;
            if ((hh >> 16) % 7 == 0) { rect(sx - 1, sy, 3, 1, 0x00a8c8d8); rect(sx, sy - 1, 1, 3, 0x00a8c8d8); }
            else rect(sx, sy, 2, 2, (hh & 1) ? 0x00688898 : 0x00405868);
        }
}
/* Paint the bare-desktop background into a rect (screen coords). */
static void bg_paint_rect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > scr_w()) w = scr_w() - x;
    if (y + h > scr_h()) h = scr_h() - y;
    if (w <= 0 || h <= 0) return;
    if (bg_idx < BG_FIRST_PATTERN) { rect(x, y, w, h, bg_colors[bg_idx]); return; }
    if (bg_idx == 6) { for (int yy = y; yy < y + h; yy++) rect(x, yy, w, 1, twilight_at(yy)); }
    else if (bg_idx == 7) bg_paint_stars(x, y, w, h);
    else bg_paint_hills(x, y, w, h);
}
/* Miniature pattern preview for the Settings swatches (44x24). */
static void bg_swatch_preview(int sx, int sy, int idx) {
    if (idx == 6) {
        for (int r = 0; r < 24; r++) {
            u32 c = r < 13 ? bg_lerp(0x00081024, 0x00183a5e, r, 13)
                           : bg_lerp(0x00183a5e, 0x000e5a6e, r - 13, 11);
            rect(sx, sy + r, 44, 1, c);
        }
    } else if (idx == 7) {
        rect(sx, sy, 44, 24, 0x000a0e18);
        rect(sx + 14, sy, 1, 24, 0x00162430); rect(sx + 30, sy, 1, 24, 0x00162430);
        rect(sx, sy + 8, 44, 1, 0x00162430); rect(sx, sy + 17, 44, 1, 0x00162430);
        rect(sx + 6, sy + 4, 2, 2, 0x00688898); rect(sx + 22, sy + 12, 2, 2, 0x00a8c8d8);
        rect(sx + 36, sy + 19, 2, 2, 0x00405868);
    } else {
        for (int r = 0; r < 24; r++) rect(sx, sy + r, 44, 1, bg_lerp(0x000d1622, 0x001c3049, r, 24));
        for (int px = 0; px < 44; px += 2) {
            int r1 = 12 + (int)bg_sin[(px * 3 + 40) & 255] / 32;
            rect(sx + px, sy + r1, 2, 24 - r1, 0x001b2f47);
            int r2 = 17 + (int)bg_sin[(px * 2 + 150) & 255] / 42;
            rect(sx + px, sy + r2, 2, 24 - r2, 0x000c1a14);
        }
    }
}
/* Boot authentication data (O23; logic lives with the lock block) */
static char pin_hash[65];
static char pin_salt[9];
static bool pin_set;
static char pin_try[9];
static int pin_try_len;
static bool auth_fail;
static bool pp_open;
static int pp_mode;              /* 1=set new, 2=verify current, 3=set after verify */
static char pp_buf[9];
static int pp_len;
static int sigpol;               /* O24: 0=allow unsigned apps, 1=signed only (sigpol= in /SYS.CFG) */
static int settings_page;          /* O26/O28: 0 外观 1 显示 2 网络 3 声音 4 通知 5 存储 6 应用 7 输入 8 安全 9 用户 10 时间 11 关于 */
/* O26 settings state, all persisted in /SYS.CFG */
static int dnd_on;                 /* do-not-disturb: toasts suppressed, history kept */
static int alock_min;              /* auto-lock after N idle minutes: 0=off,1,5,15 */
static int hour24 = 1;             /* clock format */
static char cfg_user[24] = "Lilong";   /* display name: lock screen + launcher */
static u64 last_activity;          /* rtc_epoch of last key/mouse activity */
static char hist_text[8][48];      /* notification history (newest last) */
static int hist_hh[8], hist_mm[8];
static bool sysmon_log;   /* O27: System Monitor shows the kernel log tail */
static int hist_n;
static void hist_push(const char *t, int hh, int mm) {
    if (hist_n == 8) {   /* full: drop the oldest */
        for (int k = 0; k < 7; k++) {
            for (int j = 0; j < 48; j++) hist_text[k][j] = hist_text[k + 1][j];
            hist_hh[k] = hist_hh[k + 1]; hist_mm[k] = hist_mm[k + 1];
        }
        hist_n = 7;
    }
    u32 n = 0; while (t[n] && n < 47) { hist_text[hist_n][n] = t[n]; n++; }
    hist_text[hist_n][n] = 0; hist_hh[hist_n] = hh; hist_mm[hist_n] = mm; hist_n++;
}
static bool prm_open;
static int prm_kind;             /* O26: 0 = file rename (O20), 1 = user name */
static char acct_f_email[48], acct_f_host[64], acct_f_user[48], acct_f_pass[48]; static u16 acct_f_port;   /* O32: account form chain (kinds 2..6) */
static char geph_f_key[48];   /* O53: Geph secret-key form (kind 9, single masked step) */
static char prm_buf[192];   /* AI milestone: was 48, AI endpoint URLs/keys run longer */
static int prm_len;
static char prm_old[64];
static int tset_y, tset_mo, tset_d;   /* O35: date held between the two time-set steps */
static bool parse_ip4(const char *t, u32 *out) {
    u32 parts[4]; int pi = 0; u32 v = 0; bool dig = false;
    for (u32 i = 0; ; i++) {
        char c = t[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (u32)(c - '0'); if (v > 255) return false; dig = true; }
        else if (c == '.' || c == 0) {
            if (!dig || pi > 3) return false;
            parts[pi++] = v; v = 0; dig = false;
            if (c == 0) break;
        } else return false;
    }
    if (pi != 4) return false;
    *out = (parts[0]) | (parts[1] << 8) | (parts[2] << 16) | (parts[3] << 24);
    return true;
}
/* O26: shared clock formatter honoring the 24h setting. In 12h mode
   the caller decides about seconds (the taskbar drops them to fit). */
static void fmt_clock(char *b, int hh, int mi, int ss, bool want_sec) {
    u32 n = 0;
    if (hour24) { n = catu2(b, n, (u64)hh); }
    else { int h12 = hh % 12; if (h12 == 0) h12 = 12; n = catu(b, n, (u64)h12); }
    b[n++] = ':'; n = catu2(b, n, (u64)mi);
    if (want_sec) { b[n++] = ':'; n = catu2(b, n, (u64)ss); }
    if (!hour24) { b[n++] = ' '; b[n++] = hh >= 12 ? 'P' : 'A'; b[n++] = 'M'; }
    b[n] = 0;
}
static int cfg_val(const char *buf, const char *key) {
    u32 klen = 0; while (key[klen]) klen++;
    for (u32 i = 0; buf[i]; i++) {
        if (i && buf[i - 1] != '\n') continue;
        u32 k = 0; while (k < klen && buf[i + k] == key[k]) k++;
        if (k == klen && buf[i + k] == '=') {
            int v = 0; bool any = false;
            for (u32 j = i + k + 1; buf[j] >= '0' && buf[j] <= '9'; j++) { v = v * 10 + (buf[j] - '0'); any = true; }
            return any ? v : -1;
        }
    }
    return -1;
}
/* Returns true once /SYS.CFG was actually read. The boot mounts the
   ESP first and the data volume takes over the root afterwards, so a
   failed read must not latch: render_all retries until it succeeds. */
static bool cfg_str(const char *buf, const char *key, char *out, u32 cap) {
    u32 klen = 0; while (key[klen]) klen++;
    for (u32 i = 0; buf[i]; i++) {
        if (i && buf[i - 1] != '\n') continue;
        u32 k = 0; while (k < klen && buf[i + k] == key[k]) k++;
        if (k == klen && buf[i + k] == '=') {
            u32 n = 0;
            for (u32 j = i + k + 1; buf[j] && buf[j] != '\n' && n + 1 < cap; j++) out[n++] = buf[j];
            out[n] = 0;
            return n > 0;
        }
    }
    return false;
}
static bool cfg_load(void) {
    /* Read through the vfs layer (like cfg_save writes): fs_read_file
       does not take the "/SYS.CFG" path form. */
    char buf[384];
    int fd = vfs_open("/SYS.CFG", VFS_O_RDONLY, 0);
    if (fd < 0) return false;
    long n = vfs_read(fd, buf, sizeof(buf) - 1);
    vfs_close(fd);
    if (n < 0) return false;
    buf[n] = 0;
    int t = cfg_val(buf, "theme");
    if (t >= 0 && t < 4) { theme_idx = t; accent_cur = themes[t].accent; title_cur = themes[t].title; }
    int s = cfg_val(buf, "seconds");
    if (s == 0) clock_seconds = false;
    if (s == 1) clock_seconds = true;
    int bgv = cfg_val(buf, "bg");
    if (bgv >= 0 && bgv < BG_COUNT) { bg_idx = bgv; console_set_bg(bg_colors[bgv]); }
    if (cfg_str(buf, "salt", pin_salt, sizeof(pin_salt)) && cfg_str(buf, "pin", pin_hash, sizeof(pin_hash)))
        pin_set = true;
    int sp = cfg_val(buf, "sigpol");
    if (sp == 0 || sp == 1) sigpol = sp;
    int dn = cfg_val(buf, "dnd");
    if (dn == 0 || dn == 1) dnd_on = dn;
    int ms = cfg_val(buf, "mspeed");
    if (ms >= 0 && ms <= 2) mouse_set_speed(ms);
    int al = cfg_val(buf, "alock");
    if (al == 0 || al == 1 || al == 5 || al == 15) alock_min = al;
    int vv = cfg_val(buf, "vol");
    if (vv >= 0 && vv <= 100) audio_set_volume(vv);
    int h24 = cfg_val(buf, "h24");
    if (h24 == 0 || h24 == 1) hour24 = h24;
    if (cfg_str(buf, "user", cfg_user, sizeof(cfg_user))) { /* display name */ }
    char dnsb[20];
    if (cfg_str(buf, "dns", dnsb, sizeof(dnsb))) { u32 ip; if (parse_ip4(dnsb, &ip)) net_set_dns(ip); }
    return true;
}
static void cfg_save(void) {
    char buf[384]; u32 n = 0;
    n = cats(buf, n, "theme="); n = catu(buf, n, (u64)theme_idx);
    n = cats(buf, n, "\nseconds="); n = catu(buf, n, clock_seconds ? 1 : 0);
    n = cats(buf, n, "\nbg="); n = catu(buf, n, (u64)bg_idx);
    if (pin_set) {
        n = cats(buf, n, "\nsalt="); n = cats(buf, n, pin_salt);
        n = cats(buf, n, "\npin="); n = cats(buf, n, pin_hash);
    }
    n = cats(buf, n, "\nsigpol="); n = catu(buf, n, (u64)sigpol);
    n = cats(buf, n, "\ndnd="); n = catu(buf, n, (u64)dnd_on);
    n = cats(buf, n, "\nmspeed="); n = catu(buf, n, (u64)mouse_get_speed());
    n = cats(buf, n, "\nalock="); n = catu(buf, n, (u64)alock_min);
    n = cats(buf, n, "\nh24="); n = catu(buf, n, (u64)hour24);
    n = cats(buf, n, "\nvol="); n = catu(buf, n, (u64)audio_volume());
    { char ipb[20]; net_format_ip(net_dns_server(), ipb); n = cats(buf, n, "\ndns="); n = cats(buf, n, ipb); }
    n = cats(buf, n, "\nuser="); n = cats(buf, n, cfg_user);
    n = cats(buf, n, "\n");
    int fd = vfs_open("/SYS.CFG", VFS_O_CREAT | VFS_O_TRUNC | VFS_O_WRONLY, 0644);
    if (fd < 0) return;   /* read-only volume: setting lasts the session */
    vfs_write(fd, buf, n);
    vfs_close(fd);
}
/* Wallpaper step: pick a background - set the base color, persist,
   and repaint the whole bare desktop at once (render_all alone only
   repaints chrome, so without this the old background would linger
   around the Settings window until something moved over it). */
static void bg_choose(int i) {
    bg_idx = i;
    console_set_bg(bg_colors[i]);
    cfg_save();
    bg_paint_rect(0, 26, scr_w(), task_y() - 26);
    wm_log("bg set");
}
/* O24: the store asks the desktop (owner of /SYS.CFG) whether
   unsigned packages are refused. */
bool wm_sig_required(void) { return sigpol == 1; }
static bool files_entry(const char *path, u32 want, char *name, u64 *size, bool *isdir);   /* O26: defined with the Files window below */

static void settings_content(win_t *wn) {
    int ox = wn->x, oy = wn->y + 24;      /* click-space origin */
    static const char *pages[15] = { "外观", "显示", "网络", "声音", "通知", "存储", "应用", "输入", "安全", "用户", "时间", "关于", "蓝牙", "Wi-Fi", "账户" };
    for (int i = 0; i < 15; i++) {
        int iy = oy + 10 + i * 29;
        if (i == settings_page) { rect(ox + 8, iy, 100, 25, PANEL_ACT); rect(ox + 8, iy, 3, 25, ACCENT); }
        txt(ox + 20, iy + 5, pages[i], i == settings_page ? BAR_FG : DIM);
    }
    rect(ox + 116, oy + 10, 1, wn->h - 44, FRAME);
    int cx = ox + 124, cy = oy;
    char b[128]; u32 n;
    if (settings_page == 0) {                     /* 外观 Appearance */
        txt(cx, cy + 12, "主题 Theme", GOLD);
        for (int i = 0; i < 4; i++) {
            int sx = cx + i * 56;
            rect(sx, cy + 40, 44, 26, themes[i].accent);
            if (i == theme_idx) border(sx - 2, cy + 38, 48, 30, GOLD);
            else border(sx, cy + 40, 44, 26, FRAME);
            txt(sx + 14, cy + 72, themes[i].name, BAR_FG);
        }
        txt(cx, cy + 102, "时钟 Clock", GOLD);
        border(cx, cy + 126, 14, 14, FRAME);
        if (clock_seconds) rect(cx + 3, cy + 129, 8, 8, ACCENT);
        txt(cx + 22, cy + 126, "显示秒 Show seconds", BAR_FG);
        txt(cx, cy + 168, "设置保存在 /SYS.CFG", DIM);
        txt(cx, cy + 186, "Applies to frames, taskbar, start menu.", DIM);
        txt(cx, cy + 216, "安全选项 (PIN / 签名 / 自动锁屏) 在 安全 页。", DIM);
    } else if (settings_page == 1) {              /* 显示 Display */
        txt(cx, cy + 12, "分辨率 Resolution", GOLD);
        n = 0; n = catu(b, n, (u64)scr_w()); n = cats(b, n, " x "); n = catu(b, n, (u64)scr_h());
        n = cats(b, n, "  ·  GOP framebuffer");
        txt(cx, cy + 36, b, BAR_FG);
        txt(cx, cy + 76, "桌面背景 Background", GOLD);
        for (int i = 0; i < 6; i++) {
            int sx = cx + i * 56;
            rect(sx, cy + 100, 44, 24, bg_colors[i]);
            if (i == bg_idx) border(sx - 2, cy + 98, 48, 28, GOLD);
            else border(sx, cy + 100, 44, 24, FRAME);
            txt(sx + 6, cy + 128, bg_names[i], BAR_FG);
        }
        txt(cx, cy + 152, "图案壁纸 Wallpaper", GOLD);
        for (int i = BG_FIRST_PATTERN; i < BG_COUNT; i++) {
            int sx = cx + (i - BG_FIRST_PATTERN) * 56;
            bg_swatch_preview(sx, cy + 176, i);
            if (i == bg_idx) border(sx - 2, cy + 174, 48, 28, GOLD);
            else border(sx, cy + 176, 44, 24, FRAME);
            txt(sx + 6, cy + 204, bg_names[i], BAR_FG);
        }
        txt(cx, cy + 232, "背景保存在 /SYS.CFG, 选中立即生效, 重启保持。", DIM);
        txt(cx, cy + 250, "Wallpapers are generated patterns (no image files).", DIM);
    } else if (settings_page == 2) {              /* 网络 Network */
        char ip[20];
        txt(cx, cy + 16, "IP 地址", GOLD);
        net_format_ip(net_my_ip(), ip); txt(cx + 110, cy + 16, ip, BAR_FG);
        txt(cx, cy + 44, "网关 Gateway", GOLD);
        net_format_ip(net_gateway(), ip); txt(cx + 110, cy + 44, ip, BAR_FG);
        txt(cx, cy + 72, "DNS", GOLD);
        net_format_ip(net_dns_server(), ip); txt(cx + 110, cy + 72, ip, BAR_FG);
        txt(cx, cy + 100, "状态 Status", GOLD);
        txt(cx + 110, cy + 100, net_my_ip() ? "已连接 (TCP/IP)" : "未就绪", BAR_FG);
        txt(cx, cy + 128, "网卡 NIC", GOLD);
        txt(cx + 110, cy + 128, net_kind(), BAR_FG);
        txt(cx, cy + 168, "点击 DNS 行切换预设服务器, 立即生效并保存。", DIM);
        txt(cx, cy + 188, "地址由 DHCP 自动获取 (无应答时回落静态地址)。", DIM);
        /* O52: Geph section */
        txt(cx, cy + 222, "Geph 代理", GOLD);
        geph_config_load();
        int gst = geph_status();
        border(cx, cy + 248, 14, 14, FRAME);
        if (gst == GEPH_STARTING || gst == GEPH_ON) rect(cx + 3, cy + 251, 8, 8, ACCENT);
        txt(cx + 22, cy + 248, "启用 Geph (SOCKS5 127.0.0.1:9909)", BAR_FG);
        txt(cx + 380, cy + 248, gst == GEPH_ON ? "已连接" : gst == GEPH_STARTING ? "启动中" : gst == GEPH_EXITED ? "已退出" : "未启动", gst == GEPH_ON ? GOLD : BAR_FG);
        n = 0; n = cats(b, n, "密匙 Key: "); n = cats(b, n, geph_configured() ? "已设置 (不显示)" : "未设置");
        txt(cx, cy + 276, b, BAR_FG);
        border(cx, cy + 298, 200, 26, FRAME);
        txt(cx + 16, cy + 304, "设置密匙 Secret key", BAR_FG);
        if (!geph_binary_present())
            txt(cx, cy + 340, "未找到 /GEPH.BIN, 请先放入数据卷根目录。", BAR_FG);
        else
            txt(cx, cy + 340, "凭据明文存于本机数据卷 /GEPH.CFG; 开关即时生效。", DIM);
    } else if (settings_page == 3) {              /* 声音 Sound (O28) */
        n = 0; n = cats(b, n, "声卡 Audio: ");
        n = cats(b, n, audio_present() ? audio_name() : "未检测到 (no device)"); if (audio_present()) n = cats(b, n, " 就绪 (ready)");
        txt(cx, cy + 16, b, BAR_FG);
        n = 0; n = cats(b, n, "输出音量 Volume: "); n = catu(b, n, (u64)audio_volume()); n = cats(b, n, " %");
        txt(cx, cy + 52, b, BAR_FG);
        border(cx, cy + 76, 200, 10, FRAME);
        if (audio_volume() > 0) rect(cx + 2, cy + 78, (u32)(audio_volume() * 196 / 100), 6, ACCENT);
        txt(cx, cy + 104, "点按音量行循环切换 0 / 25 / 50 / 75 / 100", DIM);
        border(cx, cy + 140, 150, 26, FRAME);
        txt(cx + 16, cy + 146, "播放测试音 Test", BAR_FG);
        txt(cx, cy + 190, "驱动 Intel HDA (ICH9); 播放 48kHz 立体声 PCM。", DIM);
        txt(cx, cy + 208, "音量保存在 /SYS.CFG 的 vol= 键。", DIM);
    } else if (settings_page == 4) {              /* 通知 Notifications (O26) */
        txt(cx, cy + 12, "通知 Notifications", GOLD);
        border(cx, cy + 40, 14, 14, FRAME);
        if (dnd_on) rect(cx + 3, cy + 43, 8, 8, ACCENT);
        txt(cx + 22, cy + 40, "勿扰模式 Do Not Disturb", BAR_FG);
        txt(cx, cy + 64, "开启时不弹出横幅, 仍记入历史并计入未读。", DIM);
        txt(cx, cy + 96, "历史记录 History", GOLD);
        if (hist_n == 0) txt(cx, cy + 120, "暂无通知", DIM);
        for (int i = 0; i < hist_n; i++) {
            int yy2 = cy + 120 + i * 22;
            n = 0; n = catu2(b, n, (u64)hist_hh[i]); b[n++] = ':'; n = catu2(b, n, (u64)hist_mm[i]); b[n] = 0;
            txt(cx, yy2, b, DIM);
            txt(cx + 52, yy2, hist_text[i], BAR_FG);
        }
        border(cx, cy + 308, 120, 24, FRAME);
        txt(cx + 14, cy + 312, "清空历史 Clear", BAR_FG);
    } else if (settings_page == 5) {              /* 存储 Storage (O26) */
        txt(cx, cy + 12, "存储 Storage", GOLD);
        u32 dcnt = block_count();
        for (u32 i = 0; i < dcnt && i < 6; i++) {
            const block_device_t *bd = block_get(i);
            int yy2 = cy + 44 + (int)i * 26;
            n = 0; n = cats(b, n, "磁盘 Disk "); n = catu(b, n, (u64)i);
            txt(cx, yy2, b, BAR_FG);
            n = 0; n = catu(b, n, (bd->block_count * bd->block_size) >> 20); n = cats(b, n, " MB");
            if (fs_is_mounted() && bd->id == fs_mounted_disk_id()) n = cats(b, n, "  · 系统卷");
            txt(cx + 120, yy2, b, DIM);
        }
        if (fs_is_mounted()) {
            const fs_info_t *fi = fs_info();
            n = 0; n = cats(b, n, "根卷 Root: "); n = cats(b, n, fs_type());
            n = cats(b, n, "  ·  共 "); n = catu(b, n, fi->total_bytes >> 20); n = cats(b, n, " MB");
            txt(cx, cy + 44 + (int)(dcnt < 6 ? dcnt : 6) * 26 + 10, b, BAR_FG);
        }
        txt(cx, cy + 316, "ESP 启动盘只读; 系统卷 FAT32+WAL 可读写。", DIM);
    } else if (settings_page == 6) {              /* 应用 Apps (O26) */
        txt(cx, cy + 12, "应用 Apps", GOLD);
        txt(cx, cy + 36, "根目录已安装程序 (.ELF):", DIM);
        int row = 0;
        for (u32 i = 0; i < 64 && row < 10; i++) {
            char nm[64]; u64 fsz = 0; bool isdir = false;
            if (!files_entry("/", i, nm, &fsz, &isdir)) break;
            if (isdir) continue;
            u32 L = 0; while (nm[L]) L++;
            if (L < 5 || nm[L-4] != '.' || nm[L-3] != 'E' || nm[L-2] != 'L' || nm[L-1] != 'F') continue;
            txt(cx, cy + 62 + row * 22, nm, BAR_FG);
            n = 0; n = catu(b, n, (fsz + 1023) >> 10); n = cats(b, n, " KB");
            txt(cx + 220, cy + 62 + row * 22, b, DIM);
            row++;
        }
        if (row == 0) txt(cx, cy + 62, "无", DIM);
        n = 0; n = cats(b, n, "签名策略 (安全页设置): ");
        n = cats(b, n, wm_sig_required() ? "仅限已签" : "允许无签");
        txt(cx, cy + 316, b, DIM);
    } else if (settings_page == 7) {              /* 输入 Input (O26) */
        txt(cx, cy + 12, "输入 Input", GOLD);
        txt(cx, cy + 40, "鼠标速度 Pointer speed", GOLD);
        static const char *spd[3] = { "低", "中", "高" };
        for (int i = 0; i < 3; i++) {
            int sx = cx + i * 64;
            if (mouse_get_speed() == i) rect(sx, cy + 64, 56, 26, ACCENT);
            else { rect(sx, cy + 64, 56, 26, PANEL_ACT); border(sx, cy + 64, 56, 26, FRAME); }
            txt(sx + 20, cy + 69, spd[i], BAR_FG);
        }
        txt(cx, cy + 106, "立即生效, 保存在 /SYS.CFG。", DIM);
        txt(cx, cy + 148, "键盘 Keyboard", GOLD);
        txt(cx, cy + 172, "拼音输入法: 编辑器内按 Ctrl+Space 开关", BAR_FG);
        txt(cx, cy + 192, "候选含词组联想（编辑器/AI 内可用）。", DIM);
    } else if (settings_page == 8) {              /* 安全 Security (O26: PIN/签名迁入 + 自动锁屏) */
        txt(cx, cy + 12, "安全 Security", GOLD);
        txt(cx, cy + 44, "锁屏 Lock", GOLD);
        n = 0; n = cats(b, n, "自动锁屏 Auto-lock: ");
        n = cats(b, n, alock_min == 0 ? "关 (点击切换)" : alock_min == 1 ? "1 分钟 (点击切换)" : alock_min == 5 ? "5 分钟 (点击切换)" : "15 分钟 (点击切换)");
        txt(cx, cy + 68, b, BAR_FG);
        txt(cx, cy + 92, "无鼠标 / 键盘活动超过时限后回到锁屏。", DIM);
        txt(cx, cy + 216, "验证与策略 Verification", GOLD);
        txt(cx, cy + 240, pin_set ? "开机 PIN: 已设置 (点击修改)" : "开机 PIN: 未设置 (点击设置)", BAR_FG);
        txt(cx, cy + 264, sigpol ? "应用签名 Signature: 仅限已签 (点击切换)" : "应用签名 Signature: 允许无签 (点击切换)", BAR_FG);
        txt(cx, cy + 300, "PIN 与策略存于可写卷 /SYS.CFG, 为防误触级别。", DIM);
    } else if (settings_page == 9) {              /* 用户 User (O26) */
        txt(cx, cy + 12, "用户 User", GOLD);
        rect(cx, cy + 44, 48, 48, ACCENT);
        { char ini[2]; ini[0] = cfg_user[0] ? cfg_user[0] : 'L'; ini[1] = 0; txt(cx + 20, cy + 58, ini, BAR_FG); }
        txt(cx + 64, cy + 58, cfg_user, BAR_FG);
        n = 0; n = cats(b, n, "用户名 User name: "); n = cats(b, n, cfg_user); n = cats(b, n, " (点击修改)");
        txt(cx, cy + 116, b, BAR_FG);
        txt(cx, cy + 148, "显示于锁屏与开始菜单; 字母 / 数字 / 空格, 最长 16。", DIM);
    } else if (settings_page == 10) {             /* 时间 Time (O26) */
        txt(cx, cy + 12, "日期与时间 Date & Time", GOLD);
        int yy, mo, dd, hh, mi, ss;
        rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
        n = 0; n = catu(b, n, (u64)yy); b[n++] = '-'; n = catu2(b, n, (u64)mo); b[n++] = '-'; n = catu2(b, n, (u64)dd);
        b[n] = 0; txt(cx, cy + 44, b, BAR_FG);
        char tb[32]; fmt_clock(tb, hh, mi, ss, true);
        txt(cx, cy + 68, tb, BAR_FG);
        border(cx, cy + 104, 14, 14, FRAME);
        if (hour24) rect(cx + 3, cy + 107, 8, 8, ACCENT);
        txt(cx + 22, cy + 104, "24 小时制 24-hour clock", BAR_FG);
        border(cx, cy + 140, 170, 26, FRAME);
        txt(cx + 30, cy + 146, "设置时间 Set time", BAR_FG);
        txt(cx, cy + 182, "设置写入 RTC 芯片, 重启后保持; 12 小时制时任务栏不显示秒。", DIM);
    } else if (settings_page == 14) {             /* 账户 Accounts (O32) */
        txt(cx, cy + 12, "账户 Accounts", GOLD);
        accounts_load();
        if (!g_account.configured) {
            txt(cx, cy + 44, "尚未添加账户 No account yet", BAR_FG);
            border(cx, cy + 76, 150, 26, FRAME);
            txt(cx + 30, cy + 82, "添加账户 Add", BAR_FG);
            txt(cx, cy + 130, "添加后可验证 IMAP 登录 (明文 143 端口)。", DIM);
        } else {
            n = 0; n = cats(b, n, "邮箱 Email: "); n = cats(b, n, g_account.email);
            txt(cx, cy + 44, b, BAR_FG);
            n = 0; n = cats(b, n, "服务器 Server: "); n = cats(b, n, g_account.host);
            n = cats(b, n, ":"); n = catu(b, n, (u64)g_account.port);
            txt(cx, cy + 68, b, BAR_FG);
            n = 0; n = cats(b, n, "用户 User: "); n = cats(b, n, g_account.user);
            txt(cx, cy + 92, b, BAR_FG);
            border(cx, cy + 126, 150, 26, FRAME);
            txt(cx + 22, cy + 132, "验证连接 Verify", BAR_FG);
            border(cx + 160, cy + 126, 150, 26, FRAME);
            txt(cx + 190, cy + 132, "编辑账户 Edit", BAR_FG);
            border(cx, cy + 162, 150, 26, FRAME);
            txt(cx + 30, cy + 168, "清除账户 Clear", BAR_FG);
            if (acct_last_done) {
                if (acct_last_ok) {
                    n = 0; n = cats(b, n, "上次验证: 成功, 收件箱 "); n = catu(b, n, (u64)acct_last_exists); n = cats(b, n, " 封");
                    txt(cx, cy + 214, b, GOLD);
                } else {
                    n = 0; n = cats(b, n, "上次验证: 失败 ("); n = cats(b, n, acct_last_err); n = cats(b, n, ")");
                    txt(cx, cy + 214, b, BAR_FG);
                }
            }
        }
        txt(cx, cy + 400, "无 TLS: 仅明文 IMAP; 密码明文存于本机数据卷。", DIM);
    } else if (settings_page == 13) {             /* Wi-Fi (O31) */
        txt(cx, cy + 12, "Wi-Fi 无线网络", GOLD);
        int wst = wifi_state();
        if (wst == WIFI_ABSENT) {
            txt(cx, cy + 44, "未检测到无线网卡 No wireless adapter", BAR_FG);
            txt(cx, cy + 72, "本机只有有线网卡; Wi-Fi 子系统已就绪, 待驱动。", DIM);
        } else if (wst == WIFI_UNSUPPORTED) {
            char db[64]; wifi_device_str(db, sizeof db);
            txt(cx, cy + 44, "检测到无线网卡 (驱动未就绪):", BAR_FG);
            txt(cx, cy + 68, db, BAR_FG);
        } else {
            n = 0; n = cats(b, n, "状态 State: "); n = cats(b, n, wifi_state_name());
            txt(cx, cy + 44, b, BAR_FG);
        }
        border(cx, cy + 100, 150, 26, FRAME);
        txt(cx + 38, cy + 106, "扫描 Scan", BAR_FG);
        if (wst == WIFI_SCANNING) {
            txt(cx, cy + 146, "扫描中... scanning", GOLD);
        } else {
            wifi_net_t nets[8];
            int cnt = wifi_results(nets, 8);
            if (cnt >= 0) {
                n = 0; n = cats(b, n, "网络 Networks: "); n = catu(b, n, (u64)cnt);
                txt(cx, cy + 146, b, BAR_FG);
                for (int i = 0; i < cnt && i < 8; i++) {
                    n = 0; n = cats(b, n, nets[i].ssid);
                    n = cats(b, n, "  ch"); n = catu(b, n, (u64)nets[i].channel);
                    n = cats(b, n, "  "); n = catu(b, n, (u64)(nets[i].rssi_dbm < 0 ? -(u64)nets[i].rssi_dbm : 0));
                    n = cats(b, n, " dBm");
                    n = cats(b, n, nets[i].security ? "  WPA" : "  open");
                    txt(cx, cy + 172 + i * 20, b, BAR_FG);
                }
            }
        }
        txt(cx, cy + 356, "真机芯片驱动待选型; 无驱动时不显示任何网络。", DIM);
    } else if (settings_page == 12) {             /* 蓝牙 Bluetooth (O30) */
        txt(cx, cy + 12, "蓝牙 Bluetooth", GOLD);
        if (!bt_present()) {
            txt(cx, cy + 44, "未检测到适配器 No adapter found", BAR_FG);
            txt(cx, cy + 72, "需要 USB 蓝牙适配器 (USB HCI)。", DIM);
        } else {
            char ab[20]; bt_addr_str(ab);
            n = 0; n = cats(b, n, "适配器 Adapter: "); n = cats(b, n, ab);
            n = cats(b, n, "  ·  HCI "); n = catu(b, n, (u64)bt_hci_version());
            txt(cx, cy + 44, b, BAR_FG);
            border(cx, cy + 76, 150, 26, FRAME);
            txt(cx + 38, cy + 82, "扫描设备 Scan", BAR_FG);
            if (bt_scanning()) {
                txt(cx, cy + 122, "扫描中... scanning", GOLD);
            } else {
                n = 0; n = cats(b, n, "附近设备 Devices found: "); n = catu(b, n, (u64)bt_dev_count());
                txt(cx, cy + 122, b, BAR_FG);
            }
            for (u32 i = 0; i < bt_dev_count() && i < 8; i++) {
                char db[48]; bt_dev_str(i, db);
                txt(cx, cy + 148 + (int)i * 20, db, BAR_FG);
            }
            txt(cx, cy + 330, "经典蓝牙 BR/EDR 发现; 配对/连接不在本版范围。", DIM);
        }
    } else {                                      /* 关于 About */
        txt(cx, cy + 12, LONGOS_NAME " " LONGOS_VERSION, GOLD);
        txt(cx, cy + 38, "UEFI · x86-64 · 手搓内核 from scratch", BAR_FG);
        n = 0; n = cats(b, n, "内存 Memory: "); n = catu(b, n, pmm_total_pages() >> 8); n = cats(b, n, " MB");
        txt(cx, cy + 64, b, BAR_FG);
        n = 0; n = cats(b, n, "文件系统 FS: "); n = cats(b, n, fs_is_mounted() ? fs_type() : "none");
        txt(cx, cy + 86, b, BAR_FG);
        n = 0; n = cats(b, n, "网卡 NIC: "); n = cats(b, n, net_kind());
        n = cats(b, n, "  ·  磁盘 Disks: "); n = catu(b, n, (u64)block_count());
        txt(cx, cy + 108, b, BAR_FG);
        n = 0; n = cats(b, n, "CPU: "); n = cats(b, n, cpu_brand());
        txt(cx, cy + 130, b, BAR_FG);
        n = 0; n = cats(b, n, "运行时间 Uptime: "); n = catu(b, n, sched_ticks_count() / 100); n = cats(b, n, " s");
        txt(cx, cy + 152, b, BAR_FG);
        txt(cx, cy + 190, "抢占式多任务 · TCP/IP · 中文界面", DIM);
        txt(cx, cy + 208, "拼音输入法 · Ed25519 应用签名 · FAT32+WAL", DIM);
        txt(cx, cy + 240, "(c) 2026 Lilong · 与云霄共同打造", GOLD);
    }
}
/* Click in Settings, coords relative to (win x, win y + 24).
   Returns 1 when something changed (caller repaints). */
static int settings_click(int rx, int ry) {
    if (rx >= 8 && rx < 116 && ry >= 10 && ry < 450) {   /* sidebar: 15 pages, pitch 29 */
        int off = ry - 10;
        if (off % 29 < 25) {
            int pg = off / 29;
            if (pg != settings_page) {
                settings_page = pg;
                char b[24]; u32 n = 0; n = cats(b, n, "settings page "); n = catu(b, n, (u64)pg);
                wm_log(b);
                return 1;
            }
        }
        return 0;
    }
    if (settings_page == 14) {                        /* O32: Accounts */
        accounts_load();
        if (!g_account.configured) {
            if (ry >= 76 && ry < 102 && rx >= 124 && rx < 274) {   /* add */
                acct_f_email[0] = acct_f_host[0] = acct_f_user[0] = acct_f_pass[0] = 0; acct_f_port = 0;
                prm_kind = 2; prm_len = 0; prm_buf[0] = 0; prm_open = true;
                wm_log("account prompt"); return 1;
            }
            return 0;
        }
        if (ry >= 126 && ry < 152 && rx >= 124 && rx < 274) {      /* verify */
            accounts_verify(); wm_log(acct_last_ok ? "account verify ok" : "account verify fail"); return 1;
        }
        if (ry >= 126 && ry < 152 && rx >= 284 && rx < 434) {      /* edit */
            u32 z;
            z = 0; while (g_account.email[z] && z < 47) { acct_f_email[z] = g_account.email[z]; z++; } acct_f_email[z] = 0;
            z = 0; while (g_account.host[z] && z < 63) { acct_f_host[z] = g_account.host[z]; z++; } acct_f_host[z] = 0;
            z = 0; while (g_account.user[z] && z < 47) { acct_f_user[z] = g_account.user[z]; z++; } acct_f_user[z] = 0;
            z = 0; while (g_account.pass[z] && z < 47) { acct_f_pass[z] = g_account.pass[z]; z++; } acct_f_pass[z] = 0;
            acct_f_port = g_account.port;
            prm_kind = 2; prm_len = 0; while (acct_f_email[prm_len]) { prm_buf[prm_len] = acct_f_email[prm_len]; prm_len++; }
            prm_buf[prm_len] = 0; prm_open = true;
            wm_log("account prompt"); return 1;
        }
        if (ry >= 162 && ry < 188 && rx >= 124 && rx < 274) {      /* clear */
            accounts_clear(); wm_log("account cleared"); return 1;
        }
        return 0;
    }
    if (settings_page == 13) {                        /* O31: Wi-Fi */
        if (ry >= 100 && ry < 126 && rx >= 124 && rx < 274) {   /* scan button */
            if (wifi_scan()) { wm_log("wifi scan"); return 1; }
            wm_log("wifi scan unavailable"); return 1;
        }
        return 0;
    }
    if (settings_page == 12) {                        /* O30: Bluetooth */
        if (ry >= 76 && ry < 102 && rx >= 124 && rx < 274) {   /* scan button */
            if (bt_present() && bt_start_inquiry()) { wm_log("bt scan"); return 1; }
        }
        return 0;
    }
    if (settings_page == 0) {
        if (ry >= 40 && ry < 66) {                    /* theme swatches */
            for (int i = 0; i < 4; i++) {
                int sx = 124 + i * 56;
                if (rx >= sx && rx < sx + 44) {
                    theme_idx = i; accent_cur = themes[i].accent; title_cur = themes[i].title;
                    cfg_save(); wm_log("theme set"); return 1;
                }
            }
        }
        if (ry >= 126 && ry < 140 && rx >= 124 && rx < 330) {   /* seconds checkbox */
            clock_seconds = !clock_seconds; cfg_save(); wm_log("clock seconds"); return 1;
        }
    } else if (settings_page == 1) {
        if (ry >= 100 && ry < 124) {                  /* solid swatches */
            for (int i = 0; i < 6; i++) {
                int sx = 124 + i * 56;
                if (rx >= sx && rx < sx + 44) { bg_choose(i); return 1; }
            }
        }
        if (ry >= 176 && ry < 200) {                  /* pattern swatches */
            for (int i = BG_FIRST_PATTERN; i < BG_COUNT; i++) {
                int sx = 124 + (i - BG_FIRST_PATTERN) * 56;
                if (rx >= sx && rx < sx + 44) { bg_choose(i); return 1; }
            }
        }
    } else if (settings_page == 2) {
        if (ry >= 66 && ry < 92 && rx >= 124) {       /* O26: DNS preset cycle */
            static const char *presets[4] = { "10.0.2.3", "223.5.5.5", "8.8.8.8", "1.1.1.1" };
            char cur[20]; net_format_ip(net_dns_server(), cur);
            int idx = 0;
            for (int i = 0; i < 4; i++) { bool eq = true; for (int k = 0; ; k++) { if (cur[k] != presets[i][k]) { eq = false; break; } if (!cur[k]) break; } if (eq) { idx = i; break; } }
            const char *nx = presets[(idx + 1) % 4];
            u32 ip; if (parse_ip4(nx, &ip)) { net_set_dns(ip); cfg_save(); }
            char b[32]; u32 n = 0; n = cats(b, n, "dns "); n = cats(b, n, nx);
            wm_log(b);
            return 1;
        }
        if (ry >= 244 && ry < 268 && rx >= 124 && rx < 560) {   /* O52: Geph toggle */
            int gst = geph_status();
            if (gst == GEPH_OFF || gst == GEPH_EXITED) {
                if (!geph_configured()) {   /* no key yet: open the form first */
                    u32 z;
                    z = 0; while (geph_key()[z] && z < 47) { geph_f_key[z] = geph_key()[z]; z++; } geph_f_key[z] = 0;
                    prm_kind = 9; prm_len = 0; while (geph_f_key[prm_len]) { prm_buf[prm_len] = geph_f_key[prm_len]; prm_len++; }
                    prm_buf[prm_len] = 0; prm_open = true;
                    wm_log("geph prompt"); return 1;
                }
                wm_log(geph_start() ? "geph on" : "geph start failed");
            } else { geph_stop(); wm_log("geph off"); }
            return 1;
        }
        if (ry >= 298 && ry < 324 && rx >= 124 && rx < 324) {   /* O53: secret-key button */
            u32 z;
            z = 0; while (geph_key()[z] && z < 47) { geph_f_key[z] = geph_key()[z]; z++; } geph_f_key[z] = 0;
            prm_kind = 9; prm_len = 0; while (geph_f_key[prm_len]) { prm_buf[prm_len] = geph_f_key[prm_len]; prm_len++; }
            prm_buf[prm_len] = 0; prm_open = true;
            wm_log("geph prompt"); return 1;
        }
    } else if (settings_page == 3) {
        if (ry >= 44 && ry < 70 && rx >= 124) {       /* O28: volume cycle */
            int v = audio_volume();
            v = v >= 100 ? 0 : v + 25;
            audio_set_volume(v); cfg_save();
            char b[16]; u32 n = 0; n = cats(b, n, "volume "); n = catu(b, n, (u64)v);
            wm_log(b); return 1;
        }
        if (ry >= 140 && ry < 166 && rx >= 124 && rx < 274) {  /* O28: test tone */
            wm_log("sound test");
            audio_beep(880, 600);
            return 1;
        }
    } else if (settings_page == 4) {
        if (ry >= 40 && ry < 54 && rx >= 124 && rx < 400) {   /* DND checkbox */
            dnd_on = dnd_on ? 0 : 1; cfg_save();
            char b[16]; u32 n = 0; n = cats(b, n, "dnd "); n = catu(b, n, (u64)dnd_on);
            wm_log(b); return 1;
        }
        if (ry >= 308 && ry < 332 && rx >= 124 && rx < 244) { /* clear history */
            hist_n = 0; unread = 0;
            wm_log("notif history clear"); return 1;
        }
    } else if (settings_page == 7) {
        if (ry >= 64 && ry < 90) {                    /* mouse speed segments */
            for (int i = 0; i < 3; i++) {
                int sx = 124 + i * 64;
                if (rx >= sx && rx < sx + 56) {
                    mouse_set_speed(i); cfg_save();
                    char b[24]; u32 n = 0; n = cats(b, n, "mouse speed "); n = catu(b, n, (u64)i);
                    wm_log(b); return 1;
                }
            }
        }
    } else if (settings_page == 8) {
        if (ry >= 62 && ry < 86 && rx >= 124) {       /* O26: auto-lock cycle */
            alock_min = alock_min == 0 ? 1 : alock_min == 1 ? 5 : alock_min == 5 ? 15 : 0;
            cfg_save();
            char b[24]; u32 n = 0; n = cats(b, n, "autolock "); n = catu(b, n, (u64)alock_min);
            wm_log(b); return 1;
        }
        if (ry >= 234 && ry < 258 && rx >= 124) {   /* O23: PIN row */
            pp_open = true; pp_len = 0; pp_buf[0] = 0;
            pp_mode = pin_set ? 2 : 1;
            wm_log("pin prompt");
            return 1;
        }
        if (ry >= 258 && ry < 282 && rx >= 124) {   /* O24: signature policy row */
            sigpol = sigpol ? 0 : 1;
            cfg_save();
            char b[24]; u32 n = 0; n = cats(b, n, "sig policy "); n = catu(b, n, (u64)sigpol);
            wm_log(b);
            return 1;
        }
    } else if (settings_page == 9) {
        if (ry >= 110 && ry < 134 && rx >= 124) {     /* O26: user name prompt */
            prm_kind = 1;
            u32 n = 0; while (cfg_user[n] && n < 23) { prm_buf[n] = cfg_user[n]; n++; }
            prm_buf[n] = 0; prm_len = (int)n;
            prm_open = true;
            wm_log("user name prompt");
            return 1;
        }
    } else if (settings_page == 10) {
        if (ry >= 104 && ry < 118 && rx >= 124 && rx < 400) {  /* 24h checkbox */
            hour24 = hour24 ? 0 : 1; cfg_save();
            char b[16]; u32 n = 0; n = cats(b, n, "h24 "); n = catu(b, n, (u64)hour24);
            wm_log(b); return 1;
        }
        if (ry >= 140 && ry < 166 && rx >= 124 && rx < 294) {  /* O35: Set time */
            int yy, mo, dd, hh, mi, ss; rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
            prm_kind = 7; prm_len = 0;
            u32 v = (u32)yy; char rv[8]; int rl = 0;
            int vals[3]; vals[0] = mo; vals[1] = dd;   /* build YYYYMMDD digit by digit below */
            (void)vals;
            char digs[16]; int dn = 0;
            u32 yv = v; char yr[4]; int yl = 0;
            while (yv) { yr[yl++] = (char)('0' + yv % 10); yv /= 10; }
            while (yl < 4) yr[yl++] = '0';
            while (yl) digs[dn++] = yr[--yl];
            digs[dn++] = (char)('0' + mo / 10); digs[dn++] = (char)('0' + mo % 10);
            digs[dn++] = (char)('0' + dd / 10); digs[dn++] = (char)('0' + dd % 10);
            digs[dn] = 0;
            while (prm_buf[prm_len] = digs[prm_len]) prm_len++;
            prm_open = true;
            wm_log("time set prompt");
            return 1;
        }
    }
    return 0;
}

static void wm_init(void) {
    wins[W_FILES]  = (win_t){ 400, 110, 560, 300, 0, false, false, "Files - /", "files" };
    wins[W_SYSTEM] = (win_t){ 520, 170, 460, 308, 0, false, false, "System Monitor", "system" };
    wins[W_HELP]   = (win_t){ 300,  90, 620, 400, 0, false, false, "Help - Graphical Session", "help" };
    wins[W_BROWSER] = (win_t){ 110,  46, 840, 500, 0, false, false, "Browser", "browser" };
    wins[W_STORE]   = (win_t){ 190,  70, 720, 460, 0, false, false, "App Store", "store" };
    wins[W_EDITOR]  = (win_t){ 240,  90, 760, 480, 0, false, false, "Editor", "editor" };
    wins[W_SETTINGS] = (win_t){ 470, 190, 560, 496, 0, false, false, "Settings 设置", "settings" };
    wins[W_TERM] = (win_t){ 14, 368, 1252, 348, 0, true, false, "Terminal - user shell", "term" };
    wins[W_AI] = (win_t){ 330, 120, 760, 480, 0, false, false, "AI 助手", "ai" };
    for (int i = W_USER0; i < W_COUNT; i++) {
        wins[i] = (win_t){ 0, 0, 0, 0, 0, false, false, "", "userwin" };
        wins[i].owner = -1;
        wins[i].title = wins[i].titlebuf;
    }
    wm_ready = true;
}

/* ---------------- renderers ---------------- */
static void render_top(void) {
    int w = scr_w();
    rect(0, 0, w, 26, BAR_BG);
    rect(0, 26, w, 1, FRAME);
    txt(10, 5, LONGOS_NAME " " LONGOS_VERSION, BAR_FG);
    txt(120, 5, "|  graphical session   shell: tty0", DIM);
    /* terminal focus rail (kernel console vs user shell) */
    rect(0, 30, 4, 386, !kbd_user_focus() ? ACCENT : TITLE_INA);
    /* right-hand live status */
    char b[64]; u32 n = 0;
    n = cats(b, n, "up ");          n = catu(b, n, sched_ticks_count() / 100);
    n = cats(b, n, "s   free ");    n = catu(b, n, pmm_free_pages() >> 8);
    n = cats(b, n, " MB   threads "); n = catu(b, n, sched_thread_count());
    rect(w - 360, 0, 360, 26, BAR_BG);
    txt(w - 352, 5, b, BAR_FG);
}

/* Flat-icons step (2026-11-24, user rule): every app glyph in the
   system is drawn here, in one modern flat language - single-color
   solid silhouettes with negative-space detail, palette colors only
   (ACCENT theme accent, GOLD, PAPER, INK; PANEL punches detail).
   No outline rings, no skeuomorphic paper/pencil props, no
   off-palette colors, no text standing in for a pictogram. The
   desktop icon strip (render_icons) and the start-menu tiles
   (draw_tile_glyph) share this renderer, so a glyph changes
   everywhere at once. New icons MUST follow this language.
   Box: 40x28 at (gx, gy); app ids follow the start-menu order. */
static void glyph_disc(int gx, int gy, int d, u32 c) {
    /* filled disc of diameter d at (gx, gy) from horizontal bands */
    rect(gx + d / 4, gy, d / 2, d, c);
    rect(gx + d / 8, gy + d / 6, d * 3 / 4, d * 2 / 3, c);
    rect(gx, gy + d / 3, d, d / 3, c);
}
static void draw_app_glyph(int app, int gx, int gy) {
    if (app == 0 || app == 1) {   /* Terminal / User Shell: screen + chevron */
        u32 a = app == 0 ? ACCENT : GOLD;
        rect(gx + 2, gy + 2, 36, 24, 0x000a141c);
        rect(gx + 5, gy + 7, 3, 3, a); rect(gx + 8, gy + 10, 3, 3, a);
        rect(gx + 11, gy + 13, 3, 3, a); rect(gx + 8, gy + 16, 3, 3, a);
        rect(gx + 5, gy + 19, 3, 3, a);
        rect(gx + 18, gy + 17, 10, 3, app == 0 ? (u32)0x00e8f0f8 : GOLD);
    } else if (app == 2) {        /* Files: folder silhouette, one color */
        rect(gx + 3, gy + 5, 14, 5, GOLD);
        rect(gx + 3, gy + 10, 34, 15, GOLD);
    } else if (app == 3) {        /* System: rising bars */
        rect(gx + 3, gy + 16, 7, 9, ACCENT);
        rect(gx + 13, gy + 10, 7, 15, ACCENT);
        rect(gx + 23, gy + 4, 7, 21, GOLD);
        rect(gx, gy + 25, 38, 2, FRAME);
    } else if (app == 4) {        /* Browser: globe bitmap in theme accent */
        static const unsigned short globe[16] = {
            0x0ff0, 0x300c, 0x4612, 0x88c1, 0x8fe1, 0x8981, 0x8881, 0xff1f,
            0xff1f, 0x8881, 0x8981, 0x8fe1, 0x88c1, 0x4612, 0x300c, 0x0ff0 };
        for (int r = 0; r < 16; r++)
            for (int c = 0; c < 16; c++)
                if (globe[r] & (0x8000 >> c))
                    rect(gx + 4 + c * 2, gy - 2 + r * 2, 2, 2, ACCENT);
    } else if (app == 5) {        /* Store: shopping bag silhouette */
        rect(gx + 16, gy + 1, 12, 3, GOLD);
        rect(gx + 14, gy + 4, 3, 5, GOLD); rect(gx + 27, gy + 4, 3, 5, GOLD);
        rect(gx + 5, gy + 9, 34, 17, GOLD);
    } else if (app == 6) {        /* Editor: document page with text lines */
        rect(gx + 9, gy + 1, 22, 26, 0x00e8ecf0);
        rect(gx + 13, gy + 7, 14, 2, ACCENT);
        rect(gx + 13, gy + 12, 14, 2, 0x005a6a7a);
        rect(gx + 13, gy + 17, 9, 2, 0x005a6a7a);
    } else if (app == 7) {        /* Help: solid disc, punched question mark */
        glyph_disc(gx + 6, gy + 1, 26, ACCENT);
        txt(gx + 15, gy + 6, "?", PANEL);
    } else if (app == 8) {        /* Settings: solid gear, punched hub */
        rect(gx + 19, gy, 4, 4, ACCENT); rect(gx + 19, gy + 24, 4, 4, ACCENT);
        rect(gx + 4, gy + 11, 5, 6, ACCENT); rect(gx + 32, gy + 11, 5, 6, ACCENT);
        glyph_disc(gx + 8, gy + 2, 24, ACCENT);
        rect(gx + 16, gy + 10, 8, 8, PANEL);
    } else if (app == 9) {        /* AI Chat: solid speech bubble, punched dots */
        rect(gx + 4, gy + 3, 32, 18, ACCENT);
        rect(gx + 7, gy + 1, 26, 2, ACCENT); rect(gx + 7, gy + 21, 20, 2, ACCENT);
        rect(gx + 10, gy + 21, 6, 5, ACCENT);
        rect(gx + 11, gy + 9, 4, 4, PANEL); rect(gx + 19, gy + 9, 4, 4, PANEL);
        rect(gx + 27, gy + 9, 4, 4, PANEL);
    }
}

static void render_icons(void) {
    static const char *glyph[7] = { ">_", "sh", "", "i", "W", "S", "" };
    static const char *label[7] = { "Terminal", "User Shell", "Files", "System", "Browser", "Store", "Settings" };
    int nic = icon_count();
    for (int i = 0; i < nic; i++) {
        int x, y, w, h; icon_rect(i, &x, &y, &w, &h);
        bool act = (i == 0 && wins[W_TERM].open && !wins[W_TERM].minimized) ||
                   (i == 1 && kbd_user_focus()) ||
                   (i == 2 && wins[W_FILES].open && !wins[W_FILES].minimized) ||
                   (i == 3 && wins[W_SYSTEM].open && !wins[W_SYSTEM].minimized) ||
                   (i == 4 && wins[W_BROWSER].open && !wins[W_BROWSER].minimized) ||
                   (i == 5 && wins[W_STORE].open && !wins[W_STORE].minimized) ||
                   (i == 6 && wins[W_SETTINGS].open && !wins[W_SETTINGS].minimized);
        if (i >= 7) {   /* N8: registered app icon (generic tile) */
            const appreg_entry_t *e = appreg_get(i);
            if (!e) continue;
            for (int wn = W_USER0; wn < W_COUNT && !act; wn++) {
                if (!wins[wn].open || wins[wn].owner < 0) continue;
                char pp[128];
                if (process_path_of_tid(wins[wn].owner, pp, sizeof(pp))) {
                    u32 k = 0; while (pp[k] && pp[k] == e->entry[k]) k++;
                    if (pp[k] == 0 && e->entry[k] == 0) act = true;
                }
            }
            rect(x, y, w, h, sel_icon == i ? PANEL_ACT : PANEL);
            border(x, y, w, h, (sel_icon == i || act) ? ACCENT : FRAME);
            rect(x + 24, y + 8, 40, 26, 0x000a141c);
            border(x + 24, y + 8, 40, 26, ACCENT);
            txt(x + 44 - (e->icon[1] ? 4 : 0), y + 14, e->icon, ACCENT);
            char lab[12]; u32 li = 0;
            while (e->title[li] && li < 11) { lab[li] = e->title[li]; li++; }
            lab[li] = 0;
            txt(x + (w - (int)li * 8) / 2, y + 44, lab, BAR_FG);
            continue;
        }
        rect(x, y, w, h, sel_icon == i ? PANEL_ACT : PANEL);
        border(x, y, w, h, (sel_icon == i || act) ? ACCENT : FRAME);
        draw_app_glyph(i == 6 ? 8 : i, x + 24, y + 8);
        { const char *lb = label[i]; int n = 0; while (lb[n]) n++;   /* P11: true centering, same rule as the N8 path */
          txt(x + (w - n * 8) / 2, y + 44, lb, BAR_FG); }
    }
}

static void render_taskbar(void) {
    static const char *label[5] = { "Terminal", "User Shell", "Files", "System", "Help" };
    int w = scr_w(), y = task_y();
    rect(0, y, w, 30, BAR_BG);
    rect(0, y, w, 1, FRAME);
    if (menu_open) rect(2, y + 3, 92, 24, PANEL_ACT);
    rect(6, y + 6, 14, 14, ACCENT);
    txt(26, y + 7, LONGOS_NAME, BAR_FG);
    for (int i = 0; i < 5; i++) {
        int x, by, bw, bh; task_rect(i, &x, &by, &bw, &bh);
        bool open = false, minz = false, act = false;
        if (i == 0) { win_t *tw = &wins[W_TERM]; open = tw->open; minz = tw->minimized; act = active_win == W_TERM && open && !minz; }
        else if (i == 1) { act = kbd_user_focus(); open = shell_user_shell_running(); }
        else { win_t *wn = &wins[i - 2]; open = wn->open; minz = wn->minimized; act = active_win == i - 2 && open && !minz; }
        rect(x, by, bw, bh, act ? PANEL_ACT : PANEL);
        if (act) rect(x, by + bh - 3, bw, 3, ACCENT);
        txt(x + 8, by + 3, label[i], (open && minz) ? DIM : BAR_FG);
    }
    /* O22 tray: net dot + unread badge, left of the clock */
    {
        int trayx = scr_w() - 268, ty = task_y();
        {   /* O52: Geph status dot, left of the net dot */
            int gx = trayx - 78, gst = geph_status();
            u32 gc = gst == GEPH_ON ? (u32)0x0000c853 : gst == GEPH_STARTING ? (u32)0x00c8a028 : gst == GEPH_EXITED ? (u32)0x00c84030 : (u32)0x00606060;
            rect(gx, ty + 10, 10, 10, gc);
            txt(gx + 16, ty + 7, "Geph", DIM);
        }
        rect(trayx, ty + 10, 10, 10, net_my_ip() ? (u32)0x0000c853 : (u32)0x00606060);
        txt(trayx + 16, ty + 7, "网络", DIM);
        if (unread > 0) {
            rect(trayx + 56, ty + 5, 20, 20, ACCENT);
            char ub[4]; u32 un = 0; un = catu(ub, un, (u64)(unread > 9 ? 9 : unread));
            txt(trayx + 62, ty + 7, ub, BAR_FG);
        }
    }
    /* live clock, right-aligned: "YYYY-MM-DD HH:MM:SS" (or HH:MM) */
    {
        int yy, mo, dd, hh, mi, ss;
        rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
        char cb[32]; u32 n = 0;
        n = catu(cb, n, (u64)yy); cb[n++] = '-';
        if (mo < 10) cb[n++] = '0'; n = catu(cb, n, (u64)mo); cb[n++] = '-';
        if (dd < 10) cb[n++] = '0'; n = catu(cb, n, (u64)dd); cb[n++] = ' ';
        { char tb[32]; fmt_clock(tb, hh, mi, ss, clock_seconds && hour24); n = cats(cb, n, tb); }
        u32 len = 0; while (cb[len]) len++;
        txt(w - 8 - (int)len * 8, y + 7, cb, BAR_FG);
    }
}
static void draw_clock(void) {   /* repaint only the clock zone (wm_poll, 1 Hz) */
    int w = scr_w(), y = task_y();
    rect(w - 168, y + 2, 164, 26, BAR_BG);
    int yy, mo, dd, hh, mi, ss;
    rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
    char cb[32]; u32 n = 0;
    n = catu(cb, n, (u64)yy); cb[n++] = '-';
    if (mo < 10) cb[n++] = '0'; n = catu(cb, n, (u64)mo); cb[n++] = '-';
    if (dd < 10) cb[n++] = '0'; n = catu(cb, n, (u64)dd); cb[n++] = ' ';
    { char tb[32]; fmt_clock(tb, hh, mi, ss, clock_seconds && hour24); n = cats(cb, n, tb); }
    u32 len = 0; while (cb[len]) len++;
    txt(w - 8 - (int)len * 8, y + 7, cb, BAR_FG);
}

/* vfs_count/vfs_get enumerate the ROOT directory only; the Files
   window lists the current directory through vfs_list(path, ...),
   skipping the "." and ".." entries the fs layer surfaces. */
static bool files_entry(const char *path, u32 want, char *name, u64 *size, bool *isdir) {
    char nm[64]; u32 seen = 0;
    for (u32 i = 0; i < 512; i++) {
        if (!vfs_list(path, i, nm, size, isdir, 0, 0)) return false;
        if ((nm[0] == '.' && nm[1] == 0) || (nm[0] == '.' && nm[1] == '.' && nm[2] == 0)) continue;
        if (seen == want) { u32 k = 0; while (nm[k] && k < 63) { name[k] = nm[k]; k++; } name[k] = 0; return true; }
        seen++;
    }
    return false;
}
static u32 files_count(const char *path) {
    char nm[64]; u32 n = 0;
    while (files_entry(path, n, nm, 0, 0)) n++;
    return n;
}
static void files_content(win_t *wn) {
    int cx = wn->x + 14, cy = wn->y + 36;
    const char *cwd = vfs_getcwd();
    u32 cnt = files_count(cwd);
    char b[96]; u32 n = 0;
    n = cats(b, n, "Path: "); n = cats(b, n, cwd);
    n = cats(b, n, "    entries: "); n = catu(b, n, cnt);
    txt(cx, cy, b, DIM); cy += 24;
    u32 cap = (u32)(wn->h - 76) / 18; if (cap < 4) cap = 4;
    u32 show = cnt < cap ? cnt : cap;
    if (!(cwd[0] == '/' && cwd[1] == 0)) { txt(cx, cy, "..", GOLD); cy += 18; }
    for (u32 i = 0; i < show; i++) {
        char raw[64]; u64 fsz = 0; bool isdir = false;
        if (!files_entry(cwd, i, raw, &fsz, &isdir)) break;
        char nm[40]; u32 k = 0;
        while (raw[k] && k < 33) { nm[k] = raw[k]; k++; }
        if (isdir && k < 38) nm[k++] = '/';
        nm[k] = 0;
        txt(cx, cy, nm, isdir ? GOLD : BAR_FG);
        if (!isdir) {
            char sz[24]; u32 m = 0; m = catu(sz, m, fsz); m = cats(sz, m, " B");
            txt(wn->x + wn->w - 110, cy, sz, DIM);
        }
        cy += 18;
    }
    if (cnt > show) { char mf[32]; u32 m = 0; m = cats(mf, m, "+ "); m = catu(mf, m, cnt - show); m = cats(mf, m, " more"); txt(cx, cy + 4, mf, DIM); }
    if (!cnt) txt(cx, cy, "(empty - run mkbin in the terminal)", DIM);
}

static void system_content(win_t *wn) {
    int cx = wn->x + 14, cy = wn->y + 36;
    char b[96]; u32 n;
    txt(cx, cy, LONGOS_NAME " " LONGOS_VERSION " - graphical session", BAR_FG); cy += 22;
    n = 0; n = cats(b, n, "Uptime (s): "); n = catu(b, n, sched_ticks_count() / 100);
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "Memory free/total (MB): ");
    n = catu(b, n, pmm_free_pages() >> 8); n = cats(b, n, " / "); n = catu(b, n, pmm_total_pages() >> 8);
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "Threads: "); n = catu(b, n, sched_thread_count());
    n = cats(b, n, "   switches: "); n = catu(b, n, sched_switches());
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "Display: "); n = catu(b, n, (u64)scr_w()); n = cats(b, n, "x"); n = catu(b, n, (u64)scr_h());
    n = cats(b, n, " framebuffer");
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "Filesystem: "); n = cats(b, n, fs_is_mounted() ? fs_type() : "none");
    n = cats(b, n, fs_is_disk() ? " (NVMe disk)" : " (ramfs)");
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "Keyboard focus: ");
    n = cats(b, n, active_win >= 0 ? wins[active_win].title : (kbd_user_focus() ? "user tty (ring-3 sh)" : "kernel terminal"));
    txt(cx, cy, b, BAR_FG); cy += 18;
    n = 0; n = cats(b, n, "User shell: "); n = cats(b, n, shell_user_shell_running() ? "running" : "not started");
    txt(cx, cy, b, BAR_FG); cy += 18;
    if (sysmon_log) return;   /* unreachable in stats mode; log view below */
    n = 0; n = cats(b, n, "CPU: "); n = cats(b, n, cpu_brand());
    txt(cx, cy, b, BAR_FG); cy += 18;
    {   /* features can exceed one line: draw in two chunks */
        const char *f = cpu_features();
        char fb[64]; u32 k = 0;
        n = 0; n = cats(b, n, "Features: ");
        while (f[k] && n < 52) { b[n++] = f[k++]; } b[n] = 0;
        txt(cx, cy, b, BAR_FG); cy += 18;
        if (f[k]) { n = 0; n = cats(b, n, "  "); while (f[k] && n < 54) { b[n++] = f[k++]; } b[n] = 0; txt(cx, cy, b, BAR_FG); }
        cy += 18;
        (void)fb;
    }
    n = 0; n = cats(b, n, "HPET: ");
    if (hpet_present()) { n = cats(b, n, "present, period "); n = catu(b, n, (u64)(hpet_period_fs() / 1000000)); n = cats(b, n, " ns"); if (hpet_clocksource_active()) n = cats(b, n, ", clocksource"); }
    else n = cats(b, n, "not found");
    txt(cx, cy, b, BAR_FG); cy += 18;
    {   /* O29: USB controllers and device speeds, from the drivers */
        char u1[56], u2[56]; u32 un = 0;
        bool h1 = xhci_summary(u1, sizeof u1), h2 = ehci_summary(u2, sizeof u2);
        n = 0; n = cats(b, n, "USB: ");
        if (h1) { n = cats(b, n, u1); un = n; }
        if (h2) { if (h1) n = cats(b, n, " | "); n = cats(b, n, u2); }
        if (!h1 && !h2) n = cats(b, n, "no host controller");
        (void)un;
        txt(cx, cy, b, BAR_FG); cy += 18;
    }
    {   /* O31: Wi-Fi subsystem state */
        char wb[80]; wifi_summary(wb, sizeof wb);
        txt(cx, cy, wb, BAR_FG);
    }
}

static void sysmon_log_content(win_t *wn) {
    int cx = wn->x + 14, cy = wn->y + 36;
    txt(cx, cy, "内核日志 Kernel log - tail (click: back to stats)", GOLD); cy += 22;
    static char snap[4096];
    klog_snapshot(snap, sizeof(snap));
    /* collect the last 11 lines */
    const char *starts[12]; int cnt = 0;
    const char *p = snap;
    if (*p) { starts[cnt++] = p; }
    while (*p) { if (*p == '\n' && p[1]) { if (cnt < 12) starts[cnt++] = p + 1; else { for (int i = 0; i < 11; i++) starts[i] = starts[i + 1]; starts[11] = p + 1; } } p++; }
    int from = cnt > 11 ? cnt - 11 : 0;
    for (int i = from; i < cnt && cy < wn->y + wn->h - 24; i++) {
        char line[56]; u32 n = 0;
        const char *q = starts[i];
        while (*q && *q != '\n' && *q != '\r' && n < 53) line[n++] = *q++;
        line[n] = 0;
        txt(cx, cy, line, BAR_FG); cy += 18;
    }
}

static void help_content(win_t *wn) {
    static const char *lines[] = {
        "Mouse drives the desktop:",
        "  click an icon on the right, or a taskbar button",
        "  drag a window by its title bar to move it",
        "  window buttons:  _  minimize    X  close",
        "  taskbar button of the active window minimizes it",
        "",
        "Terminal / User Shell buttons switch keyboard focus.",
        "User Shell starts the ring-3 sh (same as typing ush).",
        "In the user shell: cat /CAT.ELF paths, echo, exit.",
        "",
        "Keyboard shell still works: help ls ps mem gui ...",
        "gui / gui files / gui system / gui help reopen apps.",
        "",
        "中文显示已支持（点阵字体，GB2312 常用字）：",
        "  桌面、终端、编辑器、浏览器均可显示中文。",
        "  内核 shell 输入 cn 生成中文示例文件，再 edit /CN.TXT 查看。",
        "  中文拼音输入法在编辑器/AI 内可用（Ctrl+Space 切换）。",
    };
    int cx = wn->x + 14, cy = wn->y + 36;
    for (u32 i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) { txt(cx, cy, lines[i], BAR_FG); cy += 18; }
}

/* O12c: window silhouette with radius-4 corners, composed from
   horizontal bands (rows 0-1 inset 3, rows 2-3 inset 1, mirrored at
   the bottom) so no pixel outside the shape is ever painted - the
   corners are genuinely cut, not covered. */
/* O37: SHADOW_COL is gone with the drop shadows it painted. */
static void win_fill(int x, int y, int w, int h, u32 color) {
    rect(x, y + 4, w, h - 8, color);
    rect(x + 3, y, w - 6, 2, color);
    rect(x + 1, y + 2, w - 2, 2, color);
    rect(x + 1, y + h - 4, w - 2, 2, color);
    rect(x + 3, y + h - 2, w - 6, 2, color);
}
static void title_fill(int x, int y, int w, u32 color) {
    /* P11: corner radius 6 (was 4); total title height unchanged (24). */
    rect(x + 6, y, w - 12, 1, color);
    rect(x + 3, y + 1, w - 6, 1, color);
    rect(x + 2, y + 2, w - 4, 1, color);
    rect(x + 1, y + 3, w - 2, 1, color);
    rect(x, y + 4, w, 20, color);
}
static void border_rounded(int x, int y, int w, int h, u32 c) {
    /* P11: corner radius 6 (was 4), staircase matched to title_fill. */
    rect(x + 6, y, w - 12, 1, c);
    rect(x + 6, y + h - 1, w - 12, 1, c);
    rect(x, y + 5, 1, h - 10, c);
    rect(x + w - 1, y + 5, 1, h - 10, c);
    rect(x + 3, y + 1, 3, 1, c); rect(x + 2, y + 2, 1, 1, c); rect(x + 1, y + 3, 1, 1, c); rect(x, y + 4, 1, 1, c);
    rect(x + w - 6, y + 1, 3, 1, c); rect(x + w - 3, y + 2, 1, 1, c); rect(x + w - 2, y + 3, 1, 1, c); rect(x + w - 1, y + 4, 1, 1, c);
    rect(x + 3, y + h - 2, 3, 1, c); rect(x + 2, y + h - 3, 1, 1, c); rect(x + 1, y + h - 4, 1, 1, c); rect(x, y + h - 5, 1, 1, c);
    rect(x + w - 6, y + h - 2, 3, 1, c); rect(x + w - 3, y + h - 3, 1, 1, c); rect(x + w - 2, y + h - 4, 1, 1, c); rect(x + w - 1, y + h - 5, 1, 1, c);
}
/* Terminal window (O19): the user tty grid lives inside a real
   window - draggable, maximizable, minimizable, closable. Closing
   or minimizing hides the grid (tty_set_visible); the shell session
   and its scrollback persist and reappear on reopen. Scroll buttons
   keep the old panel's absolute spots at the default geometry. */
static void term_content(win_t *wn) {
    int rows = (wn->h - 40) / 16;
    tty_set_view(wn->x + 10, wn->y + 30, wn->w - 20, rows);
    tty_set_visible(true);
    tty_render_full();
    rect(wn->x + wn->w - 38, wn->y + 58, 30, 22, PANEL);
    txt(wn->x + wn->w - 26, wn->y + 61, "^", BAR_FG);
    rect(wn->x + wn->w - 38, wn->y + wn->h - 28, 30, 22, PANEL);
    txt(wn->x + wn->w - 26, wn->y + wn->h - 25, "v", BAR_FG);
}
static void render_window(int idx) {
    win_t *wn = &wins[idx];
    if (!wn->open || wn->minimized) return;
    bool act = active_win == idx;
    /* P11: flat chrome plus a solid offset shade (right + bottom
       bands; this renderer has no alpha, so the shade is plain dark
       rects, not a blur). Skipped when maximized. The bands stay
       inside repaint_vacated's +8 erase margin. */
    if (!wn->maxed) {
        rect(wn->x + wn->w, wn->y + 6, 4, wn->h - 2, SHADOW);
        rect(wn->x + 6, wn->y + wn->h, wn->w - 2, 5, SHADOW);
    }
    if (idx >= W_USER0) wn->ev_expose = true;   /* content belongs to the owning process; ask it to repaint */
    else win_fill(wn->x, wn->y, wn->w, wn->h, console_bg());
    title_fill(wn->x, wn->y, wn->w, act ? TITLE_ACT : TITLE_INA);
    txt(wn->x + 10, wn->y + 4, idx == W_BROWSER ? browser_title() : wn->title, BAR_FG);
    /* O37: window controls are bare glyphs on the title bar (no raised
       button boxes); only Close keeps a flat color block. Hit areas
       are unchanged. */
    if (idx < W_USER0) {
        if (!wn->maxed) border(wn->x + wn->w - 73, wn->y + 8, 8, 8, BAR_FG);
        else { border(wn->x + wn->w - 74, wn->y + 7, 7, 7, BAR_FG); border(wn->x + wn->w - 71, wn->y + 10, 7, 7, BAR_FG); }
    }
    txt(wn->x + wn->w - 47, wn->y + 2, "_", BAR_FG);
    rect(wn->x + wn->w - 26, wn->y + 4, 18, 16, 0x00b03a30);
    txt(wn->x + wn->w - 21, wn->y + 4, "X", BAR_FG);
    border_rounded(wn->x, wn->y, wn->w, wn->h, act ? ACCENT : FRAME);
    if (idx == W_FILES) files_content(wn);
    else if (idx == W_SYSTEM) { if (sysmon_log) sysmon_log_content(wn); else system_content(wn); }
    else if (idx == W_HELP) help_content(wn);
    else if (idx == W_BROWSER) browser_render(wn->x, wn->y, wn->w, wn->h);
    else if (idx == W_STORE) store_render(wn->x, wn->y, wn->w, wn->h);
    else if (idx == W_EDITOR) editor_render(wn->x, wn->y, wn->w, wn->h);
    else if (idx == W_SETTINGS) settings_content(wn);
    else if (idx == W_TERM) term_content(wn);
    else if (idx == W_AI) ai_render(wn->x, wn->y, wn->w, wn->h);
    else if (idx >= W_USER0 && wn->canvas) {   /* o110: composite the presented surface into the content area */
        int bw = wn->cw < wn->w ? wn->cw : wn->w;
        int bh = wn->ch < wn->h - 24 ? wn->ch : wn->h - 24;
        for (int dy = 0; dy < bh; dy++)
            for (int dx = 0; dx < bw; dx++)
                console_put_pixel((u64)(wn->x + dx), (u64)(wn->y + 24 + dy), wn->canvas[dy * wn->cw + dx]);
    }
}

/* ---------------- start menu / launcher (O12b, grid in O18) ----------------
   The bottom-left Alex OS block toggles a launcher panel drawn over
   everything: a user header, a 3x3 grid of app tiles (glyph + label,
   hover-highlighted), then Reboot / Power off buttons. Actions keep
   the O12b indices: tiles 0-8, Reboot 9, Power off 10. */
#define MENU_W 472
#define MENU_H 380
#define MENU_ITEMS 13   /* O22: + Lock action; AI milestone: + AI tile */
static int menu_hover = -1;
static const char *tile_labels[10] = {
    "Terminal", "User Shell", "Files", "System", "Browser",
    "Store", "Editor", "Help", "Settings", "AI Chat",
};
static void menu_rect(int *x, int *y, int *w, int *h) {
    *x = 4; *w = MENU_W; *h = MENU_H;
    *y = task_y() - *h - 2;
}
static void tile_rect(int i, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh; menu_rect(&mx, &my, &mw, &mh);
    *x = mx + 8 + (i % 3) * 156; *w = 144;
    *y = my + 46 + (i / 3) * 68; *h = 62;
}
static void action_rect(int i, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh; menu_rect(&mx, &my, &mw, &mh);
    *x = mx + 8 + (i - 10) * 154; *w = 146;
    *y = my + MENU_H - 52; *h = 40;
}
/* Small per-app pictograms for launcher tiles; (tx,ty) is the tile's
   top-left. Glyphs echo the desktop icons (draw_tile_glyph). */
static void draw_tile_glyph(int i, int tx, int ty) {
    /* Flat-icons step: start-menu tiles share the desktop icons'
       glyph renderer (draw_app_glyph) - one design, one place. */
    draw_app_glyph(i, tx + 52, ty + 8);
}

static void render_menu(void) {
    if (!menu_open) return;
    int x, y, w, h; menu_rect(&x, &y, &w, &h);
    rect(x + w, y + 6, 4, h - 2, SHADOW);
    rect(x + 6, y + h, w - 2, 5, SHADOW);
    rect(x, y, w, h, PANEL);
    border(x, y, w, h, FRAME);
    /* header: user chip */
    rect(x + 12, y + 9, 24, 24, ACCENT);
    txt(x + 20, y + 13, "L", PANEL);
    txt(x + 46, y + 5, cfg_user, BAR_FG);
    txt(x + 46, y + 22, LONGOS_NAME " " LONGOS_VERSION, DIM);
    for (int i = 0; i < 10; i++) {
        int tx, ty, tw, th; tile_rect(i, &tx, &ty, &tw, &th);
        rect(tx, ty, tw, th, menu_hover == i ? PANEL_ACT : PANEL);
        border(tx, ty, tw, th, menu_hover == i ? ACCENT : FRAME);
        draw_tile_glyph(i, tx, ty);
        const char *lb = tile_labels[i];
        int n = 0; while (lb[n]) n++;
        txt(tx + (tw - n * 8) / 2, ty + 42, lb, BAR_FG);
    }
    rect(x + 10, y + MENU_H - 58, w - 20, 1, FRAME);
    for (int i = 10; i < 13; i++) {
        int ax, ay, aw, ah; action_rect(i, &ax, &ay, &aw, &ah);
        rect(ax, ay, aw, ah, menu_hover == i ? PANEL_ACT : PANEL);
        border(ax, ay, aw, ah, FRAME);
        txt(ax + 16, ay + 12, i == 10 ? "Reboot" : (i == 11 ? "锁定 Lock" : "Power off"), i == 10 ? GOLD : (i == 11 ? BAR_FG : (u32)0x00e06868));
    }
}

/* AI milestone: the AI window's toolbar buttons open the shared
   prompt form for endpoint (0) / key (1) / model (2). */
void wm_prompt_ai_cfg(int field) {
    prm_kind = 10 + field;
    const char *cur = ai_cfg_get(field);
    prm_len = 0;
    while (cur[prm_len] && prm_len < 160) { prm_buf[prm_len] = cur[prm_len]; prm_len++; }
    prm_buf[prm_len] = 0;
    prm_open = true;
    wm_log("ai prompt");
}

static void render_ctx(void);      /* O20, defined with the ctx menu below */
static void render_prompt(void);
static void render_toasts(void);   /* O22 */
static void render_lock(void);
static void render_pp(void);       /* O23 */
static u64 rtc_epoch(void);        /* O22, defined with wm_notify below */
static bool in_rect(int px, int py, int x, int y, int w, int h);

/* D2 (stage 92): system IME candidate bar, drawn once here for every
   input context (editor/AI/browser in-window bottom; terminal/user
   app/modal on a strip above the taskbar). Consumers no longer draw
   their own candidate bars. Erase discipline is the O22 toast rule:
   render_all scrubs the previous bar rect back to the desktop
   background before windows repaint, so a closed bar never ghosts. */
static int ime_bar_last[4];        /* x,y,w,shown */
static int ime_hit_x[IME_PAGE], ime_hit_w[IME_PAGE];   /* s93 candidate segments */
static int ime_hit_ctx = -1, ime_hit_n = 0;
static u32 ime_bar_magic;
static void ime_bar_ensure(void) {
    if (ime_bar_magic == 0x494D4533u) return;
    ime_bar_last[0] = ime_bar_last[1] = ime_bar_last[2] = ime_bar_last[3] = 0;
    ime_bar_magic = 0x494D4533u;
}
static bool ime_bar_rect(int ctx, int *x, int *y, int *w) {
    int win = ctx == IME_CTX_EDITOR ? W_EDITOR :
              ctx == IME_CTX_AI ? W_AI :
              ctx == IME_CTX_BROWSER ? W_BROWSER : -1;
    if (win >= 0 && wins[win].open && !wins[win].minimized) {
        *x = wins[win].x + 2; *y = wins[win].y + wins[win].h - 34; *w = wins[win].w - 4;
        return true;
    }
    *x = 8; *y = task_y() - 22; *w = scr_w() - 16; if (*w > 760) *w = 760;
    return true;
}
static void render_ime_bar(void) {
    ime_bar_ensure();
    if (locked) { ime_bar_last[3] = 0; return; }
    int ctx = ime_svc_bar_ctx();
    if (ctx < 0) { ime_bar_last[3] = 0; return; }
    const ime_state_t *st = ime_svc_state(ctx);
    int x, y, w;
    ime_bar_rect(ctx, &x, &y, &w);
    rect(x, y, w, 18, 0x002a3c4c);
    border(x, y, w, 18, ACCENT);
    char cb[256]; int cm = 0;
    const char *pin = "\xe6\x8b\xbc ";   /* pin */
    for (int i = 0; pin[i]; i++) cb[cm++] = pin[i];
    for (int i = 0; st->comp[i] && cm < 40; i++) cb[cm++] = st->comp[i];
    cb[cm++] = ' '; cb[cm++] = ' ';
    for (int i = 0; i < IME_PAGE; i++) {
        if (st->page * IME_PAGE + i >= st->total) break;
        if (!st->cands[i].len) break;
        cb[cm++] = (char)('1' + i); cb[cm++] = '.';
        for (int j = 0; j < st->cands[i].len; j++) {
            u32 cp = st->cands[i].cp[j];
            if (cp < 0x80) cb[cm++] = (char)cp;
            else if (cp < 0x800) { cb[cm++] = (char)(0xC0 | (cp >> 6)); cb[cm++] = (char)(0x80 | (cp & 0x3F)); }
            else { cb[cm++] = (char)(0xE0 | (cp >> 12)); cb[cm++] = (char)(0x80 | ((cp >> 6) & 0x3F)); cb[cm++] = (char)(0x80 | (cp & 0x3F)); }
        }
        cb[cm++] = ' ';
        if (cm > 220) break;
    }
    if (st->total > IME_PAGE) {
        int pages = (st->total + IME_PAGE - 1) / IME_PAGE;
        cb[cm++] = '(';
        cb[cm++] = (char)('0' + st->page + 1);
        cb[cm++] = '/';
        if (pages < 10) cb[cm++] = (char)('0' + pages);
        else { cb[cm++] = (char)('0' + pages / 10); cb[cm++] = (char)('0' + pages % 10); }
        cb[cm++] = ')';
    }
    cb[cm] = 0;
    txt(x + 8, y + 1, cb, BAR_FG);
    {   /* s93: candidate hit segments, mirroring the rendered layout
           (ASCII advance 8, CJK advance 16 -- console.c) */
        int hx = x + 8 + 24;                    /* "pin " prefix */
        for (int i = 0; st->comp[i] && i < 32; i++) hx += 8;
        hx += 16;                               /* two spaces */
        ime_hit_ctx = ctx; ime_hit_n = 0;
        for (int i = 0; i < IME_PAGE; i++) {
            if (st->page * IME_PAGE + i >= st->total) break;
            if (!st->cands[i].len) break;
            int segw = 16;                      /* "N." */
            for (int j = 0; j < st->cands[i].len; j++)
                segw += st->cands[i].cp[j] < 0x80 ? 8 : 16;
            ime_hit_x[i] = hx; ime_hit_w[i] = segw + 8;
            hx += segw + 8;                     /* trailing space */
            ime_hit_n = i + 1;
        }
    }
    ime_bar_last[0] = x; ime_bar_last[1] = y; ime_bar_last[2] = w; ime_bar_last[3] = 1;
}
/* True when the terminal window owns the keyboard and the IME gate in
   input_dev may intercept composition keys for the ush tty stream. */
bool wm_ime_term_active(void) {
    return wm_ready && !locked && !pp_open && !prm_open &&
           active_win == W_TERM && wins[W_TERM].open && !wins[W_TERM].minimized &&
           kbd_user_focus();
}

static void render_all(void) {
    if (!cfg_loaded && fs_is_mounted()) cfg_loaded = cfg_load();
    render_top();
    /* O22: scrub the toast strip back to the desktop background
       before icons/windows repaint over it - otherwise a dismissed
       or expired toast leaves a ghost on bare desktop (nothing else
       ever repaints that area). */
    bg_paint_rect(scr_w() - 336, 30, 328, 3 * 52 + 8);   /* 3 = NOTIF_MAX (defined below) */
    /* P11: same scrub for the start menu - closing it (tile click,
       outside click, wm_open_app) only flips menu_open, and bare
       desktop under it is never repainted, so the panel and its
       shade would ghost. Scrubbed before icons/taskbar/windows
       repaint over the area (+8 covers the shade bands). */
    if (!menu_open) { int mx, my, mw, mh; menu_rect(&mx, &my, &mw, &mh); bg_paint_rect(mx, my, mw + 8, mh + 8); }
    ime_bar_ensure();
    if (ime_bar_last[3]) bg_paint_rect(ime_bar_last[0], ime_bar_last[1], ime_bar_last[2], 18);
    render_icons();
    render_taskbar();
    for (int z = 0; z <= z_top; z++)
        for (int i = 0; i < W_COUNT; i++)
            if (wins[i].z == z) render_window(i);
    render_menu();
    render_ctx();
    render_prompt();
    render_toasts();
    render_ime_bar();   /* D2: candidate bar above windows, below lock */
    render_pp();
    if (locked) { render_lock(); render_taskbar(); }
}

/* Erase a vacated rectangle, then repaint the whole desktop chrome.
   (Legacy console text under the rect is not buffered; it is lost,
   like an early X11 server without backing store.) */
static void repaint_vacated(int x, int y, int w, int h) {
    bg_paint_rect(x, y, w + 8, h + 8);   /* +8: legacy margin from the shadow era (O37 removed shadows); harmless over-erase */
    render_all();
}

/* ---------------- actions ---------------- */
static void focus_terminal(void) {
    active_win = -1;
    kbd_set_user_focus(false);
    wm_log("focus terminal");
    render_all();
}
static void focus_user(void) {
    if (shell_start_user_shell()) {
        wm_open_app(W_TERM);
        wm_log("open user");
    } else {
        wm_log("user spawn failed");
    }
    render_all();
}
void wm_open_app(int app) {
    menu_open = false;
    if (app < 0 || app >= W_USER0) return;
    if (app == W_TERM) tty_set_visible(true);
    win_t *wn = &wins[app];
    wn->open = true; wn->minimized = false;
    wn->z = ++z_top; active_win = app;
    char b[32]; u32 n = 0; n = cats(b, n, "open "); n = cats(b, n, wn->key);
    wm_log(b);
    render_all();
}
static void close_app(int app) {
    if (app == W_TERM) tty_set_visible(false);
    win_t *wn = &wins[app];
    int ox = wn->x, oy = wn->y, ow = wn->w, oh = wn->h;
    wn->open = false;
    if (app >= W_USER0 && wn->canvas) { kfree(wn->canvas); wn->canvas = 0; wn->cw = 0; wn->ch = 0; }   /* o110 */
    if (app >= W_USER0) { wn->owner = -1; wn->evq_h = 0; wn->evq_t = 0; wn->ev_ext = false; }   /* N4 */
    if (active_win == app) active_win = -1;
    char b[32]; u32 n = 0; n = cats(b, n, "close "); n = cats(b, n, wn->key);
    wm_log(b);
    repaint_vacated(ox, oy, ow, oh);
}

static void focus_app(int app);   /* N8: defined below */
void wm_notify(const char *text);   /* N8: defined below (lock-screen block) */
/* N8: `gui close <app>` - close an application by registry name
 * (shared with the real-machine window-management batch; the
 * platform lands it here first). Built-ins close their WM window.
 * A registered app gets exactly the title-bar close-box treatment
 * for each of its windows: extended-events windows receive a
 * type-5 close-request and decide themselves, legacy windows are
 * closed directly. Returns 1 when something was closed (or a
 * close-request delivered), 0 when the app exists but nothing was
 * open, -1 for an unknown name. `out` receives a one-line result. */
static bool name_eq_ci(const char *a, const char *b) {
    u32 i = 0;
    while (a[i] && b[i]) { char x = a[i], y = b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return false; i++; }
    return a[i] == b[i];
}
static void out_copy(char *out, u32 cap, const char *s) { u32 i = 0; while (s[i] && i + 1 < cap) { out[i] = s[i]; i++; } out[i] = 0; }
static void out_cat(char *out, u32 cap, const char *s) { u32 n = 0; while (out[n]) n++; u32 i = 0; while (s[i] && n + 1 < cap) out[n++] = s[i++]; out[n] = 0; }
int wm_close_app_by_name(const char *name, char *out, u32 cap) {
    const appreg_entry_t *e = appreg_find(name);
    const char *wmkey = 0;
    if (e && e->builtin) wmkey = e->wmkey;
    if (!wmkey) {   /* raw WM keys with no registry row (editor/help/ai) */
        for (int i = 0; i < W_USER0; i++)
            if (wins[i].key && name_eq_ci(wins[i].key, name)) { wmkey = wins[i].key; break; }
    }
    if (wmkey) {
        if (!wmkey[0]) { out_copy(out, cap, "gui close: "); out_cat(out, cap, name); out_cat(out, cap, " has no window"); return 0; }
        for (int i = 0; i < W_USER0; i++) {
            if (!wins[i].key || !name_eq_ci(wins[i].key, wmkey)) continue;
            if (!wins[i].open) { out_copy(out, cap, "gui close: "); out_cat(out, cap, name); out_cat(out, cap, " is not open"); return 0; }
            close_app(i);
            out_copy(out, cap, "gui close: closed "); out_cat(out, cap, name);
            return 1;
        }
    }
    if (!e) { out_copy(out, cap, "gui close: no such app: "); out_cat(out, cap, name); return -1; }
    int hit = 0;
    for (int wn = W_USER0; wn < W_COUNT; wn++) {
        if (!wins[wn].open || wins[wn].owner < 0) continue;
        char pp[128];
        if (!process_path_of_tid(wins[wn].owner, pp, sizeof(pp))) continue;
        u32 k = 0; while (pp[k] && pp[k] == e->entry[k]) k++;
        if (pp[k] || e->entry[k]) continue;
        if (wins[wn].ev_ext) { evq_push(&wins[wn], 5, 0, 0, 0); focus_app(wn); }
        else close_app(wn);
        hit++;
    }
    if (hit) { out_copy(out, cap, "gui close: close sent to "); out_cat(out, cap, e->name); return 1; }
    if (process_tid_by_path(e->entry) >= 0) { out_copy(out, cap, "gui close: "); out_cat(out, cap, e->name); out_cat(out, cap, " is running, no window"); return 0; }
    out_copy(out, cap, "gui close: "); out_cat(out, cap, e->name); out_cat(out, cap, " is not running");
    return 0;
}
static void toggle_maximize(int app) {
    win_t *wn = &wins[app];
    if (app >= W_USER0) return;   /* ring-3 windows size themselves */
    int ox = wn->x, oy = wn->y, ow = wn->w, oh = wn->h;
    if (!wn->maxed) {
        wn->rx = wn->x; wn->ry = wn->y; wn->rw = wn->w; wn->rh = wn->h;
        wn->x = 4; wn->y = 28; wn->w = scr_w() - 8; wn->h = task_y() - 34;
        wn->maxed = true;
        wm_log("maximize");
    } else {
        wn->x = wn->rx; wn->y = wn->ry; wn->w = wn->rw; wn->h = wn->rh;
        wn->maxed = false;
        wm_log("restore");
    }
    wn->z = ++z_top; active_win = app;
    repaint_vacated(ox, oy, ow, oh);
}
static void minimize_app(int app) {
    if (app == W_TERM) tty_set_visible(false);
    win_t *wn = &wins[app];
    int ox = wn->x, oy = wn->y, ow = wn->w, oh = wn->h;
    wn->minimized = true;
    if (active_win == app) active_win = -1;
    char b[32]; u32 n = 0; n = cats(b, n, "minimize "); n = cats(b, n, wn->key);
    wm_log(b);
    repaint_vacated(ox, oy, ow, oh);
}
static void focus_app(int app) {
    wins[app].z = ++z_top; active_win = app;
    char b[32]; u32 n = 0; n = cats(b, n, "focus "); n = cats(b, n, wins[app].key);
    wm_log(b);
    render_all();
}
static void task_click(int item) {
    if (item == 0) {
        win_t *tw = &wins[W_TERM];
        if (!tw->open || tw->minimized) { wm_open_app(W_TERM); return; }
        if (active_win == W_TERM) { minimize_app(W_TERM); return; }
        focus_app(W_TERM);
        if (shell_user_shell_running()) kbd_set_user_focus(true);
        return;
    }
    if (item == 1) { focus_user(); return; }
    int app = item - 2;
    win_t *wn = &wins[app];
    if (!wn->open || wn->minimized) { wm_open_app(app); return; }
    if (active_win == app) { minimize_app(app); return; }
    focus_app(app);
}
static void icon_click(int i) {
    if (i >= 7) {   /* N8: launch a registered app from its icon */
        const appreg_entry_t *e = appreg_get(i);
        if (!e) return;
        /* L1: dispatch on the manifest loader - native apps spawn
         * detached on the native path, lx apps on the Linux path. */
        int tid = name_eq_ci(e->loader, "lx")
            ? process_spawn_linux_path(e->entry, e->entry)
            : process_spawn_detached_path(e->entry, e->name, e->entry);
        serial_text("[APPREG] launch "); serial_text(e->name);
        serial_text(" tid="); serial_hex32((u32)tid); serial_text("\r\n");
        if (tid < 0) wm_notify("app start failed");
        return;
    }
    if (i == 0) { wm_open_app(W_TERM); return; }
    if (i == 1) { focus_user(); return; }
    if (i == 4) { wm_open_app(W_BROWSER); return; }
    if (i == 5) { wm_open_app(W_STORE); return; }
    if (i == 6) { wm_open_app(W_SETTINGS); return; }
    wm_open_app(i - 2);
}

/* Files navigation: click a directory to enter it, ".." to go up,
   a file to open it in the Editor. Returns 0 = plain focus click,
   1 = navigated (caller repaints), 2 = editor opened (repainted). */
static int files_click(int rx, int ry) {
    (void)rx;
    if (ry < 36) return 0;
    u32 row = (u32)(ry - 36) / 18;
    const char *cwd = vfs_getcwd();
    bool up = !(cwd[0] == '/' && cwd[1] == 0);
    u32 cnt = files_count(cwd);
    if (up && row == 0) {
        if (vfs_chdir("..") == 0) { wm_log("files up"); return 1; }
        return 0;
    }
    u32 idx = up ? row - 1 : row;
    u32 cap = (u32)(wins[W_FILES].h - 76) / 18; if (cap < 4) cap = 4;
    if (idx >= cnt || idx >= cap) return 0;   /* only displayed rows act */
    char name[64]; u64 fsz = 0; bool isdir = false;
    if (!files_entry(cwd, idx, name, &fsz, &isdir)) return 0;
    if (isdir) {
        if (vfs_chdir(name) == 0) { wm_log("files cd"); return 1; }
        return 0;
    }
    char path[VFS_PATH_MAX]; u32 n = 0;
    if (up) { const char *c = cwd; while (*c && n < VFS_PATH_MAX - 2) path[n++] = *c++; }
    else path[n++] = '/';
    if (path[n - 1] != '/') path[n++] = '/';
    const char *nm = name;
    while (*nm && n < VFS_PATH_MAX - 1) path[n++] = *nm++;
    path[n] = 0;
    editor_set_path(path);
    wm_open_app(W_EDITOR);
    return 2;
}

/* ---------------- lock screen + notifications (O22) ----------------
   The boot state is locked: a cover over everything above the
   taskbar (the taskbar and its clock stay live). Any key press or
   mouse press unlocks AND still delivers the input, so the desktop
   behaves exactly as before for the first interaction. The lock is
   a visual screen, not an authentication boundary. Notifications
   are toast cards under the top-right corner plus an unread badge
   in the taskbar tray; wm_notify is the single entry point (shell
   `notify`, store installs). */
static bool locked = true;
/* Boot authentication (O23): when a PIN is set (pin=/salt= in
   /SYS.CFG, SHA-256 of salt:pin), the lock screen becomes a real
   gate - keys are swallowed into the PIN field until the hash
   matches. With no PIN set the O22 behavior stands (any input
   unlocks), so an unconfigured machine is never locked out. */
static void pin_digest(const char *pin, char out[65]) {
    sha256_ctx c; u8 dig[32];
    sha256_init(&c);
    sha256_update(&c, pin_salt, 8);
    sha256_update(&c, ":", 1);
    u32 n = 0; while (pin[n]) n++;
    sha256_update(&c, pin, n);
    sha256_final(&c, dig);
    sha256_hex(dig, out);
}
static bool pin_matches(const char *pin) {
    char dg[65]; pin_digest(pin, dg);
    for (int i = 0; i < 64; i++) if (dg[i] != pin_hash[i]) return false;
    return true;
}
static void pin_make_salt(void) {
    static const char hx[] = "0123456789abcdef";
    u64 v = sched_ticks_count() ^ (rtc_epoch() << 7) ^ 0x9e3779b97f4a7c15ULL;
    for (int i = 0; i < 8; i++) { pin_salt[i] = hx[v & 15]; v >>= 4; }
    pin_salt[8] = 0;
}
#define NOTIF_MAX 3
static char notif_text[NOTIF_MAX][48];
static u64 notif_until[NOTIF_MAX];
static bool notif_on[NOTIF_MAX];
static int notif_next;
static u64 rtc_epoch(void) {   /* coarse monotone seconds from the RTC */
    int yy, mo, dd, hh, mi, ss;
    rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
    return (((u64)yy * 372 + (u64)mo * 31 + (u64)dd) * 86400) + (u64)hh * 3600 + (u64)mi * 60 + (u64)ss;
}
void wm_notify(const char *text) {
    int i = notif_next; notif_next = (notif_next + 1) % NOTIF_MAX;
    u32 n = 0;
    const unsigned char *s = (const unsigned char *)text;
    while (*s) {
        u32 step = (*s >= 0xF0) ? 4 : (*s >= 0xE0) ? 3 : (*s >= 0xC0) ? 2 : 1;
        if (n + step > 44) break;
        for (u32 k = 0; k < step; k++) notif_text[i][n++] = (char)s[k];
        s += step;
    }
    notif_text[i][n] = 0;
    { int hyy, hmo, hdd, hhh, hmi, hss; rtc_read(&hyy, &hmo, &hdd, &hhh, &hmi, &hss); hist_push(notif_text[i], hhh, hmi); }
    notif_on[i] = !dnd_on;   /* O26: Do Not Disturb suppresses the banner, not the record */
    notif_until[i] = rtc_epoch() + 8;   /* ~8 s, RTC-based: tick deadlines stall in HLT idle */
    unread++;
    char b[64]; u32 m = 0; m = cats(b, m, "notify "); m = cats(b, m, notif_text[i]);
    wm_log(b);
    if (wm_ready) render_all();
}
static void render_toasts(void) {
    int shown = 0;
    for (int i = 0; i < NOTIF_MAX; i++) if (notif_on[i]) {
        int x = scr_w() - 332, y = 34 + shown * 52;
        win_fill(x, y, 320, 44, PANEL);
        border_rounded(x, y, 320, 44, ACCENT);
        txt(x + 14, y + 6, "通知 Notification", DIM);
        txt(x + 14, y + 22, notif_text[i], BAR_FG);
        shown++;
    }
}
static void txtc(int y, const char *s, u32 color) {
    int w = 0; const unsigned char *p = (const unsigned char *)s;
    while (*p) { if (*p >= 0xE0) { w += 16; p += 3; } else if (*p >= 0xC0) { w += 8; p += 2; } else { w += 8; p++; } }
    txt((scr_w() - w) / 2, y, s, color);
}
#ifdef LONGOS_DIAG_INPUT
/* Real-hardware input bring-up panel (diag builds only): drawn on
 * the lock screen and refreshed at 1 Hz, so a machine with NO working
 * input at all can still report its input state in a photograph.
 *   PS2 cfg/tst/ack/bat: controller config byte read at keyboard
 *     init, self-test reply (want 55), keyboard reset ACK (want FA)
 *     and BAT result (want AA); cfgm: config byte as rewritten by
 *     mouse_init afterwards (kbd IRQ bit0 must stay 1).
 *   irq1/byt: PS/2 keyboard IRQ invocations and bytes drained -
 *     pressing keys must move both. irq12: PS/2 mouse IRQs.
 *   USB ports/conn: xHCI port count and per-port connected mask;
 *     hid: HID devices configured at boot; rpt: HID reports seen;
 *     keyev: key events delivered to the input queue by any path. */
extern volatile u32 diag_ps2_cfg, diag_ps2_tst, diag_ps2_ack, diag_ps2_bat, diag_irq1, diag_ps2_bytes, diag_irq12, diag_ps2_cfgm;
extern volatile u32 diag_gsi1, diag_gsi2, diag_f1;
extern u32 ioapic_redir_lo(u32 gsi);
extern u32 xhci_diag_ports(void); extern u32 xhci_diag_conn(void); extern u32 xhci_diag_hid(void); extern u32 xhci_diag_rpts(void); extern u32 diag_key_events(void);
extern u32 diag_estage_lo(void); extern u32 diag_estage_hi(void); extern u32 diag_e_vidpid(void); extern u32 diag_e_port(void);
static u32 dcats(char *b, u32 n, const char *s) { while (*s) b[n++] = *s++; b[n] = 0; return n; }
static u32 dcath(char *b, u32 n, u32 v, int digs) { const char *H = "0123456789ABCDEF"; for (int i = digs - 1; i >= 0; i--) b[n++] = H[(v >> (i * 4)) & 15]; b[n] = 0; return n; }
static void diag_input_draw(void) {
    int y = task_y() - 64;
    win_fill(8, y, 860, 58, 0x000a1018);
    char b[192]; u32 n = 0;
    n = dcats(b, n, "PS2 cfg="); n = dcath(b, n, diag_ps2_cfg, 2);
    n = dcats(b, n, " cfgm="); n = dcath(b, n, diag_ps2_cfgm, 2);
    n = dcats(b, n, " tst="); n = dcath(b, n, diag_ps2_tst, 2);
    n = dcats(b, n, " ack="); n = dcath(b, n, diag_ps2_ack, 2);
    n = dcats(b, n, " bat="); n = dcath(b, n, diag_ps2_bat, 2);
    n = dcats(b, n, " irq1="); n = catu(b, n, diag_irq1);
    n = dcats(b, n, " byt="); n = catu(b, n, diag_ps2_bytes);
    n = dcats(b, n, " irq12="); n = catu(b, n, diag_irq12);
    txt(14, y + 3, b, BAR_FG);
    n = 0;
    n = dcats(b, n, "USB ports="); n = catu(b, n, xhci_diag_ports());
    n = dcats(b, n, " conn="); n = dcath(b, n, xhci_diag_conn(), 4);
    n = dcats(b, n, " hid="); n = catu(b, n, xhci_diag_hid());
    n = dcats(b, n, " rpt="); n = catu(b, n, xhci_diag_rpts());
    n = dcats(b, n, " keyev="); n = catu(b, n, diag_key_events());
    txt(14, y + 21, b, BAR_FG);
    n = 0;
    n = dcats(b, n, "IRQ g1="); n = catu(b, n, diag_gsi1);
    n = dcats(b, n, " f="); n = dcath(b, n, diag_f1, 2);
    n = dcats(b, n, " redir="); n = dcath(b, n, ioapic_redir_lo(diag_gsi1), 8);
    n = dcats(b, n, " ENUM stg="); n = dcath(b, n, diag_estage_lo(), 8);
    n = dcats(b, n, "-"); n = dcath(b, n, diag_estage_hi(), 5);
    { u32 vp = diag_e_vidpid(); n = dcats(b, n, " vid="); n = dcath(b, n, vp >> 16, 4); n = dcats(b, n, " pid="); n = dcath(b, n, vp & 0xFFFF, 4); }
    n = dcats(b, n, " @p"); n = catu(b, n, diag_e_port());
    txt(14, y + 39, b, BAR_FG);
}
#endif
static void render_lock(void) {
    win_fill(0, 0, scr_w(), task_y(), 0x000a1018);
    txtc(140, LONGOS_NAME " " LONGOS_VERSION, GOLD);
    int yy, mo, dd, hh, mi, ss;
    rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
    char b[40]; u32 n = 0;
    fmt_clock(b, hh, mi, ss, true);
    txtc(176, b, BAR_FG);
    n = 0; n = catu(b, n, (u64)yy); b[n++] = '-'; n = catu2(b, n, (u64)mo); b[n++] = '-'; n = catu2(b, n, (u64)dd); b[n] = 0;
    txtc(200, b, DIM);
    int ax = scr_w() / 2 - 36, ay = 248;
    win_fill(ax, ay, 72, 72, ACCENT);
    border_rounded(ax, ay, 72, 72, FRAME);
    { char ini[2]; ini[0] = cfg_user[0] ? cfg_user[0] : 'L'; ini[1] = 0; txt(ax + 32, ay + 28, ini, BAR_FG); }
    txtc(336, cfg_user, BAR_FG);
    if (pin_set) {
        txtc(392, "输入 PIN 后按回车解锁", DIM);
        txtc(414, "Enter your PIN to unlock", DIM);
        int fw = 200, fx = (scr_w() - fw) / 2, fy = 448;
        rect(fx, fy, fw, 30, 0x000a141c);
        border(fx, fy, fw, 30, auth_fail ? (u32)0x00e06868 : FRAME);
        char dots[12]; u32 dn = 0;
        for (int i = 0; i < pin_try_len && dn < 10; i++) dots[dn++] = '*';
        dots[dn++] = '_'; dots[dn] = 0;
        txt(fx + 14, fy + 7, dots, BAR_FG);
        if (auth_fail) txtc(492, "PIN 不正确 Incorrect PIN", 0x00e06868);
    } else {
        txtc(392, "单击或按任意键进入桌面", DIM);
        txtc(414, "Click anywhere or press any key", DIM);
    }
#ifdef LONGOS_DIAG_INPUT
    diag_input_draw();
#endif
}
static void do_unlock(void) {
    locked = false;
    wm_log("unlock");
    /* Erase the lock cover back to the desktop background before the
       caller's repaint: the cover paints over the whole desktop, and
       bare desktop is never repainted by anything else, so without
       this the cover color ghosts through every vacated corner. */
    bg_paint_rect(0, 26, scr_w(), task_y() - 26);
}

/* ---------------- context menus + rename prompt (O20) ----------------
   Right-click opens a small popup: on bare desktop (New File /
   New Folder / Open Terminal / Settings / Refresh); in the Files
   window on an entry (Open / Rename / Delete / New File / New
   Folder) or on empty space (New File / New Folder / Refresh).
   Rename goes through a modal prompt fed by wm_capture_key until
   Enter confirms or Esc cancels. */
#define CTX_W 184
#define CTX_IH 24
enum { CA_NEWFILE = 1, CA_NEWFOLDER, CA_TERM, CA_SETTINGS, CA_REFRESH, CA_OPEN, CA_RENAME, CA_DELETE };
static bool ctx_open;
static int ctx_x, ctx_y, ctx_kind, ctx_n, ctx_hover = -1;
static const char *ctx_label[6];
static int ctx_id[6];
static char ctx_tgt[64];
static bool ctx_tgt_dir, ctx_tgt_valid;

static int ctx_h(void) { return ctx_n * CTX_IH + 8; }
static void ctx_add(int id, const char *label) { ctx_id[ctx_n] = id; ctx_label[ctx_n] = label; ctx_n++; }
static void ctx_build(int kind, bool tgt) {
    ctx_n = 0; ctx_hover = -1;
    if (kind == 0) {
        ctx_add(CA_NEWFILE, "New File"); ctx_add(CA_NEWFOLDER, "New Folder");
        ctx_add(CA_TERM, "Open Terminal"); ctx_add(CA_SETTINGS, "Settings");
        ctx_add(CA_REFRESH, "Refresh");
    } else if (tgt) {
        ctx_add(CA_OPEN, "Open"); ctx_add(CA_RENAME, "Rename"); ctx_add(CA_DELETE, "Delete");
        ctx_add(CA_NEWFILE, "New File"); ctx_add(CA_NEWFOLDER, "New Folder");
    } else {
        ctx_add(CA_NEWFILE, "New File"); ctx_add(CA_NEWFOLDER, "New Folder");
        ctx_add(CA_REFRESH, "Refresh");
    }
}
static const char *ctx_dir(void) { return ctx_kind == 0 ? "/" : vfs_getcwd(); }
static void ctx_join(char *out, const char *dir, const char *name) {
    u32 n = 0;
    while (dir[n] && n < 100) { out[n] = dir[n]; n++; }
    if (n == 0 || out[n - 1] != '/') out[n++] = '/';
    u32 k = 0;
    while (name[k] && n < 120) out[n++] = name[k++];
    out[n] = 0;
}
static bool ctx_fresh(char *out, const char *base, const char *ext) {
    for (int i = 0; i < 100; i++) {
        char nm[24]; u32 n = 0;
        n = cats(nm, n, base);
        if (i) n = catu(nm, n, (u64)i);
        n = cats(nm, n, ext);
        ctx_join(out, ctx_dir(), nm);
        bool isd = false; u32 sz = 0;
        if (!fs_path_info(out, &isd, &sz)) return true;
    }
    return false;
}
static void ctx_log2(const char *a, const char *b) {
    char bf[160]; u32 n = 0; n = cats(bf, n, a); n = cats(bf, n, b); wm_log(bf);
}
static void render_ctx(void) {
    if (!ctx_open) return;
    rect(ctx_x, ctx_y, CTX_W, ctx_h(), PANEL);
    border(ctx_x, ctx_y, CTX_W, ctx_h(), ACCENT);
    for (int i = 0; i < ctx_n; i++) {
        int iy = ctx_y + 4 + i * CTX_IH;
        if (i == ctx_hover) rect(ctx_x + 3, iy, CTX_W - 6, CTX_IH, PANEL_ACT);
        txt(ctx_x + 14, iy + 4, ctx_label[i], BAR_FG);
    }
}
static void render_prompt(void) {
    if (!prm_open) return;
    int w = 400, h = 96, x = (scr_w() - w) / 2, y = 280;
    win_fill(x, y, w, h, PANEL);
    border_rounded(x, y, w, h, ACCENT);
    char b[96]; u32 n = 0;
    if (prm_kind == 1) n = cats(b, n, "设置用户名 Set user name");
    else if (prm_kind == 2) n = cats(b, n, "账户 1/5: 邮箱 Email");
    else if (prm_kind == 3) n = cats(b, n, "账户 2/5: IMAP 服务器 Host");
    else if (prm_kind == 4) n = cats(b, n, "账户 3/5: 端口 Port (空 = 143)");
    else if (prm_kind == 5) n = cats(b, n, "账户 4/5: 用户名 User name");
    else if (prm_kind == 6) n = cats(b, n, "账户 5/5: 密码 Password");
    else if (prm_kind == 7) n = cats(b, n, "设置时间 1/2: 日期 Date (YYYYMMDD)");
    else if (prm_kind == 8) n = cats(b, n, "设置时间 2/2: 时间 Time (HHMMSS)");
    else if (prm_kind == 9) n = cats(b, n, "Geph 密匙 Secret key");
    else if (prm_kind == 10) n = cats(b, n, "AI 端点 Endpoint URL");
    else if (prm_kind == 11) n = cats(b, n, "AI 密钥 API key");
    else if (prm_kind == 12) n = cats(b, n, "AI 模型 Model");
    else { n = cats(b, n, "Rename: "); n = cats(b, n, prm_old); }
    txt(x + 14, y + 10, b, GOLD);
    rect(x + 14, y + 36, w - 28, 24, 0x000a141c);
    border(x + 14, y + 36, w - 28, 24, FRAME);
    char in[56]; u32 m = 0;
    for (int i = 0; i < prm_len && m < 48; i++) in[m++] = (prm_kind == 6 || prm_kind == 9 || prm_kind == 11) ? '*' : prm_buf[i];
    in[m++] = '_'; in[m] = 0;
    txt(x + 20, y + 40, in, BAR_FG);
    txt(x + 14, y + 70, "Enter: confirm    Esc: cancel", DIM);
}
static void ctx_action(int id) {
    ctx_open = false; ctx_hover = -1;
    char path[128];
    switch (id) {
        case CA_NEWFILE:
            if (ctx_fresh(path, "NEW", ".TXT")) {
                int fd = vfs_open(path, VFS_O_CREAT | VFS_O_WRONLY, 0644);
                if (fd >= 0) { vfs_close(fd); ctx_log2("ctx new file ", path); }
                else wm_log("ctx new file failed");
            } else wm_log("ctx new file failed");
            render_all(); return;
        case CA_NEWFOLDER:
            if (ctx_fresh(path, "NEWDIR", "")) {
                if (fs_mkdir(path)) ctx_log2("ctx new folder ", path);
                else wm_log("ctx new folder failed");
            } else wm_log("ctx new folder failed");
            render_all(); return;
        case CA_TERM: wm_open_app(W_TERM); return;
        case CA_SETTINGS: wm_open_app(W_SETTINGS); return;
        case CA_REFRESH: wm_log("ctx refresh"); render_all(); return;
        case CA_OPEN:
            ctx_join(path, ctx_dir(), ctx_tgt);
            if (ctx_tgt_dir) {
                if (vfs_chdir(ctx_tgt) == 0) wm_log("files cd");
                render_all();
            } else { editor_set_path(path); wm_open_app(W_EDITOR); }
            return;
        case CA_RENAME: {
            prm_kind = 0;
            u32 n = 0;
            while (ctx_tgt[n] && n < 47) { prm_buf[n] = ctx_tgt[n]; n++; }
            prm_buf[n] = 0; prm_len = (int)n;
            n = 0;
            while (ctx_tgt[n] && n < 63) { prm_old[n] = ctx_tgt[n]; n++; }
            prm_old[n] = 0;
            prm_open = true;
            wm_log("ctx rename");
            render_all(); return;
        }
        case CA_DELETE:
            ctx_join(path, ctx_dir(), ctx_tgt);
            if (vfs_unlink(path) == 0) ctx_log2("ctx delete ", path);
            else wm_log("ctx delete failed");
            render_all(); return;
    }
}
static void wm_rpress(int px, int py) {
    last_activity = rtc_epoch();   /* O26 */
    if (prm_open) return;
    if (locked && pin_set) return;
    if (locked) do_unlock();
    menu_open = false;
    int order[W_COUNT];
    for (int a = 0; a < W_COUNT; a++) order[a] = a;
    for (int a = 0; a < W_COUNT; a++)
        for (int b2 = a + 1; b2 < W_COUNT; b2++)
            if (wins[order[b2]].z > wins[order[a]].z) { int t = order[a]; order[a] = order[b2]; order[b2] = t; }
    int found = -1;
    for (int oi = 0; oi < W_COUNT; oi++) {
        int idx = order[oi]; win_t *wn = &wins[idx];
        if (!wn->open || wn->minimized) continue;
        if (in_rect(px, py, wn->x, wn->y, wn->w, wn->h)) { found = idx; break; }
    }
    ctx_tgt_valid = false;
    if (found == W_FILES) {
        win_t *wn = &wins[W_FILES];
        int ry = py - (wn->y + 24);
        const char *cwd = vfs_getcwd();
        bool up = !(cwd[0] == '/' && cwd[1] == 0);
        if (ry >= 36) {
            u32 row = (u32)(ry - 36) / 18;
            u32 cap = (u32)(wn->h - 76) / 18; if (cap < 4) cap = 4;
            if (!(up && row == 0)) {
                u32 eidx = up ? row - 1 : row;
                char name[64]; u64 fsz = 0; bool isdir = false;
                if (eidx < cap && files_entry(cwd, eidx, name, &fsz, &isdir)) {
                    u32 n = 0;
                    while (name[n] && n < 63) { ctx_tgt[n] = name[n]; n++; }
                    ctx_tgt[n] = 0;
                    ctx_tgt_dir = isdir; ctx_tgt_valid = true;
                }
            }
        }
        ctx_kind = 1;
    } else if (found >= 0 || py >= task_y()) {
        if (ctx_open) { ctx_open = false; ctx_hover = -1; render_all(); }
        return;
    } else {
        int nic = icon_count();
        for (int i = 0; i < nic; i++) {
            int x, y, w, h; icon_rect(i, &x, &y, &w, &h);
            if (in_rect(px, py, x, y, w, h)) {
                if (ctx_open) { ctx_open = false; ctx_hover = -1; render_all(); }
                return;
            }
        }
        ctx_kind = 0;
    }
    ctx_build(ctx_kind, ctx_tgt_valid);
    ctx_x = px; if (ctx_x + CTX_W > scr_w() - 2) ctx_x = scr_w() - CTX_W - 2;
    ctx_y = py; if (ctx_y + ctx_h() > task_y() - 2) ctx_y = task_y() - ctx_h() - 2;
    if (ctx_y < 28) ctx_y = 28;
    ctx_open = true;
    wm_log(ctx_kind == 0 ? "ctx open desktop" : "ctx open files");
    render_all();
}

static void render_pp(void) {
    if (!pp_open) return;
    int w = 400, h = 96, x = (scr_w() - w) / 2, y = 280;
    win_fill(x, y, w, h, PANEL);
    border_rounded(x, y, w, h, ACCENT);
    const char *title = pp_mode == 1 ? "设置新 PIN (4-6 位数字)" :
                        pp_mode == 2 ? "输入当前 PIN" : "输入新 PIN (留空删除)";
    txt(x + 14, y + 10, title, GOLD);
    rect(x + 14, y + 36, w - 28, 24, 0x000a141c);
    border(x + 14, y + 36, w - 28, 24, FRAME);
    char in[12]; u32 m = 0;
    for (int i = 0; i < pp_len && m < 10; i++) in[m++] = '*';
    in[m++] = '_'; in[m] = 0;
    txt(x + 20, y + 40, in, BAR_FG);
    txt(x + 14, y + 70, "Enter: confirm    Esc: cancel", DIM);
}
static void pp_save_new(void) {
    pp_buf[pp_len] = 0;
    pin_make_salt();
    pin_digest(pp_buf, pin_hash);
    pin_set = true;
    cfg_save();
    wm_log("pin set");
}
static bool pp_key(u8 code) {
    if (code == KEY_ESC) { pp_open = false; wm_log("pin prompt cancel"); render_all(); return true; }
    if (code == KEY_ENTER) {
        pp_buf[pp_len] = 0;
        if (pp_mode == 2) {
            if (pin_matches(pp_buf)) { pp_mode = 3; pp_len = 0; pp_buf[0] = 0; wm_log("pin verified"); }
            else { pp_open = false; wm_log("pin verify failed"); }
        } else if (pp_mode == 3 && pp_len == 0) {
            pin_set = false; pin_hash[0] = 0; cfg_save();
            pp_open = false; wm_log("pin removed");
        } else if (pp_len >= 4 && pp_len <= 6) {
            pp_save_new(); pp_open = false;
        } else { pp_open = false; wm_log("pin set failed"); }
        render_all(); return true;
    }
    if (code == KEY_BACKSPACE) {
        if (pp_len > 0) { pp_buf[--pp_len] = 0; render_all(); }
        return true;
    }
    int dig = -1;
    if (code >= KEY_1 && code <= KEY_9) dig = 1 + (code - KEY_1);
    else if (code == KEY_0) dig = 0;
    if (dig >= 0 && pp_len < 8) { pp_buf[pp_len++] = (char)('0' + dig); pp_buf[pp_len] = 0; render_all(); }
    return true;
}

/* ---------------- pointer handling ---------------- */
static bool in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}
static void menu_action(int i) {
    menu_open = false;
    switch (i) {
        case 0: wm_open_app(W_TERM); return;
        case 1: focus_user(); return;
        case 2: wm_open_app(W_FILES); return;
        case 3: wm_open_app(W_SYSTEM); return;
        case 4: wm_open_app(W_BROWSER); return;
        case 5: wm_open_app(W_STORE); return;
        case 6: wm_open_app(W_EDITOR); return;
        case 7: wm_open_app(W_HELP); return;
        case 8: wm_open_app(W_SETTINGS); return;
        case 9: wm_open_app(W_AI); return;
        case 10: wm_log("menu reboot"); system_reboot(); return;
        case 11: locked = true; wm_log("lock"); render_all(); return;
        case 12: wm_log("menu poweroff");
                if (!acpi_poweroff()) { wm_log("menu poweroff failed"); render_all(); }
                return;
    }
}
static void wm_press(int px, int py) {
    last_activity = rtc_epoch();   /* O26 */
    {   /* s93: IME candidate mouse pick (bar is topmost overlay) */
        ime_bar_ensure();
        if (!locked && ime_bar_last[3] && ime_hit_ctx >= 0 &&
            py >= ime_bar_last[1] && py < ime_bar_last[1] + 18) {
            for (int i = 0; i < ime_hit_n; i++) {
                if (px >= ime_hit_x[i] && px < ime_hit_x[i] + ime_hit_w[i]) {
                    int ctx = ime_hit_ctx;
                    if (ime_svc_click_candidate(ctx, i)) {
                        char pb2[16];
                        if (ctx == IME_CTX_TERM && wm_ime_term_active()) {
                            int pn = ime_svc_take_pending(ctx, pb2);
                            if (pn > 0) input_dev_ime_inject_push(pb2, pn);
                        } else if (ctx == IME_CTX_TERM) {
                            /* kernel shell drains pending in shell_poll */
                        } else if (ctx == IME_CTX_PRM) {
                            int pn = ime_svc_take_pending(ctx, pb2);
                            for (int j = 0; j < pn && prm_len < 40; j++)
                                prm_buf[prm_len++] = pb2[j];
                            prm_buf[prm_len] = 0;
                        }
                        /* editor/ai/browser/user drain at render/poll */
                        render_all();
                    }
                    return;
                }
            }
        }
    }
    if (prm_open) return;
    if (locked && pin_set) { auth_fail = false; return; }   /* gated: clicks do not unlock */
    if (locked) do_unlock();
    {   /* toast cards: a click dismisses just that card */
        int shown = 0;
        for (int i = 0; i < NOTIF_MAX; i++) if (notif_on[i]) {
            int x = scr_w() - 332, y = 34 + shown * 52;
            if (in_rect(px, py, x, y, 320, 44)) {
                notif_on[i] = false;
                if (unread > 0) unread--;
                wm_log("notify dismiss");
                render_all();
                return;
            }
            shown++;
        }
    }
    if (ctx_open) {
        if (in_rect(px, py, ctx_x, ctx_y, CTX_W, ctx_h())) {
            int i = (py - ctx_y - 4) / CTX_IH;
            if (i >= 0 && i < ctx_n) ctx_action(ctx_id[i]);
            return;
        }
        ctx_open = false; ctx_hover = -1;
        wm_log("ctx close");
        /* fall through: the same click still acts */
    }
    if (menu_open) {
        int mx, my, mw, mh; menu_rect(&mx, &my, &mw, &mh);
        if (in_rect(px, py, mx, my, mw, mh)) {
            for (int i = 0; i < MENU_ITEMS; i++) {
                int ix, iy, iw, ih;
                if (i < 10) tile_rect(i, &ix, &iy, &iw, &ih);
                else action_rect(i, &ix, &iy, &iw, &ih);
                if (in_rect(px, py, ix, iy, iw, ih)) { menu_action(i); return; }
            }
            return;   /* padding click: keep the menu open */
        }
        if (py >= task_y() && px < 96) { menu_open = false; wm_log("menu close"); render_all(); return; }
        menu_open = false; wm_log("menu close"); render_all();
        /* fall through: the same click still acts */
    }
    if (py >= task_y()) {
        if (px < 96) { menu_open = true; wm_log("menu open"); render_all(); return; }
        if (px >= scr_w() - 268 && px < scr_w() - 160) {
            bool had = unread > 0;
            for (int i = 0; i < NOTIF_MAX; i++) notif_on[i] = false;
            unread = 0;
            if (had) wm_log("notify clear");
            render_all();
            return;
        }
        for (int i = 0; i < 5; i++) {
            int x, y, w, h; task_rect(i, &x, &y, &w, &h);
            if (in_rect(px, py, x, y, w, h)) { task_click(i); return; }
        }
        return;
    }
    /* topmost window first */
    int order[W_COUNT];
    for (int a = 0; a < W_COUNT; a++) order[a] = a;
    for (int a = 0; a < W_COUNT; a++)
        for (int b2 = a + 1; b2 < W_COUNT; b2++)
            if (wins[order[b2]].z > wins[order[a]].z) { int t = order[a]; order[a] = order[b2]; order[b2] = t; }
    for (int oi = 0; oi < W_COUNT; oi++) {
        int idx = order[oi]; win_t *wn = &wins[idx];
        if (!wn->open || wn->minimized) continue;
        if (!in_rect(px, py, wn->x, wn->y, wn->w, wn->h)) continue;
        if (in_rect(px, py, wn->x + wn->w - 26, wn->y + 4, 18, 16)) {
            /* N4: an extended-events window gets a close-request (type 5)
               and decides itself; legacy windows close immediately. */
            if (idx >= W_USER0 && wn->ev_ext) { evq_push(wn, 5, 0, 0, 0); focus_app(idx); return; }
            close_app(idx); return;
        }
        if (in_rect(px, py, wn->x + wn->w - 52, wn->y + 4, 18, 16)) { minimize_app(idx); return; }
        if (idx < W_USER0 && in_rect(px, py, wn->x + wn->w - 78, wn->y + 4, 18, 16)) { toggle_maximize(idx); return; }
        if (py < wn->y + 24) {
            /* title bar: a second press within 1.5 s toggles maximize */
            static int dt_win = -1, dt_x, dt_y; static u64 dt_tick;
            u64 now = sched_ticks_count();
            if (idx < W_USER0 && dt_win == idx && now - dt_tick <= 150 &&
                px - dt_x >= -6 && px - dt_x <= 6 && py - dt_y >= -6 && py - dt_y <= 6) {
                dt_win = -1;
                toggle_maximize(idx);
                return;
            }
            dt_win = idx; dt_x = px; dt_y = py; dt_tick = now;
            if (wn->maxed) { focus_app(idx); return; }   /* maximized windows do not drag */
            drag_win = idx; drag_dx = px - wn->x; drag_dy = py - wn->y;
            wins[idx].z = ++z_top; active_win = idx;
            render_all();
            return;
        }
        if (idx >= W_USER0) { if (!wn->ev_ext) { wn->ev_click = true; wn->ev_x = px - wn->x; wn->ev_y = py - (wn->y + 24); } }   /* N4: ev_ext windows get the press as a type-4 event from wm_poll's state diff instead */
        else if (idx == W_BROWSER) browser_click(px - wn->x, py - (wn->y + 24), wn->w, wn->h);
        else if (idx == W_STORE) store_click(px - wn->x, py - (wn->y + 24), wn->w, wn->h);
        else if (idx == W_EDITOR) editor_click(px - wn->x, py - (wn->y + 24), wn->w, wn->h);
        else if (idx == W_AI) ai_click(px - wn->x, py - (wn->y + 24), wn->w, wn->h);
        else if (idx == W_FILES) {
            int fh = files_click(px - wn->x, py - (wn->y + 24));
            if (fh == 1) { render_all(); return; }
            if (fh == 2) return;
        }
        else if (idx == W_SYSTEM) {
            sysmon_log = !sysmon_log;
            wm_log(sysmon_log ? "sysmon log" : "sysmon stats");
            render_all(); return;
        }
        else if (idx == W_SETTINGS) {
            if (settings_click(px - wn->x, py - (wn->y + 24))) { render_all(); return; }
        }
        else if (idx == W_TERM) {
            if (in_rect(px, py, wn->x + wn->w - 38, wn->y + 58, 30, 22)) { tty_scroll(8); return; }
            if (in_rect(px, py, wn->x + wn->w - 38, wn->y + wn->h - 28, 30, 22)) { tty_scroll(-8); return; }
            focus_app(idx);
            if (shell_user_shell_running()) { kbd_set_user_focus(true); wm_log("focus user"); }
            return;
        }
        focus_app(idx);
        return;
    }
    { int nic = icon_count();
    for (int i = 0; i < nic; i++) {
        int x, y, w, h; icon_rect(i, &x, &y, &w, &h);
        if (in_rect(px, py, x, y, w, h)) {
            /* Ubuntu-style: first click selects, a second click on the
               same icon within 1.5 s opens it (O18). */
            u64 now = sched_ticks_count();
            if (di_icon == i && now - di_tick <= 250 &&
                px - di_x >= -6 && px - di_x <= 6 && py - di_y >= -6 && py - di_y <= 6) {
                di_icon = -1; sel_icon = i;
                icon_click(i);
            } else {
                di_icon = i; di_x = px; di_y = py; di_tick = now;
                if (sel_icon != i) {
                    sel_icon = i;
                    char b[24]; u32 n = 0; n = cats(b, n, "icon select "); n = catu(b, n, (u64)i);
                    wm_log(b);
                }
                render_all();
            }
            return;
        }
    } }
    sel_icon = -1;
    focus_terminal();
}

/* Wheel routing follows the pointer, like clicks: the topmost open
   window under the cursor gets it; over bare desktop the tty panel
   scrolls its scrollback; anywhere else it is dropped. */
static void wm_wheel_log(const char *tgt, int dz) {
    char b[48]; u32 n = 0;
    n = cats(b, n, "wheel "); n = cats(b, n, tgt); n = cats(b, n, " dz=");
    if (dz < 0) { b[n++] = '-'; dz = -dz; }
    n = catu(b, n, (u64)dz);
    wm_log(b);
}
static void wm_wheel(int px, int py, int dz) {
    int order[W_COUNT];
    for (int a = 0; a < W_COUNT; a++) order[a] = a;
    for (int a = 0; a < W_COUNT; a++)
        for (int b2 = a + 1; b2 < W_COUNT; b2++)
            if (wins[order[b2]].z > wins[order[a]].z) { int t = order[a]; order[a] = order[b2]; order[b2] = t; }
    for (int oi = 0; oi < W_COUNT; oi++) {
        int idx = order[oi]; win_t *wn = &wins[idx];
        if (!wn->open || wn->minimized) continue;
        if (!in_rect(px, py, wn->x, wn->y, wn->w, wn->h)) continue;
        if (idx == W_BROWSER) { browser_wheel(dz); wm_wheel_log("browser", dz); wm_redraw(); }
        else if (idx == W_EDITOR) { editor_wheel(dz); wm_wheel_log("editor", dz); wm_redraw(); }
        else if (idx == W_AI) { ai_wheel(dz); wm_wheel_log("ai", dz); wm_redraw(); }
        else if (idx == W_TERM) { tty_scroll(-dz * 3); wm_wheel_log("tty", dz); }
        else if (idx == W_STORE) { extern void store_wheel(int); store_wheel(dz); wm_wheel_log("store", dz); wm_redraw(); }
        else wm_wheel_log("ignored", dz);
        return;
    }
    wm_wheel_log("dropped", dz);
}

void wm_poll(void) {
    if (!wm_ready) return;
    {   /* taskbar clock: repaint its zone once per RTC second */
        static int last_sec = -1;
        int yy, mo, dd, hh, mi, ss;
        rtc_read(&yy, &mo, &dd, &hh, &mi, &ss);
        if (ss != last_sec) {
            bool first = last_sec < 0;
            last_sec = ss;
            /* The data volume takes over the fs root after the first
               renders; retry the settings load once per second until
               /SYS.CFG reads, then repaint in the loaded theme. */
            if (!cfg_loaded && fs_is_mounted() && cfg_load()) {
                cfg_loaded = true;
                render_all();
            } else if (!first && drag_win < 0) draw_clock();
            {   /* O52: Geph supervisor tick; repaint on state change */
                static int last_gst = -1;
                geph_poll();
                int gst = geph_status();
                if (last_gst >= 0 && gst != last_gst) render_all();
                last_gst = gst;
            }
#ifdef LONGOS_DIAG_INPUT
            if (locked) diag_input_draw();
#endif
            {   /* O26: mouse movement counts as activity; auto-lock on idle */
                static int lx = -1, ly = -1;
                int mx = mouse_x(), my = mouse_y();
                if (lx >= 0 && (mx != lx || my != ly)) last_activity = rtc_epoch();
                lx = mx; ly = my;
                if (!last_activity) last_activity = rtc_epoch();
                if (!locked && alock_min > 0 && rtc_epoch() - last_activity >= (u64)alock_min * 60) {
                    locked = true; pin_try_len = 0; auth_fail = false;
                    wm_log("autolock");
                    render_all();
                }
            }
        }
    }
    int px = mouse_x(), py = mouse_y();
    if (menu_open) {
        int hov = -1;
        for (int i = 0; i < MENU_ITEMS; i++) {
            int ix, iy, iw, ih;
            if (i < 10) tile_rect(i, &ix, &iy, &iw, &ih);
            else action_rect(i, &ix, &iy, &iw, &ih);
            if (in_rect(px, py, ix, iy, iw, ih)) { hov = i; break; }
        }
        if (hov != menu_hover) { menu_hover = hov; render_all(); }
    } else if (menu_hover != -1) menu_hover = -1;
    {   /* O22: toast expiry on the RTC second boundary */
        static int last_hsec = -1;
        int hyy, hmo, hdd, hhh, hmi, hss;
        rtc_read(&hyy, &hmo, &hdd, &hhh, &hmi, &hss);
        if (hss != last_hsec) {
            last_hsec = hss;
            u64 now = rtc_epoch();
            bool ch = false;
            for (int i = 0; i < NOTIF_MAX; i++)
                if (notif_on[i] && now >= notif_until[i]) { notif_on[i] = false; ch = true; }
            if (ch) render_all();
        }
    }
    if (ctx_open) {
        int hov = -1;
        if (in_rect(px, py, ctx_x, ctx_y, CTX_W, ctx_h())) {
            hov = (py - ctx_y - 4) / CTX_IH;
            if (hov < 0 || hov >= ctx_n) hov = -1;
        }
        if (hov != ctx_hover) { ctx_hover = hov; render_all(); }
    }
    if (mouse_take_press(2)) wm_rpress(px, py);
    if (mouse_take_press(1)) wm_press(px, py);
    int wz = mouse_take_wheel();
    if (wz) wm_wheel(px, py, wz);
    if (drag_win >= 0) {
        if (mouse_buttons() & 1) {
            win_t *wn = &wins[drag_win];
            int nx = px - drag_dx, ny = py - drag_dy;
            if (nx < 0) nx = 0;
            if (ny < 28) ny = 28;
            if (nx > scr_w() - wn->w) nx = scr_w() - wn->w;
            if (ny > task_y() - wn->h) ny = task_y() - wn->h;
            if (nx != wn->x || ny != wn->y) {
                int ox = wn->x, oy = wn->y, ow = wn->w, oh = wn->h;
                wn->x = nx; wn->y = ny;
                repaint_vacated(ox, oy, ow, oh);
            }
        } else {
            char b[32]; u32 n = 0; n = cats(b, n, "drag "); n = cats(b, n, wins[drag_win].key);
            wm_log(b);
            drag_win = -1;
        }
    }
    {   /* N4: extended mouse events, generated from pointer/button
           state diffs and delivered to the topmost extended user
           window under the pointer (content area only). Press edges
           were consumed above, but mouse_buttons() still reflects
           the new state here, so one diff covers press, release and
           move uniformly. */
        static int n4_mx = -1, n4_my = -1; static u8 n4_btns = 0;
        u8 btns = mouse_buttons();
        if (px != n4_mx || py != n4_my || btns != n4_btns) {
            bool moved_only = (btns == n4_btns);
            int order[W_COUNT];
            for (int a = 0; a < W_COUNT; a++) order[a] = a;
            for (int a = 0; a < W_COUNT; a++)
                for (int b2 = a + 1; b2 < W_COUNT; b2++)
                    if (wins[order[b2]].z > wins[order[a]].z) { int t = order[a]; order[a] = order[b2]; order[b2] = t; }
            for (int oi = 0; oi < W_COUNT; oi++) {
                int idx = order[oi]; win_t* wn = &wins[idx];
                if (!wn->open || wn->minimized) continue;
                if (!in_rect(px, py, wn->x, wn->y, wn->w, wn->h)) continue;
                if (idx >= W_USER0 && wn->ev_ext && py >= wn->y + 24)
                    evq_push_mouse(wn, (u32)(px - wn->x), (u32)(py - (wn->y + 24)), btns, moved_only);
                break;   /* topmost window under the pointer only */
            }
            n4_mx = px; n4_my = py; n4_btns = btns;
        }
    }
    (void)mouse_take_release(1);
}

/* ---------------- public entry points ---------------- */
bool wm_capture_key(u8 code, u8 mods) {
    if (!wm_ready) return false;
    last_activity = rtc_epoch();   /* O26: any key counts as activity for auto-lock */
    if (locked && pin_set) {   /* O23 gate: keys feed the PIN field only */
        auth_fail = false;
        if (code == KEY_ENTER) {
            if (pin_try_len > 0) {
                pin_try[pin_try_len] = 0;
                if (pin_matches(pin_try)) {
                    pin_try_len = 0; pin_try[0] = 0;
                    wm_log("auth ok");
                    do_unlock();
                } else {
                    pin_try_len = 0; pin_try[0] = 0;
                    auth_fail = true;
                    wm_log("auth fail");
                }
            }
            render_all(); return true;
        }
        if (code == KEY_BACKSPACE) {
            if (pin_try_len > 0) pin_try[--pin_try_len] = 0;
            render_all(); return true;
        }
        int dig = -1;
        if (code >= KEY_1 && code <= KEY_9) dig = 1 + (code - KEY_1);
        else if (code == KEY_0) dig = 0;
        if (dig >= 0 && pin_try_len < 8) { pin_try[pin_try_len++] = (char)('0' + dig); pin_try[pin_try_len] = 0; render_all(); }
        return true;
    }
    if (locked) { do_unlock(); render_all(); return false; }
    if (pp_open) return pp_key(code);
    if (prm_open) {
        if (prm_kind == 0 || prm_kind == 1) {   /* D2: rename/user-name take IME */
            ime_svc_key_t ik;
            if (ime_svc_key(IME_CTX_PRM, code, mods, &ik)) {
                for (int j = 0; j < ik.nutf8 && prm_len < 40; j++) prm_buf[prm_len++] = ik.utf8[j];
                prm_buf[prm_len] = 0;
                render_all(); return true;
            }
        }
        if (code == KEY_ESC) { prm_open = false; wm_log(prm_kind == 1 ? "user name cancel" : (prm_kind >= 2 ? "account cancel" : "ctx rename cancel")); render_all(); return true; }
        if (code == KEY_ENTER) {
            if (prm_kind == 7 || prm_kind == 8) {   /* O35: set-the-clock chain */
                bool digits = prm_len > 0;
                for (int z = 0; z < prm_len; z++) if (prm_buf[z] < '0' || prm_buf[z] > '9') digits = false;
                if (prm_kind == 7) {
                    int v[8]; for (int z = 0; z < 8; z++) v[z] = (z < prm_len) ? prm_buf[z] - '0' : -1;
                    int yy = digits && prm_len == 8 ? v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3] : 0;
                    int mo = digits && prm_len == 8 ? v[4] * 10 + v[5] : 0;
                    int dd = digits && prm_len == 8 ? v[6] * 10 + v[7] : 0;
                    if (yy >= 2020 && yy <= 2099 && mo >= 1 && mo <= 12 && dd >= 1 && dd <= 31) {
                        tset_y = yy; tset_mo = mo; tset_d = dd;
                        int hh, mi, ss, y2, m2, d2; rtc_read(&y2, &m2, &d2, &hh, &mi, &ss);
                        prm_kind = 8; prm_len = 0;
                        prm_buf[prm_len++] = (char)('0' + hh / 10); prm_buf[prm_len++] = (char)('0' + hh % 10);
                        prm_buf[prm_len++] = (char)('0' + mi / 10); prm_buf[prm_len++] = (char)('0' + mi % 10);
                        prm_buf[prm_len++] = (char)('0' + ss / 10); prm_buf[prm_len++] = (char)('0' + ss % 10);
                        prm_buf[prm_len] = 0;
                        wm_log("time step");
                    } else { prm_open = false; wm_log("time invalid"); }
                } else {
                    int v[6]; for (int z = 0; z < 6; z++) v[z] = (z < prm_len) ? prm_buf[z] - '0' : -1;
                    int hh = digits && prm_len == 6 ? v[0] * 10 + v[1] : -1;
                    int mi = digits && prm_len == 6 ? v[2] * 10 + v[3] : -1;
                    int ss = digits && prm_len == 6 ? v[4] * 10 + v[5] : -1;
                    prm_open = false;
                    if (hh >= 0 && hh <= 23 && mi >= 0 && mi <= 59 && ss >= 0 && ss <= 59) {
                        rtc_write(tset_y, tset_mo, tset_d, hh, mi, ss);
                        int y2, m2, d2, h2, i2, s2; rtc_read(&y2, &m2, &d2, &h2, &i2, &s2);
                        char b[40]; u32 n = 0;
                        n = cats(b, n, "[TIME] now "); n = catu(b, n, (u64)y2); b[n++] = '-';
                        n = catu2(b, n, (u64)m2); b[n++] = '-'; n = catu2(b, n, (u64)d2); b[n++] = ' ';
                        n = catu2(b, n, (u64)h2); b[n++] = ':'; n = catu2(b, n, (u64)i2); b[n++] = ':'; n = catu2(b, n, (u64)s2);
                        b[n] = 0; serial_text(b); serial_text("\r\n");
                        wm_log("time set");
                    } else wm_log("time invalid");
                }
                render_all(); return true;
            }
            if (prm_kind == 9) {   /* O53: Geph secret key, single masked step */
                if (prm_len > 0) {   /* empty step keeps the old key */
                    u32 z = 0; while (prm_buf[z] && z < 47) { geph_f_key[z] = prm_buf[z]; z++; } geph_f_key[z] = 0;
                }
                prm_open = false;
                if (geph_f_key[0]) { geph_config_save(geph_f_key); wm_log("geph creds set"); }
                else wm_log("geph creds failed");
                render_all(); return true;
            }
            if (prm_kind >= 10 && prm_kind <= 12) {   /* AI milestone: endpoint/key/model forms */
                int field = prm_kind - 10;
                if (!(field == 1 && prm_len == 0)) ai_cfg_set(field, prm_buf);   /* empty key step keeps the old key */
                prm_open = false;
                wm_log("ai cfg set");
                render_all(); return true;
            }
            if (prm_kind >= 2 && prm_kind <= 6) {   /* O32: account form chain */
                if (prm_kind == 4) {                      /* port step: digits, empty = keep/143 */
                    if (prm_len > 0) { u32 v = 0; for (int z = 0; prm_buf[z]; z++) if (prm_buf[z] >= '0' && prm_buf[z] <= '9') v = v * 10 + (u32)(prm_buf[z] - '0'); acct_f_port = v ? (u16)v : 143; }
                } else if (!(prm_kind == 6 && prm_len == 0)) {   /* empty password step keeps the old one */
                    char *dst = prm_kind == 2 ? acct_f_email : prm_kind == 3 ? acct_f_host : prm_kind == 5 ? acct_f_user : acct_f_pass;
                    u32 cap = prm_kind == 3 ? 63 : 47;
                    u32 z = 0; while (prm_buf[z] && z < cap) { dst[z] = prm_buf[z]; z++; } dst[z] = 0;
                }
                if (prm_kind < 6) {
                    prm_kind++;
                    const char *nx = "";
                    if (prm_kind == 3) nx = acct_f_host;
                    else if (prm_kind == 5) nx = acct_f_user;
                    else if (prm_kind == 4 && acct_f_port) {   /* port step prefill */
                        static char pb[8]; int pl = 0; u32 v = acct_f_port; char rv[8]; int rl = 0;
                        while (v) { rv[rl++] = (char)('0' + v % 10); v /= 10; }
                        while (rl) pb[pl++] = rv[--rl];
                        pb[pl] = 0; nx = pb;
                    }
                    prm_len = 0; while (nx[prm_len]) { prm_buf[prm_len] = nx[prm_len]; prm_len++; }
                    prm_buf[prm_len] = 0;
                    wm_log("account step");
                } else {
                    prm_open = false;
                    if (acct_f_email[0] && acct_f_host[0] && acct_f_user[0]) {
                        accounts_set(acct_f_email, acct_f_host, acct_f_port, acct_f_user, acct_f_pass);
                        accounts_save();
                        wm_log("account set");
                    } else wm_log("account failed");
                }
                render_all(); return true;
            }
            prm_open = false;
            if (prm_kind == 1) {   /* O26: user name (<=16 chars) */
                if (prm_len > 0) {
                    int n2 = prm_len < 16 ? prm_len : 16;
                    for (int k = 0; k < n2; k++) cfg_user[k] = prm_buf[k];
                    cfg_user[n2] = 0;
                    cfg_save();
                    wm_log("user name set");
                } else wm_log("user name failed");
            } else {
                char oldp[128], newp[128];
                ctx_join(oldp, ctx_dir(), prm_old);
                ctx_join(newp, ctx_dir(), prm_buf);
                if (prm_len > 0 && vfs_rename(oldp, newp) == 0) wm_log("ctx renamed");
                else wm_log("ctx rename failed");
            }
            render_all(); return true;
        }
        if (code == KEY_BACKSPACE) {
            if (prm_len > 0) {
                int n = 1;
                if (prm_kind == 0 || prm_kind == 1)
                    while (prm_len - n > 0 && n < 3 && ((u8)prm_buf[prm_len - n] & 0xC0) == 0x80) n++;
                prm_len -= n; prm_buf[prm_len] = 0; render_all();
            }
            return true;
        }
        char c = 0;
        bool sh = (mods & 0x22) != 0;
        if (prm_kind >= 10) {   /* AI cfg forms: full URL/key character set */
            if (code >= KEY_A && code <= KEY_Z) { char lc = (char)('a' + (code - KEY_A)); c = sh ? (char)(lc - 32) : lc; }
            else if (code >= KEY_1 && code <= KEY_9) c = sh ? "!@#$%^&*("[code - KEY_1] : (char)('1' + (code - KEY_1));
            else if (code == KEY_0) c = sh ? ')' : '0';
            else if (code == KEY_MINUS) c = sh ? '_' : '-';
            else if (code == KEY_EQUAL) c = sh ? '+' : '=';
            else if (code == KEY_SLASH) c = sh ? '?' : '/';
            else if (code == KEY_DOT) c = sh ? '>' : '.';
            else if (code == KEY_COMMA) c = sh ? '<' : ',';
            else if (code == KEY_SEMICOLON) c = sh ? ':' : ';';
            else if (code == KEY_LBRACKET) c = sh ? '{' : '[';
            else if (code == KEY_RBRACKET) c = sh ? '}' : ']';
            else if (code == KEY_BACKSLASH) c = sh ? '|' : '\\';
            else if (code == KEY_APOSTROPHE) c = sh ? '"' : '\'';
            else if (code == KEY_GRAVE) c = sh ? '~' : '`';
        }
        else if (code >= KEY_A && code <= KEY_Z) { char lc = (char)('a' + (code - KEY_A)); c = sh ? (char)(lc - 32) : lc; }
        else if (code == KEY_2 && sh && prm_kind >= 2) c = '@';   /* before the digit branch: shift+2 is '@', not '2' */
        else if (code >= KEY_1 && code <= KEY_9) c = (char)('1' + (code - KEY_1));
        else if (code == KEY_0) c = '0';
        else if (code == KEY_DOT) c = '.';
        else if (code == KEY_MINUS) c = sh ? '_' : '-';
        else if (code == KEY_SPACE && prm_kind == 1) c = ' ';
        if (c && prm_len < (prm_kind >= 10 ? 160 : 40)) { prm_buf[prm_len++] = c; prm_buf[prm_len] = 0; render_all(); }
        return true;
    }
    if (active_win == W_BROWSER) return browser_key(code, mods);
    if (active_win == W_STORE) return store_key(code, mods);
    if (active_win == W_EDITOR) return editor_key(code, mods);
    if (active_win == W_AI) return ai_key(code, mods);
    return false;
}
void wm_redraw(void) { if (wm_ready) render_all(); }

/* GPU accel (B): the present thread may only blit browser content
   directly when the browser is topmost -- activation raises z, so the
   active window is never covered. Otherwise only the shadow is
   updated and the next render_all (on activation) replays it. */
int desktop_browser_topmost(void) {
    win_t *wb = &wins[W_BROWSER];
    return active_win == W_BROWSER && wb->open && !wb->minimized;
}

/* GPU accel (B): toasts are a persistent overlay (~8 s) drawn after
   the windows by render_all; a present-thread blit would otherwise
   erase a visible toast until the next event-driven repaint. */
void desktop_render_toasts(void) { render_toasts(); }

void desktop_draw(void) {
    if (!wm_ready) wm_init();
    render_all();
}

/* WM batch: a window that redraws itself outside render_all (the
   desktop_tick self-refresh blocks below) breaks the painter's
   algorithm for anything stacked above it - the real-machine report
   had the System Monitor's per-tick refresh painted straight over
   the Settings/Store windows covering it. After a self-refresh,
   recomposite every open window above the refreshed one that
   overlaps it, in ascending z order. */
static void repaint_above(int idx) {
    win_t *base = &wins[idx];
    int order[W_COUNT];
    for (int a = 0; a < W_COUNT; a++) order[a] = a;
    for (int a = 0; a < W_COUNT; a++)
        for (int b = a + 1; b < W_COUNT; b++)
            if (wins[order[b]].z < wins[order[a]].z) { int t = order[a]; order[a] = order[b]; order[b] = t; }
    for (int oi = 0; oi < W_COUNT; oi++) {
        int i = order[oi];
        win_t *wn = &wins[i];
        if (i == idx || !wn->open || wn->minimized || wn->z <= base->z) continue;
        if (wn->x >= base->x + base->w || base->x >= wn->x + wn->w ||
            wn->y >= base->y + base->h || base->y >= wn->y + wn->h) continue;
        render_window(i);
    }
}

void desktop_tick(void) {
    if (!wm_ready) return;
    {   /* D2: candidate bar follows service state fed by the terminal
           gate or the ime_key syscall, which never pass wm_capture_key */
        static u32 ime_gen_seen;
        static u32 ime_gen_magic;
        if (ime_gen_magic != 0x494D4534u) { ime_gen_seen = ime_svc_gen(); ime_gen_magic = 0x494D4534u; }
        u32 g = ime_svc_gen();
        if (g != ime_gen_seen) { ime_gen_seen = g; if (!locked) render_all(); }
    }
    browser_tick();   /* O41-3b FIRST: JS timers must not queue behind bt/wifi polls */
    /* live status in the top bar */
    int w = scr_w();
    char b[64]; u32 n = 0;
    n = cats(b, n, "up ");          n = catu(b, n, sched_ticks_count() / 100);
    n = cats(b, n, "s   free ");    n = catu(b, n, pmm_free_pages() >> 8);
    n = cats(b, n, " MB   threads "); n = catu(b, n, sched_thread_count());
    /* o149: this text changes at most once a second (uptime) and
       usually not at all between beats; redrawing it every beat
       dirtied a 360x26 strip twice a second for nothing. Only
       repaint when the string actually changed. (render_top() must
       NOT be gated this way - it repaints the whole bar background
       first, so skipping the text there would erase it.) */
    static char last_b[64]; static u32 last_n;
    if (n != last_n || __builtin_memcmp(b, last_b, n) != 0) {
        __builtin_memcpy(last_b, b, n); last_n = n;
        rect(w - 360, 0, 360, 26, BAR_BG);
        txt(w - 352, 5, b, BAR_FG);
    }
    /* O30: consume Bluetooth HCI events; repaint the BT settings page
     * when the scan state changes. */
    bt_poll();
    {
        win_t *ws = &wins[W_SETTINGS];
        if (ws->open && !ws->minimized && settings_page == 12) {
            static int last_bt = -1;
            int cur = (bt_scanning() ? 100 : 0) + (int)bt_dev_count();
            if (cur != last_bt) {
                last_bt = cur;
                rect(ws->x + 2, ws->y + 26, ws->w - 4, ws->h - 28, console_bg());
                settings_content(ws);
                repaint_above(W_SETTINGS);   /* WM batch: self-refresh must not paint over windows above */
            }
        }
    }
    wifi_poll(); virtio_gpu_flush();
    {
        win_t *ws = &wins[W_SETTINGS];
        if (ws->open && !ws->minimized && settings_page == 13) {
            static int last_wf = -1;
            int cur = wifi_state() * 64 + (wifi_state() == WIFI_SCANNING ? 1 : 0);
            if (cur != last_wf) {
                last_wf = cur;
                rect(ws->x + 2, ws->y + 26, ws->w - 4, ws->h - 28, console_bg());
                settings_content(ws);
                repaint_above(W_SETTINGS);   /* WM batch: self-refresh must not paint over windows above */
            }
        }
    }
    /* system monitor refreshes its numbers while visible */
    win_t *wn = &wins[W_SYSTEM];
    if (wn->open && !wn->minimized) {
        rect(wn->x + 2, wn->y + 26, wn->w - 4, wn->h - 28, console_bg());
        if (sysmon_log) sysmon_log_content(wn); else system_content(wn);
        repaint_above(W_SYSTEM);   /* WM batch: self-refresh must not paint over windows above */
    }
}

/* ---------------- user-process windows (L8) ---------------- */
int wm_gui_open(int tid, const char* title, int x, int y, int w, int h) {
    if (!wm_ready) wm_init();
    for (int i = W_USER0; i < W_COUNT; i++) {
        win_t* wn = &wins[i];
        if (wn->open) continue;
        wn->x = x; wn->y = y; wn->w = w; wn->h = h;
        wn->open = true; wn->minimized = false;
        wn->z = ++z_top; active_win = i;
        wn->owner = tid;
        int k = 0; while (title[k] && k < 27) { wn->titlebuf[k] = title[k]; k++; }
        wn->titlebuf[k] = 0;
        wn->title = wn->titlebuf;
        wn->ev_expose = true; wn->ev_click = false;
        wn->evq_h = 0; wn->evq_t = 0; wn->ev_ext = false;   /* N4: fresh event state per open */
        wm_log("open userwin");
        render_all();
        return i;
    }
    return -1;
}
bool wm_gui_owned(int tid, int handle) {
    return handle >= W_USER0 && handle < W_COUNT && wins[handle].open && wins[handle].owner == tid;
}
int wm_active_user_owner(void) {
    if (active_win >= W_USER0 && active_win < W_COUNT && wins[active_win].open)
        return wins[active_win].owner;
    return -1;
}
bool wm_gui_geom(int handle, int* x, int* y, int* w, int* h, bool* vis) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open) return false;
    win_t* wn = &wins[handle];
    *x = wn->x; *y = wn->y; *w = wn->w; *h = wn->h; *vis = !wn->minimized;
    return true;
}
int wm_gui_event(int handle, u32* type, u32* x, u32* y) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open) return -1;
    win_t* wn = &wins[handle];
    if (wn->ev_click) { wn->ev_click = false; *type = 2; *x = (u32)wn->ev_x; *y = (u32)wn->ev_y; return 2; }
    if (wn->ev_expose) { wn->ev_expose = false; *type = 1; *x = 0; *y = 0; return 1; }
    *type = 0; *x = 0; *y = 0;
    return 0;
}
void wm_gui_close(int tid, int handle) {
    if (wm_gui_owned(tid, handle)) { wins[handle].owner = -1; close_app(handle); }
}
void wm_gui_close_owner(int tid) {
    for (int i = W_USER0; i < W_COUNT; i++)
        if (wins[i].open && wins[i].owner == tid) { wins[i].owner = -1; close_app(i); }
}

/* o110: presented pixel surface. The WM keeps a kernel-owned copy of the
   frame so window moves/exposes recomposite it without the owner
   redrawing; the owner refreshes the copy through wm_gui_canvas +
   wm_gui_canvas_show after updating its shared buffer. */
int wm_gui_canvas_set(int handle, int w, int h) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open) return 0;
    win_t* wn = &wins[handle];
    if (wn->canvas && (wn->cw != w || wn->ch != h)) { kfree(wn->canvas); wn->canvas = 0; }
    if (!wn->canvas) {
        wn->canvas = (u32*)kmalloc((u64)w * (u64)h * 4);
        if (!wn->canvas) return 0;
        wn->cw = w; wn->ch = h;
        for (int i = 0; i < w * h; i++) wn->canvas[i] = 0;
    }
    return 1;
}
u32* wm_gui_canvas(int handle, int* w, int* h) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open || !wins[handle].canvas) return 0;
    if (w) *w = wins[handle].cw;
    if (h) *h = wins[handle].ch;
    return wins[handle].canvas;
}
void wm_gui_canvas_show(int handle) { (void)handle; render_all(); }

/* ---------------- N4: extended events, canvas write, text2 ----------------
   The event ring is produced by wm_poll (mouse), wm_press (close
   box) and the input layer (keys, via wm_gui_offer_key); it is
   consumed only through wm_gui_event_pop (syscall 84). Legacy
   gui_event (43) semantics are untouched. */
static void evq_push(win_t* wn, u32 type, u32 x, u32 y, u32 key) {
    u8 n = (u8)((wn->evq_t + 1) & 15);
    if (n == wn->evq_h) return;   /* full: drop (the app is behind) */
    wn->evq[wn->evq_t].type = type;
    wn->evq[wn->evq_t].x = x;
    wn->evq[wn->evq_t].y = y;
    wn->evq[wn->evq_t].key = key;
    wn->evq_t = n;
}
static void evq_push_mouse(win_t* wn, u32 x, u32 y, u32 btns, bool moved_only) {
    /* consecutive pure moves with an unchanged button state coalesce
       into the tail entry: a fast pointer must not flood the ring */
    if (moved_only && wn->evq_t != wn->evq_h) {
        gui_ev_t* tail = &wn->evq[(wn->evq_t + 15) & 15];
        if (tail->type == 4 && tail->key == btns) { tail->x = x; tail->y = y; return; }
    }
    evq_push(wn, 4, x, y, btns);
}
int wm_gui_event_pop(int handle, u32* type, u32* x, u32* y, u32* key) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open) return -1;
    win_t* wn = &wins[handle];
    wn->ev_ext = true;   /* waiting on the extended API opts the window in */
    if (wn->evq_h != wn->evq_t) {
        gui_ev_t* e = &wn->evq[wn->evq_h];
        wn->evq_h = (u8)((wn->evq_h + 1) & 15);
        *type = e->type; *x = e->x; *y = e->y; *key = e->key;
        return (int)e->type;
    }
    if (wn->ev_click) { wn->ev_click = false; *type = 2; *x = (u32)wn->ev_x; *y = (u32)wn->ev_y; *key = 0; return 2; }
    if (wn->ev_expose) { wn->ev_expose = false; *type = 1; *x = 0; *y = 0; *key = 0; return 1; }
    *type = 0; *x = 0; *y = 0; *key = 0;
    return 0;
}
bool wm_gui_offer_key(u32 code, u8 mods, bool pressed) {
    if (!wm_ready || locked || pp_open || prm_open) return false;   /* desktop modals keep first claim on keys */
    if (active_win < W_USER0 || active_win >= W_COUNT) return false;
    win_t* wn = &wins[active_win];
    if (!wn->open || wn->minimized || !wn->ev_ext) return false;
    evq_push(wn, 3, pressed ? 1 : 0, mods, code);
    return true;
}
int wm_gui_canvas_write(int handle, int dx, int dy, int w, int h, const u32* src, int src_stride) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open || !wins[handle].canvas) return -1;
    win_t* wn = &wins[handle];
    /* clip the destination rect to the canvas; the source rows keep
       the caller's stride, so track the source origin alongside */
    int sx = 0, sy = 0;
    if (dx < 0) { sx = -dx; w += dx; dx = 0; }
    if (dy < 0) { sy = -dy; h += dy; dy = 0; }
    if (w <= 0 || h <= 0 || dx >= wn->cw || dy >= wn->ch) return 0;
    if (dx + w > wn->cw) w = wn->cw - dx;
    if (dy + h > wn->ch) h = wn->ch - dy;
    for (int r = 0; r < h; r++)
        __builtin_memcpy(&wn->canvas[(dy + r) * wn->cw + dx],
                         &src[(sy + r) * src_stride + sx], (u64)w * 4);
    return 0;
}

/* gui_text2: true-type text into a user window's content area.
   Mirrors the browser's draw_text_run geometry (y = line top,
   bx/by glyph origin, advance from fontm) with two simplifications
   for a syscall: ink only (alpha over the current content, no
   background box) and per-pixel clipping to the content rect.
   The whole string renders under ttf_lock: the glyph cache is a
   single shared instance and the returned bits pointer must not be
   evicted mid-blit by the other consumer (the browser). Vector
   glyphs are tried first; codepoints with no vector coverage fall
   back to the bitmap faces (Latin 8x16 / CJK 16x16, nearest-neighbor
   scaled), exactly like the browser. */
static u32 text2_utf8_at(const char* s, int* adv) {
    const u8* p = (const u8*)s;
    if (p[0] < 0x80) { *adv = 1; return p[0]; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { *adv = 2; return ((u32)(p[0] & 0x1F) << 6) | (u32)(p[1] & 0x3F); }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) { *adv = 3; return ((u32)(p[0] & 0x0F) << 12) | ((u32)(p[1] & 0x3F) << 6) | (u32)(p[2] & 0x3F); }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) { *adv = 4; return ((u32)(p[0] & 0x07) << 18) | ((u32)(p[1] & 0x3F) << 12) | ((u32)(p[2] & 0x3F) << 6) | (u32)(p[3] & 0x3F); }
    *adv = 1; return '?';
}
static int wm_gui_text2_impl(int handle, int x, int y, int size, u32 color, const char* utf8, int fam) {
    if (handle < W_USER0 || handle >= W_COUNT || !wins[handle].open) return -1;
    win_t* wn = &wins[handle];
    if (wn->minimized) return 0;   /* dropped, like gui_rect/gui_text */
    if (size < 6) size = 6;
    if (size > 64) size = 64;
    int cx0 = wn->x, cy0 = wn->y + 24, cx1 = wn->x + wn->w, cy1 = wn->y + wn->h;
    int pen = cx0 + x, top = cy0 + y;
    u64 fl = ttf_lock();
    int i = 0;
    while (utf8[i]) {
        int adv_b; u32 cp = text2_utf8_at(utf8 + i, &adv_b); i += adv_b;
        int w = fam ? font_advance_fam(cp, size, fam) : font_advance(cp, size);
        if (w < 0) w = (cp < 0x800) ? (8 * size + 8) / 16 : size;
        int vw = 0, vh = 0, vbx = 0, vby = 0, vadv = 0;
        const u8* vb = fam ? font_vec_glyph_fam(cp, size, &vw, &vh, &vbx, &vby, &vadv, fam)
                           : font_vec_glyph(cp, size, &vw, &vh, &vbx, &vby, &vadv);
        if (vb) {
            for (int yy = 0; yy < vh; yy++) {
                int ay = top + vby + yy;
                if (ay < cy0 || ay >= cy1) continue;
                for (int xx = 0; xx < vw; xx++) {
                    int lv = vb[yy * vw + xx];
                    int ax = pen + vbx + xx;
                    if (lv && ax >= cx0 && ax < cx1) console_blend_pixel((u64)ax, (u64)ay, color, lv);
                }
            }
        } else {
            int gw = 8, iscjk = 0;
            const unsigned char* g = font_glyph(cp, &gw, &iscjk);
            for (int yy = 0; yy < 16; yy++) {
                int dy0 = yy * size / 16, dy1 = (yy + 1) * size / 16;
                if (dy1 <= dy0) continue;
                u32 row = iscjk ? (((u32)g[yy * 2] << 8) | g[yy * 2 + 1]) : g[yy];
                for (int xx = 0; xx < gw; xx++) {
                    bool on = iscjk ? (row & (0x8000u >> xx)) != 0 : (row & (0x80u >> xx)) != 0;
                    if (!on) continue;
                    int dx0 = xx * w / gw, dx1 = (xx + 1) * w / gw;
                    for (int py2 = dy0; py2 < dy1; py2++) {
                        int ay = top + py2;
                        if (ay < cy0 || ay >= cy1) continue;
                        for (int px2 = dx0; px2 < dx1; px2++) {
                            int ax = pen + px2;
                            if (ax >= cx0 && ax < cx1) console_put_pixel((u64)ax, (u64)ay, color);
                        }
                    }
                }
            }
        }
        pen += w;
        if (pen >= cx1) break;   /* past the right edge: nothing more can show */
    }
    ttf_unlock(fl);
    return 0;
}
int wm_gui_text2(int handle, int x, int y, int size, u32 color, const char* utf8) {
    return wm_gui_text2_impl(handle, x, y, size, color, utf8, 0);
}
/* s91: family-aware text2 (syscall 86). fam: 1 serif, 2 sans, 3 mono. */
int wm_gui_text2_fam(int handle, int x, int y, int size, u32 color, const char* utf8, int fam) {
    if (fam < 1 || fam > 3) fam = 2;
    return wm_gui_text2_impl(handle, x, y, size, color, utf8, fam);
}
