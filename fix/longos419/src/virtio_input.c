#include "virtio_input.h"
#include "virtio.h"
#include "pci.h"
#include "memory.h"
#include "serial.h"
#include "input_dev.h"
#include "mouse.h"
#include "keycode.h"

/* console.c has no header; other files declare these extern (desktop.c). */
extern u64 console_width(void);
extern u64 console_height(void);

/* o138: virtio-input (virtio 1.x section 5.8). Device 0x1052, modern
   transport only (QEMU 8.2 has no transitional input device — see
   o138-inventory.md). Queues: 0 = eventq (device fills our 8-byte
   buffers), 1 = statusq (driver -> device, e.g. LEDs; v1 posts
   nothing there). No input-specific feature bits: only VERSION_1. */

/* evdev event types (Linux input-event-codes.h). */
#define EV_SYN 0x00
#define EV_KEY 0x01
#define EV_REL 0x02
#define EV_ABS 0x03
#define SYN_REPORT 0
#define REL_X 0x00
#define REL_Y 0x01
#define REL_WHEEL 0x08
#define ABS_X 0x00
#define ABS_Y 0x01
#define KEY_LEFTCTRL 29
#define KEY_LEFTSHIFT 42
#define KEY_RIGHTSHIFT 54
#define KEY_LEFTALT 56
#define KEY_RIGHTCTRL 97
#define KEY_RIGHTALT 100
#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111
#define BTN_MIDDLE 0x112
#define BTN_TOUCH 0x14a

/* virtio-input config selects (virtio 1.x 5.8). */
#define VINPUT_CFG_ID_NAME 0x01
#define VINPUT_CFG_EV_BITS 0x11
#define VINPUT_CFG_ABS_INFO 0x12

#define VINPUT_MAX_DEV 4
#define VINPUT_NBUF 64

typedef struct {
    bool present;
    virtio_modern_t mod;
    vring_t evq, stq;
    u16 ev_ntf, st_ntf;
    u8 *ev_bufs;                /* VINPUT_NBUF x 8 bytes */
    char name[40];
    bool has_key, has_rel, has_abs;
    u32 abs_x_min, abs_x_max, abs_y_min, abs_y_max;
    /* live packet state */
    u8 buttons;                 /* bit0 left, bit1 right, bit2 middle */
    u8 mods;                    /* bit0 lctrl, bit1 shift, bit4 rctrl (keyboard.c) */
    bool lshift, rshift, lctrl, rctrl;
    bool abs_valid;             /* position/buttons changed since last flush */
    bool abs_seen;              /* at least one ABS_X/Y arrived (else no flush) */
    int abs_x, abs_y;
} vinput_dev_t;

static vinput_dev_t vdevs[VINPUT_MAX_DEV];
static u32 vinput_ndev;

