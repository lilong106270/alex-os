/* alexos-seat.h - Alex OS LX Seat API.
 *
 * FROZEN at developer platform v1, step L1 (2026-11-22). The
 * ioctl numbers, the two argument structures and the semantics
 * below are a versioned contract: they will not change in v1;
 * any extension arrives as new ioctl numbers, never by mutating
 * these. (Kernel side: src/process.c, ioctl dispatch on memfd
 * fds; reference user: tools/probe139.c.)
 *
 * The Seat API is how a Linux-personality (LX) process puts a
 * pixel window on the Alex OS desktop and receives its input:
 *
 *   1. Create a frame memfd (memfd_create), size it to
 *      stride*h bytes and mmap it MAP_SHARED.
 *   2. Draw XRGB8888 pixels into it (word value 0x00RRGGBB).
 *   3. ioctl(fd, ALEXOS_SEAT_PRESENT, &present) - the kernel
 *      opens a real WM window (content w x h plus a 24px title
 *      bar), copies the frame in and binds the memfd to it.
 *   4. After redrawing, ioctl(fd, ALEXOS_SEAT_REFRESH, 0)
 *      re-copies the bound memfd into the window.
 *   5. ioctl(fd, ALEXOS_SEAT_POLL, &poll) drains this window's
 *      input: pointer position/buttons and up to 16 key events.
 *      POLL pumps the input devices itself; call it in your
 *      main loop (50-100 ms cadence is typical).
 *
 * Binding rules: one surface per process - a second PRESENT
 * closes the previous window first. PRESENT/REFRESH/POLL all
 * fail with EINVAL when the process has no bound window; after
 * the user closes the window in the WM, POLL starts failing
 * with EINVAL, which is the canonical "your window is gone,
 * exit now" signal. The ioctls only work on memfd fds; on any
 * other fd they fail (EBADF/EINVAL).
 *
 * PRESENT argument rules (violations fail with EINVAL):
 *   fmt must be ALEXOS_SEAT_FMT_XRGB8888 (1);
 *   16 <= w <= 1024, 16 <= h <= 768;
 *   w*4 <= stride <= 16384; stride*h <= memfd size.
 * The (x, y) fields position the window's content origin on
 * screen. The title is truncated to 27 printable chars.
 *
 * Key events: v1 delivers key PRESSES only (pressed is always
 * 1); there are no release events. `code` is the Alex OS seat
 * key code (enum below - the kernel's longos_keycode_t
 * numbering, NOT Linux evdev). `mods` is the modifier bitmask
 * at press time. `buttons` is the WM mouse button mask
 * (bit 0 = primary/left button). px/py are screen coordinates.
 *
 * Return values follow Linux ioctl convention: 0 or a positive
 * handle on success, -1 with errno set on failure (the kernel
 * returns -errno: EINVAL=22 for rule violations and a missing
 * or closed window, ENOMEM=12 when the canvas cannot be made).
 */
#ifndef ALEXOS_SEAT_H
#define ALEXOS_SEAT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#define ALEXOS_SEAT_PRESENT  0xA100
#define ALEXOS_SEAT_REFRESH  0xA101
#define ALEXOS_SEAT_POLL     0xA102

#define ALEXOS_SEAT_FMT_XRGB8888  1u

/* PRESENT argument block: exactly 64 bytes (the kernel reads a
 * 64-byte block; title occupies bytes 24..51). */
struct alexos_seat_present {
    uint32_t w, h, stride, fmt;
    int32_t  x, y;
    char     title[28];
    char     _reserved[12];
};

