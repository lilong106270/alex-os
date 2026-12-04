#include "types.h"
#include "mouse.h"

extern void serial_text(const char*);
extern void serial_hex32(u32);

extern u32 console_get_pixel(u64, u64);
extern void console_put_pixel(u64, u64, u32);
extern u64 console_width(void);
extern u64 console_height(void);

static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static void mwait_in(void) { for (u32 i = 0; i < 100000 && (inb(0x64) & 2); i++); }
static int mread_to(void) { for (u32 i = 0; i < 300000; i++) { if (inb(0x64) & 1) return inb(0x60); } return -1; }
static void mwrite_dev(u8 v) { mwait_in(); outb(0x64, 0xD4); mwait_in(); outb(0x60, v); }

#ifdef LONGOS_DIAG_INPUT
volatile u32 diag_irq12,diag_ps2_cfgm;
#endif
static volatile int acc_dx, acc_dy;
static volatile int acc_wheel;
static volatile int mdirty = 1;
static volatile u8 raw_buttons, press_pend, release_pend;
static u8 pkt[4];
static u32 pkt_n;
static bool wheel_mode;
static int cur_x = 640, cur_y = 512;
static bool drawn;
static u32 under[12 * 16];
static int under_x, under_y, under_w, under_h;

#define SPR_W 12
#define SPR_H 16
static const char *sprite[SPR_H] = {
    "X...........",
    "XX..........",
    "XOX.........",
    "XOOX........",
    "XOOOX.......",
    "XOOOOX......",
    "XOOOOOX.....",
    "XOOOOOOX....",
    "XOOOOOOOOX..",
    "XOOOOOOOOOX.",
    "XOOOOOOOO...",
    "XOOOX.......",
    "XOXXOX......",
    "X..XOX......",
    "....XOX.....",
    ".....XX.....",
};

void mouse_init(void) {
    mwait_in(); outb(0x64, 0xA8);                    /* enable aux port */
    mwait_in(); outb(0x64, 0x20);                    /* read config byte */
    u8 cfg = (u8)mread_to();
    cfg = (u8)((cfg | 0x02) & ~0x20);                 /* IRQ12 on, mouse clock on */
    mwait_in(); outb(0x64, 0x60);                    /* write config byte */
    mwait_in(); outb(0x60, cfg);
#ifdef LONGOS_DIAG_INPUT
    diag_ps2_cfgm = cfg;                             /* config byte as left by mouse_init */
#endif
    mwrite_dev(0xFF);                                /* mouse reset */
    (void)mread_to(); (void)mread_to(); (void)mread_to();   /* FA, AA, 00 */
    mwrite_dev(0xF6); (void)mread_to();              /* set defaults */
    /* IntelliMouse wheel knock: sample rates 200, 100, 80 in a row,
       then ask for the device ID. ID 3 (or 4) means wheel mode is on
       and packets grow a 4th byte carrying the wheel delta. Without
       this the mouse stays in plain 3-byte mode and wheel events
       simply never exist. */
    mwrite_dev(0xF3); (void)mread_to(); mwrite_dev(200); (void)mread_to();
    mwrite_dev(0xF3); (void)mread_to(); mwrite_dev(100); (void)mread_to();
    mwrite_dev(0xF3); (void)mread_to(); mwrite_dev(80);  (void)mread_to();
    mwrite_dev(0xF2); (void)mread_to();              /* get device ID */
    { int id = mread_to(); wheel_mode = (id == 3 || id == 4);
      serial_text("[MOUSE] wheel knock id="); serial_hex32((u32)(id < 0 ? 0xFF : id));
      serial_text(wheel_mode ? " wheel=on\r\n" : " wheel=off\r\n"); }
    mwrite_dev(0xF4); (void)mread_to();              /* enable data reporting */
    cur_x = (int)(console_width() / 2);
    cur_y = (int)(console_height() / 2);
    mdirty = 1;
}

