#include "bootsplash.h"
#include "serial.h"
#include "version.h"

extern void console_clear(u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);
extern void console_text(u64, u64, const char *, u32);
extern void console_set_bg(u32);
extern u64 console_width(void);
extern u64 console_height(void);

#define SPLASH_BG 0x000b1220u
#define SPLASH_FG 0x00e8f0f8u
#define SPLASH_ACCENT 0x0038bdf8u
#define SPLASH_DIM 0x005b6b7du

static u32 splash_magic;         /* .bss not zeroed: magic+init */
static u32 cur_stage;
static bool log_view;
static char stage_log[SPLASH_STAGES + 1][40];
static u32 stage_log_n;

u32 splash_permille(u32 stage) {
    if (stage > SPLASH_STAGES) stage = SPLASH_STAGES;
    return stage * 1000 / SPLASH_STAGES;
}

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

/* Big block-letter "A" logo drawn with rects (no font dependency
 * at this point in boot), centred above the wordmark. */
static void draw_logo(u64 cx, u64 cy, u32 color) {
    /* A: two legs + crossbar, cell = 14px, grid 7x7 */
    static const char *rows[7] = {
        "   #   ", "  # #  ", " #   # ", "#     #",
        "#######", "#     #", "#     #"
    };
    u64 cell = 14, gw = 7 * cell, gh = 7 * cell;
    u64 x0 = cx - gw / 2, y0 = cy - gh / 2;
    for (u32 r = 0; r < 7; r++)
        for (u32 c = 0; c < 7; c++)
            if (rows[r][c] == '#')
                console_fill_rect(x0 + c * cell, y0 + r * cell, cell - 2, cell - 2, color);
}

static void draw(void) {
    u64 w = console_width(), h = console_height();
    if (!w || !h) return;
    console_clear(SPLASH_BG);
    console_set_bg(SPLASH_BG);
    if (log_view) {
        console_text(30, 24, LONGOS_NAME " " LONGOS_VERSION " boot log (Esc: splash)", SPLASH_FG);
        for (u32 i = 0; i < stage_log_n; i++)
            console_text(30, 56 + (u64)i * 18, stage_log[i], SPLASH_DIM);
        return;
    }
    draw_logo(w / 2, h / 2 - 90, SPLASH_ACCENT);
    const char *name = LONGOS_NAME;
    console_text(w / 2 - (u64)slen(name) * 4, h / 2 + 8, name, SPLASH_FG);
    const char *sub = "version " LONGOS_VERSION;
    console_text(w / 2 - (u64)slen(sub) * 4, h / 2 + 30, sub, SPLASH_DIM);
    /* progress bar: track + fill by real stage permille */
    u64 bw = w / 3; if (bw < 200) bw = 200; if (bw > 560) bw = 560;
    u64 bx = w / 2 - bw / 2, by = h / 2 + 76;
    console_fill_rect(bx, by, bw, 6, 0x001e2c40u);
    u64 fill = bw * splash_permille(cur_stage) / 1000;
    if (fill) console_fill_rect(bx, by, fill, 6, SPLASH_ACCENT);
    if (stage_log_n) {
        const char *lab = stage_log[stage_log_n - 1];
        console_text(w / 2 - (u64)slen(lab) * 4, by + 18, lab, SPLASH_DIM);
    }
    const char *hint = "Esc: boot log";
    console_text(w / 2 - (u64)slen(hint) * 4, h - 40, hint, SPLASH_DIM);
}

void splash_init(u64 w, u64 h) {
    (void)w; (void)h;
    splash_magic = 0xB0075A11u;
    cur_stage = 0; log_view = false; stage_log_n = 0;
    draw();
    serial_text("[SPLASH] init linux-style\r\n");
}

void splash_stage(u32 stage, const char *label) {
    if (splash_magic != 0xB0075A11u) return;
    if (stage > cur_stage) cur_stage = stage;
    if (label && stage_log_n <= SPLASH_STAGES) {
        char *d = stage_log[stage_log_n];
        u32 i = 0; while (label[i] && i < 39) { d[i] = label[i]; i++; } d[i] = 0;
        stage_log_n++;
    }
    draw();
    serial_text("[SPLASH] stage=");
    serial_hex32(stage);
    serial_text(" permille=");
    serial_hex32(splash_permille(cur_stage));
    serial_text("\r\n");
}

/* Esc toggle: read the 8042 directly (keyboard driver not yet the
 * owner during early boot; byte-atomic status check, scancode
 * 0x01 = Esc make). Only consumes Esc, leaves other bytes. */
void splash_poll_esc(void) {
    if (splash_magic != 0xB0075A11u) return;
    u8 st;
    __asm__ volatile("inb %1,%0" : "=a"(st) : "Nd"((u16)0x64));
    if (!(st & 1) || (st & 0x20)) return;      /* no data / aux byte */
    /* peek is not possible on 8042; consume and check */
    u8 code;
    __asm__ volatile("inb %1,%0" : "=a"(code) : "Nd"((u16)0x60));
    if (code == 0x01) {
        log_view = !log_view;
        draw();
        serial_text(log_view ? "[SPLASH] log-view on\r\n" : "[SPLASH] log-view off\r\n");
    }
}

bool splash_log_view(void) { return splash_magic == 0xB0075A11u && log_view; }

void splash_done(void) {
    if (splash_magic != 0xB0075A11u) return;
    cur_stage = SPLASH_STAGES;
    log_view = false;
    draw();
    /* brief fade: dim accent steps, then erase overlay to bg so
     * no splash colour ghosts under the desktop (overlay rule) */
    u64 w = console_width(), h = console_height();
    static const u32 fade[4] = {0x00081218u, 0x00060d16u, 0x00040810u, 0x00101820u};
    for (int i = 0; i < 4; i++) {
        console_clear(fade[i]);
        for (volatile u32 t = 0; t < 4000000; t++) __asm__ volatile("pause");
    }
    (void)w; (void)h;
    console_set_bg(0x00101820u);
    splash_magic = 0;
    serial_text("[SPLASH] done desktop fade-in\r\n");
}