/* ---- Linux evdev KEY_* -> longos_keycode_t (common subset) ---- */
static longos_keycode_t vinput_key(u16 code){
    switch(code){
    case 1: return KEY_ESC;
    case 2: return KEY_1; case 3: return KEY_2; case 4: return KEY_3;
    case 5: return KEY_4; case 6: return KEY_5; case 7: return KEY_6;
    case 8: return KEY_7; case 9: return KEY_8; case 10: return KEY_9;
    case 11: return KEY_0;
    case 12: return KEY_MINUS; case 13: return KEY_EQUAL;
    case 14: return KEY_BACKSPACE; case 15: return KEY_TAB;
    case 16: return KEY_Q; case 17: return KEY_W; case 18: return KEY_E;
    case 19: return KEY_R; case 20: return KEY_T; case 21: return KEY_Y;
    case 22: return KEY_U; case 23: return KEY_I; case 24: return KEY_O;
    case 25: return KEY_P;
    case 26: return KEY_LBRACKET; case 27: return KEY_RBRACKET;
    case 28: return KEY_ENTER;
    case 30: return KEY_A; case 31: return KEY_S; case 32: return KEY_D;
    case 33: return KEY_F; case 34: return KEY_G; case 35: return KEY_H;
    case 36: return KEY_J; case 37: return KEY_K; case 38: return KEY_L;
    case 39: return KEY_SEMICOLON; case 40: return KEY_APOSTROPHE;
    case 41: return KEY_GRAVE; case 43: return KEY_BACKSLASH;
    case 44: return KEY_Z; case 45: return KEY_X; case 46: return KEY_C;
    case 47: return KEY_V; case 48: return KEY_B; case 49: return KEY_N;
    case 50: return KEY_M;
    case 51: return KEY_COMMA; case 52: return KEY_DOT; case 53: return KEY_SLASH;
    case 57: return KEY_SPACE; case 58: return KEY_CAPSLOCK;
    case 59: return KEY_F1; case 60: return KEY_F2; case 61: return KEY_F3;
    case 62: return KEY_F4; case 63: return KEY_F5; case 64: return KEY_F6;
    case 65: return KEY_F7; case 66: return KEY_F8; case 67: return KEY_F9;
    case 68: return KEY_F10; case 87: return KEY_F11; case 88: return KEY_F12;
    case 102: return KEY_HOME; case 103: return KEY_UP; case 104: return KEY_PAGEUP;
    case 105: return KEY_LEFT; case 106: return KEY_RIGHT; case 107: return KEY_END;
    case 108: return KEY_DOWN; case 109: return KEY_PAGEDOWN;
    case 110: return KEY_INSERT; case 111: return KEY_DELETE;
    default: return KEY_NONE;
    }
}

/* ---- config queries: write select, then subsel; device refills ---- */
static void vinput_cfg_select(vinput_dev_t *d, u8 sel, u8 subsel){
    u8 s = sel;
    virtio_modern_config_write(&d->mod, 0, &s, 1);
    s = subsel;
    virtio_modern_config_write(&d->mod, 1, &s, 1);
}

static bool vinput_cfg_evbit(vinput_dev_t *d, u8 type, u16 code){
    u8 bits[128];
    vinput_cfg_select(d, VINPUT_CFG_EV_BITS, type);
    virtio_modern_config_read(&d->mod, 8, bits, sizeof(bits));
    if(code >= (u16)(sizeof(bits) * 8)) return false;
    return (bits[code >> 3] >> (code & 7)) & 1;
}

static void vinput_cfg_absinfo(vinput_dev_t *d, u8 axis, u32 *mn, u32 *mx){
    u8 raw[20];
    vinput_cfg_select(d, VINPUT_CFG_ABS_INFO, axis);
    virtio_modern_config_read(&d->mod, 8, raw, sizeof(raw));
    *mn = (u32)raw[0] | ((u32)raw[1] << 8) | ((u32)raw[2] << 16) | ((u32)raw[3] << 24);
    *mx = (u32)raw[4] | ((u32)raw[5] << 8) | ((u32)raw[6] << 16) | ((u32)raw[7] << 24);
}

static void vinput_post(vinput_dev_t *d, u32 bi){
    vring_desc_t *ds = d->evq.desc;
    ds[bi].addr = (u64)(uptr)(d->ev_bufs + bi * 8);
    ds[bi].len = 8;
    ds[bi].flags = VRING_DESC_F_WRITE;
    ds[bi].next = 0;
    d->evq.avail_ring[d->evq.avail_pos % d->evq.size] = (u16)bi;
    d->evq.avail_pos++;
    *d->evq.avail_idx = d->evq.avail_pos;
}

static void vinput_mods_sync(vinput_dev_t *d){
    d->mods = (u8)((d->lctrl ? 1 : 0) | ((d->lshift || d->rshift) ? 2 : 0) | (d->rctrl ? 16 : 0));
}