void mouse_irq(void) {
    u8 st = inb(0x64);
    if (!(st & 1)) return;
    if (!(st & 0x20)) return;                        /* not aux data: leave for keyboard path */
    u8 b = inb(0x60);
    if (pkt_n == 0 && !(b & 0x08)) return;           /* resync: byte 0 has bit 3 set */
    pkt[pkt_n++] = b;
    if (pkt_n == (wheel_mode ? 4u : 3u)) {
        pkt_n = 0;
        u8 nb = (u8)(pkt[0] & 0x07);
        if (nb != raw_buttons) {
            press_pend |= (u8)(nb & ~raw_buttons);
            release_pend |= (u8)(raw_buttons & ~nb);
            raw_buttons = nb;
            mdirty = 1;
        }
        if (!(pkt[0] & 0xC0)) {                      /* drop overflow packets */
            acc_dx += (int)pkt[1] - ((pkt[0] & 0x10) ? 256 : 0);
            acc_dy += (int)pkt[2] - ((pkt[0] & 0x20) ? 256 : 0);
        }
        if (wheel_mode) {                            /* byte 3, low nibble: signed wheel delta */
            int z = (int)(pkt[3] & 0x0F);
            if (z & 8) z -= 16;
            if (z) {
                static bool logged;
                if (!logged) { logged = true; serial_text("[MOUSE] wheel packet seen\r\n"); }
                acc_wheel += z;
            }
        }
        mdirty = 1;
    }
}

int mouse_x(void) { return cur_x; }
int mouse_y(void) { return cur_y; }
u8 mouse_buttons(void) { return raw_buttons; }
bool mouse_take_press(u8 mask) {
    bool r;
    __asm__ volatile("cli");
    r = (press_pend & mask) != 0;
    press_pend &= (u8)~mask;
    __asm__ volatile("sti");
    return r;
}
bool mouse_take_release(u8 mask) {
    bool r;
    __asm__ volatile("cli");
    r = (release_pend & mask) != 0;
    release_pend &= (u8)~mask;
    __asm__ volatile("sti");
    return r;
}
/* NAS mouse fix (a): USB HID reports land in input_dev's mouse
   queue, which nothing consumed. The shell poll drains them here so
   USB relative mice drive the same cursor as PS/2. */
void mouse_usb_event(int dx, int dy, u8 buttons) {
    __asm__ volatile("cli");
    if (buttons != raw_buttons) {
        press_pend |= (u8)(buttons & ~raw_buttons);
        release_pend |= (u8)(raw_buttons & ~buttons);
        raw_buttons = buttons;
    }
    /* o138: dy arrives down-positive (USB HID boot Y, Linux EV_REL
       REL_Y) but the accumulator is up-positive (PS/2, consumed as
       ny = cur_y - dy in mouse_poll), so negate here. Fixes the
       virtio-mouse click landing mirrored in Y (260,576 for 260,224);
       the same latent flip affected the USB relative mouse since o115. */
    acc_dx += dx; acc_dy -= dy; mdirty = 1;
    __asm__ volatile("sti");
}
/* NAS mouse fix (b): USB tablet absolute position. Coordinates are
   already scaled to screen pixels by the HID parser. */
void mouse_usb_absolute(int x, int y, u8 buttons) {
    int w = (int)console_width(), h = (int)console_height();
    if (x < 0) x = 0; if (x > w - 1) x = w - 1;
    if (y < 0) y = 0; if (y > h - 1) y = h - 1;
    __asm__ volatile("cli");
    if (buttons != raw_buttons) {
        press_pend |= (u8)(buttons & ~raw_buttons);
        release_pend |= (u8)(raw_buttons & ~buttons);
        raw_buttons = buttons;
    }
    /* absolute set: bypass the delta accumulator, draw at once */
    acc_dx = 0; acc_dy = 0;
    cur_x = x; cur_y = y; mdirty = 1;
    __asm__ volatile("sti");
    mouse_poll();
}