/* Seat key codes (kernel longos_keycode_t numbering). */
enum alexos_seat_key {
    ALEXOS_KEY_NONE = 0,
    ALEXOS_KEY_A = 1, ALEXOS_KEY_B, ALEXOS_KEY_C, ALEXOS_KEY_D,
    ALEXOS_KEY_E, ALEXOS_KEY_F, ALEXOS_KEY_G, ALEXOS_KEY_H,
    ALEXOS_KEY_I, ALEXOS_KEY_J, ALEXOS_KEY_K, ALEXOS_KEY_L,
    ALEXOS_KEY_M, ALEXOS_KEY_N, ALEXOS_KEY_O, ALEXOS_KEY_P,
    ALEXOS_KEY_Q, ALEXOS_KEY_R, ALEXOS_KEY_S, ALEXOS_KEY_T,
    ALEXOS_KEY_U, ALEXOS_KEY_V, ALEXOS_KEY_W, ALEXOS_KEY_X,
    ALEXOS_KEY_Y, ALEXOS_KEY_Z,
    ALEXOS_KEY_1, ALEXOS_KEY_2, ALEXOS_KEY_3, ALEXOS_KEY_4,
    ALEXOS_KEY_5, ALEXOS_KEY_6, ALEXOS_KEY_7, ALEXOS_KEY_8,
    ALEXOS_KEY_9, ALEXOS_KEY_0,
    ALEXOS_KEY_ENTER, ALEXOS_KEY_ESC, ALEXOS_KEY_BACKSPACE,
    ALEXOS_KEY_TAB, ALEXOS_KEY_SPACE, ALEXOS_KEY_MINUS,
    ALEXOS_KEY_EQUAL, ALEXOS_KEY_LBRACKET, ALEXOS_KEY_RBRACKET,
    ALEXOS_KEY_BACKSLASH, ALEXOS_KEY_SEMICOLON,
    ALEXOS_KEY_APOSTROPHE, ALEXOS_KEY_GRAVE, ALEXOS_KEY_COMMA,
    ALEXOS_KEY_DOT, ALEXOS_KEY_SLASH, ALEXOS_KEY_CAPSLOCK,
    ALEXOS_KEY_F1, ALEXOS_KEY_F2, ALEXOS_KEY_F3, ALEXOS_KEY_F4,
    ALEXOS_KEY_F5, ALEXOS_KEY_F6, ALEXOS_KEY_F7, ALEXOS_KEY_F8,
    ALEXOS_KEY_F9, ALEXOS_KEY_F10, ALEXOS_KEY_F11, ALEXOS_KEY_F12,
    ALEXOS_KEY_RIGHT, ALEXOS_KEY_LEFT, ALEXOS_KEY_DOWN,
    ALEXOS_KEY_UP, ALEXOS_KEY_DELETE, ALEXOS_KEY_HOME,
    ALEXOS_KEY_END, ALEXOS_KEY_PAGEUP, ALEXOS_KEY_PAGEDOWN,
    ALEXOS_KEY_INSERT
};

struct alexos_seat_key_event {
    uint16_t code;      /* enum alexos_seat_key */
    uint8_t  mods;      /* modifier bitmask at press time */
    uint8_t  pressed;   /* v1: always 1 (presses only) */
};

/* POLL output block: exactly 80 bytes. */
struct alexos_seat_poll {
    uint32_t px, py;    /* pointer position, screen coords */
    uint32_t buttons;   /* WM mouse button mask, bit0 = left */
    uint32_t nkeys;     /* valid entries in keys[] */
    struct alexos_seat_key_event keys[16];
};

/* ---- convenience wrappers (thin, no hidden state) ---- */

/* Create the frame memfd for a w x h XRGB8888 surface and map
 * it MAP_SHARED. Returns the fd, or -1 (errno set). *fb_out
 * receives the pixel base (stride is always w*4 here). Free
 * with alexos_seat_close(). */
static inline int alexos_seat_open(uint32_t w, uint32_t h,
                                   uint32_t **fb_out) {
    long fd = syscall(SYS_memfd_create, "alexos-seat", 0);
    if (fd < 0) return -1;
    size_t sz = (size_t)w * 4u * h;
    if (ftruncate((int)fd, (off_t)sz) < 0) { close((int)fd); return -1; }
    void *p = mmap(0, sz, PROT_READ | PROT_WRITE, MAP_SHARED, (int)fd, 0);
    if (p == MAP_FAILED) { close((int)fd); return -1; }
    *fb_out = (uint32_t *)p;
    return (int)fd;
}

static inline void alexos_seat_close(int fd, uint32_t *fb,
                                     uint32_t w, uint32_t h) {
    if (fb) munmap(fb, (size_t)w * 4u * h);
    if (fd >= 0) close(fd);
}

/* Present the memfd as a window. Returns the window handle
 * (>= 0) or -1 with errno set. */
static inline long alexos_seat_present(int fd, uint32_t w, uint32_t h,
                                       int32_t x, int32_t y,
                                       const char *title) {
    struct alexos_seat_present a;
    memset(&a, 0, sizeof a);
    a.w = w; a.h = h; a.stride = w * 4u;
    a.fmt = ALEXOS_SEAT_FMT_XRGB8888;
    a.x = x; a.y = y;
    if (title) {
        size_t n = strlen(title);
        if (n > 27) n = 27;
        memcpy(a.title, title, n);
    }
    return ioctl(fd, ALEXOS_SEAT_PRESENT, &a);
}

/* Re-copy the bound memfd into the window. 0 or -1 (EINVAL
 * when the window is gone). */
static inline long alexos_seat_refresh(int fd) {
    return ioctl(fd, ALEXOS_SEAT_REFRESH, (void *)0);
}

/* Drain pending input into *out. Returns the key-event count
 * (>= 0) or -1 (EINVAL when the window is gone). */
static inline long alexos_seat_poll(int fd, struct alexos_seat_poll *out) {
    memset(out, 0, sizeof *out);
    return ioctl(fd, ALEXOS_SEAT_POLL, out);
}

#endif /* ALEXOS_SEAT_H */