static void vinput_abs_flush(vinput_dev_t *d){
    if(!d->abs_valid || !d->abs_seen) return;
    int w = (int)console_width(), h = (int)console_height();
    int x = 0, y = 0;
    if(d->abs_x_max > d->abs_x_min)
        x = (int)((u32)(d->abs_x - (int)d->abs_x_min) * (u32)(w - 1) / (d->abs_x_max - d->abs_x_min));
    if(d->abs_y_max > d->abs_y_min)
        y = (int)((u32)(d->abs_y - (int)d->abs_y_min) * (u32)(h - 1) / (d->abs_y_max - d->abs_y_min));
    mouse_usb_absolute(x, y, d->buttons);
    d->abs_valid = false;
}

static void vinput_event(vinput_dev_t *d, u16 type, u16 code, u32 value){
    if(type == EV_SYN){
        if(code == SYN_REPORT) vinput_abs_flush(d);
        return;
    }
    if(type == EV_KEY){
        if(code == KEY_LEFTSHIFT){ d->lshift = value != 0; vinput_mods_sync(d); return; }
        if(code == KEY_RIGHTSHIFT){ d->rshift = value != 0; vinput_mods_sync(d); return; }
        if(code == KEY_LEFTCTRL){ d->lctrl = value != 0; vinput_mods_sync(d); return; }
        if(code == KEY_RIGHTCTRL){ d->rctrl = value != 0; vinput_mods_sync(d); return; }
        if(code == KEY_LEFTALT || code == KEY_RIGHTALT) return;  /* not tracked, like PS/2 */
        if(code == BTN_LEFT || code == BTN_TOUCH){
            if(value) d->buttons |= 1; else d->buttons &= (u8)~1;
            if(d->has_abs) d->abs_valid = true;  /* touch: flush position with the press */
            else mouse_usb_event(0, 0, d->buttons);
            return;
        }
        if(code == BTN_RIGHT){
            if(value) d->buttons |= 2; else d->buttons &= (u8)~2;
            mouse_usb_event(0, 0, d->buttons);
            return;
        }
        if(code == BTN_MIDDLE){
            if(value) d->buttons |= 4; else d->buttons &= (u8)~4;
            mouse_usb_event(0, 0, d->buttons);
            return;
        }
        /* N4: the input layer carries releases now (for the desktop's
           extended GUI events); value 2 (autorepeat) stays dropped. */
        if(value == 1) input_dev_push_key(vinput_key(code), d->mods);
        else if(value == 0) input_dev_push_key2(vinput_key(code), d->mods, false);
        return;
    }
    if(type == EV_REL){
        if(code == REL_X) mouse_usb_event((int)value, 0, d->buttons);
        else if(code == REL_Y) mouse_usb_event(0, (int)value, d->buttons);
        else if(code == REL_WHEEL) mouse_usb_wheel((int)value);
        return;
    }
    if(type == EV_ABS){
        if(code == ABS_X){ d->abs_x = (int)value; d->abs_valid = true; d->abs_seen = true; }
        else if(code == ABS_Y){ d->abs_y = (int)value; d->abs_valid = true; d->abs_seen = true; }
        return;
    }
    /* EV_MSC / EV_LED / EV_SND / EV_REP: ignored in v1. */
}

void virtio_input_poll(void){
    for(u32 di = 0; di < vinput_ndev; di++){
        vinput_dev_t *d = &vdevs[di];
        int guard = 0;
        bool posted = false;
        while(*d->evq.used_idx != d->evq.used_pos){
            if(++guard > 128) return;
            u32 slot = d->evq.used_pos % d->evq.size;
            u32 head = d->evq.used_elems[2 * slot];
            u32 len = d->evq.used_elems[2 * slot + 1];
            d->evq.used_pos++;
            u32 bi = head;
            if(bi < VINPUT_NBUF && len >= 8){
                u8 *e = d->ev_bufs + bi * 8;
                u16 type = (u16)(e[0] | (e[1] << 8));
                u16 code = (u16)(e[2] | (e[3] << 8));
                u32 value = (u32)e[4] | ((u32)e[5] << 8) | ((u32)e[6] << 16) | ((u32)e[7] << 24);
                vinput_event(d, type, code, value);
            }
            vinput_post(d, bi < VINPUT_NBUF ? bi : 0);
            posted = true;
        }
        if(posted) virtio_modern_notify(&d->mod, d->ev_ntf, 0);
    }
}