int mouse_take_wheel(void) {
    int v;
    __asm__ volatile("cli");
    v = acc_wheel; acc_wheel = 0;
    __asm__ volatile("sti");
    return v;
}
/* o138: virtio-input wheel events feed the same accumulator the PS/2
   IntelliMouse path uses (mouse.c:112 acc_wheel += z). */
void mouse_usb_wheel(int d) {
    __asm__ volatile("cli");
    acc_wheel += d;
    __asm__ volatile("sti");
}
bool mouse_wheel_mode(void) { return wheel_mode; }

static int mspeed_mode = 1;   /* O26: Settings > Input */
void mouse_set_speed(int mode) { if (mode >= 0 && mode <= 2) mspeed_mode = mode; }
int mouse_get_speed(void) { return mspeed_mode; }

/* NAS mouse fix (c): the desktop repaints over the cursor (wm_poll
   runs after mouse_poll), and a packet-free cursor then never comes
   back. mouse_poll now ALWAYS redraws: if the saved background no
   longer matches (someone repainted), the old sprite is already gone
   and the erase is skipped, so no stale patch is ever restored. */
void mouse_poll(void) {
    int dx, dy;
    __asm__ volatile("cli");
    dx = acc_dx; dy = acc_dy; acc_dx = 0; acc_dy = 0; mdirty = 0;
    __asm__ volatile("sti");
    {   /* O26 pointer speed: scale with a carried remainder so the 1/2
           mode does not eat single-count movements */
        static int cx, cy;
        int num = mspeed_mode == 0 ? 1 : (mspeed_mode == 2 ? 2 : 1);
        int den = mspeed_mode == 0 ? 2 : 1;
        int tx = dx * num + cx; dx = tx / den; cx = tx - dx * den;
        int ty = dy * num + cy; dy = ty / den; cy = ty - dy * den;
    }
    int w = (int)console_width(), h = (int)console_height();
    int nx = cur_x + dx, ny = cur_y - dy;
    if (nx < 0) nx = 0; if (nx > w - 1) nx = w - 1;
    if (ny < 0) ny = 0; if (ny > h - 1) ny = h - 1;
    if (drawn) {
        /* erase only if the background under the sprite is unchanged;
           a repaint already removed the old sprite, and restoring the
           stale capture would punch a ghost hole in the fresh paint */
        /* compare only the sprite's transparent cells: opaque cells
           show the sprite itself, never the saved background */
        bool same = true;
        for (int yy = 0; yy < under_h && same; yy++)
            for (int xx = 0; xx < under_w; xx++)
                if (sprite[yy][xx] == '.' &&
                    console_get_pixel((u64)(under_x + xx), (u64)(under_y + yy)) != under[yy * SPR_W + xx]) { same = false; break; }
        if (same)
            for (int yy = 0; yy < under_h; yy++)
                for (int xx = 0; xx < under_w; xx++)
                    console_put_pixel((u64)(under_x + xx), (u64)(under_y + yy), under[yy * SPR_W + xx]);
    }
    cur_x = nx; cur_y = ny;
    under_x = cur_x; under_y = cur_y;
    under_w = SPR_W; if (under_x + under_w > w) under_w = w - under_x;
    under_h = SPR_H; if (under_y + under_h > h) under_h = h - under_y;
    for (int yy = 0; yy < under_h; yy++)
        for (int xx = 0; xx < under_w; xx++)
            under[yy * SPR_W + xx] = console_get_pixel((u64)(under_x + xx), (u64)(under_y + yy));
    for (int yy = 0; yy < under_h; yy++)
        for (int xx = 0; xx < under_w; xx++) {
            char c = sprite[yy][xx];
            if (c == 'X') console_put_pixel((u64)(cur_x + xx), (u64)(cur_y + yy), 0x000000);
            else if (c == 'O') console_put_pixel((u64)(cur_x + xx), (u64)(cur_y + yy), 0xFFFFFF);
        }
    drawn = true;
}