void virtio_input_init(void){
    for(u32 i = 0; i < pci_count() && vinput_ndev < VINPUT_MAX_DEV; i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != 0x1AF4 || dv->device != 0x1052) continue;
        vinput_dev_t *d = &vdevs[vinput_ndev];
        if(!virtio_modern_caps(dv, &d->mod)) continue;
        virtio_modern_begin(&d->mod);
        u64 feats = virtio_modern_host_features(&d->mod);
        virtio_modern_guest_features(&d->mod, feats & (1ull << 32));  /* VERSION_1 only */
        if(!virtio_modern_features_ok(&d->mod)) continue;
        if(!virtio_modern_queue_init(&d->mod, 0, &d->evq, &d->ev_ntf)) continue;
        if(!virtio_modern_queue_init(&d->mod, 1, &d->stq, &d->st_ntf)) continue;
        u64 bp = pmm_alloc_frames(1);
        if(!bp) continue;
        d->ev_bufs = (u8*)(uptr)bp;
        /* Identify the device: name first, capabilities second. */
        vinput_cfg_select(d, VINPUT_CFG_ID_NAME, 0);
        char nm[128];
        virtio_modern_config_read(&d->mod, 8, nm, sizeof(nm));
        nm[sizeof(nm) - 1] = 0;
        u32 k = 0;
        while(k < sizeof(d->name) - 1 && nm[k]){ d->name[k] = nm[k]; k++; }
        d->name[k] = 0;
        d->has_key = vinput_cfg_evbit(d, EV_KEY, 30);   /* KEY_A present => keyboard-ish */
        d->has_rel = vinput_cfg_evbit(d, EV_REL, REL_X) || vinput_cfg_evbit(d, EV_REL, REL_Y);
        d->has_abs = vinput_cfg_evbit(d, EV_ABS, ABS_X) || vinput_cfg_evbit(d, EV_ABS, ABS_Y);
        /* A mouse also carries EV_KEY (its buttons); a tablet carries
           EV_ABS. Kind is decided by rel/abs, name is the tiebreaker. */
        if(d->has_abs){
            vinput_cfg_absinfo(d, ABS_X, &d->abs_x_min, &d->abs_x_max);
            vinput_cfg_absinfo(d, ABS_Y, &d->abs_y_min, &d->abs_y_max);
        }
        virtio_modern_driver_ok(&d->mod);
        u32 npost = d->evq.size < VINPUT_NBUF ? d->evq.size : VINPUT_NBUF;
        for(u32 bi = 0; bi < npost; bi++) vinput_post(d, bi);
        virtio_modern_notify(&d->mod, d->ev_ntf, 0);
        d->present = true;
        vinput_ndev++;
        serial_text("[INPUT] virtio ");
        serial_text(d->name[0] ? d->name : "input");
        serial_text(" key="); serial_hex32(d->has_key ? 1 : 0);
        serial_text(" rel="); serial_hex32(d->has_rel ? 1 : 0);
        serial_text(" abs="); serial_hex32(d->has_abs ? 1 : 0);
        if(d->has_abs){
            serial_text(" x=["); serial_hex32(d->abs_x_min);
            serial_text(","); serial_hex32(d->abs_x_max);
            serial_text("] y=["); serial_hex32(d->abs_y_min);
            serial_text(","); serial_hex32(d->abs_y_max);
            serial_text("]");
        }
        serial_text("\r\n");
    }
}
