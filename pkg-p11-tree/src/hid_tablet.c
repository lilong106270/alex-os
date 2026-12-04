#include "hid_tablet.h"
#include "mouse.h"

extern u64 console_width(void);
extern u64 console_height(void);
extern void serial_text(const char*);
extern void serial_hex32(u32);

static int sgn(u32 v, u32 size) {
    if (size == 1) return (int)(signed char)v;
    if (size == 2) return (int)(short)v;
    return (int)v;
}

/* Walk HID short items. Globals persist across main items; locals
   (usage list / min-max range) reset at each main item. */
bool hid_tablet_parse(const u8* d, u32 len, hid_tablet_map_t* out) {
    for (u32 i = 0; i < sizeof *out; i++) ((u8*)out)[i] = 0;
    u32 page = 0, lmin = 0, lmax = 0, rsize = 0, rcount = 0;
    u32 cursor = 0; /* bit cursor across the report */
    u32 usages[16]; u32 nus = 0; /* local usage list */
    bool has_umin = false, has_umax = false; u32 umin = 0, umax = 0;
    bool have_x = false, have_y = false;
    u32 i = 0;
    while (i < len) {
        u8 b = d[i];
        if (b == 0xFE) { /* long item */
            if (i + 1 >= len) break;
            u8 n = d[i + 1]; i += 2 + n; continue;
        }
        u32 size = b & 3; size = size == 3 ? 4 : size;
        u32 type = (b >> 2) & 3, tag = (b >> 4) & 0xF;
        if (i + 1 + size > len) break;
        u32 v = 0;
        for (u32 k = 0; k < size; k++) v |= (u32)d[i + 1 + k] << (8 * k);
        i += 1 + size;
        if (type == 1) { /* Global */
            switch (tag) {
                case 0: page = v; break;
                case 1: lmin = (u32)sgn(v, size); break;
                case 2: lmax = (u32)sgn(v, size); break;
                case 7: rsize = v; break;
                case 8: /* Report ID: reports gain a leading ID byte */
                    out->has_id = true; out->report_id = (u8)v; cursor = 8; break;
                case 9: rcount = v; break;
                default: break;
            }
        } else if (type == 2) { /* Local */
            switch (tag) {
                case 0:
                    if (nus < 16) usages[nus++] = v;
                    break;
                case 1: umin = v; has_umin = true; break;
                case 2: umax = v; has_umax = true; break;
                default: break;
            }
        } else if (type == 0) { /* Main */
            if (tag == 8) { /* Input: lay out rcount fields of rsize bits */
                for (u32 f = 0; f < rcount; f++) {
                    u32 u = 0; bool have_u = false;
                    if (has_umin && has_umax && umin + f <= umax) { u = umin + f; have_u = true; }
                    else if (f < nus) { u = usages[f]; have_u = true; }
                    if (have_u) {
                        if (page == 1 && u == 0x30 && !have_x) {
                            out->x_bit = (int)cursor; out->x_size = (int)rsize;
                            out->x_min = (int)lmin; out->x_max = (int)lmax; have_x = true;
                        } else if (page == 1 && u == 0x31 && !have_y) {
                            out->y_bit = (int)cursor; out->y_size = (int)rsize;
                            out->y_min = (int)lmin; out->y_max = (int)lmax; have_y = true;
                        } else if (page == 9 && u >= 1 && u <= 3 && out->nbtn < 3) {
                            out->btn_bit[out->nbtn++] = (int)cursor;
                        }
                    }
                    cursor += rsize;
                }
            }
            nus = 0; has_umin = false; has_umax = false;
        }
    }
    out->valid = have_x && have_y;
    return out->valid;
}

static u32 getbits(const u8* r, u32 len, int bit, int size) {
    u32 v = 0;
    for (int k = 0; k < size; k++) {
        int p = bit + k;
        if ((u32)(p >> 3) >= len) break;
        if (r[p >> 3] & (1u << (p & 7))) v |= 1u << k;
    }
    return v;
}

void hid_tablet_report(const hid_tablet_map_t* m, const u8* rep, u32 len) {
    if (!m || !m->valid || !rep) return;

    if (m->has_id && (len < 1 || rep[0] != m->report_id)) return;
    u32 xv = getbits(rep, len, m->x_bit, m->x_size);
    u32 yv = getbits(rep, len, m->y_bit, m->y_size);
    int w = (int)console_width(), h = (int)console_height();
    int x = 0, y = 0;
    if (m->x_max > m->x_min) x = (int)((xv - (u32)m->x_min) * (u32)(w - 1) / (u32)(m->x_max - m->x_min));
    if (m->y_max > m->y_min) y = (int)((yv - (u32)m->y_min) * (u32)(h - 1) / (u32)(m->y_max - m->y_min));
    u8 btn = 0;
    for (int k = 0; k < m->nbtn; k++)
        if (getbits(rep, len, m->btn_bit[k], 1)) btn |= (u8)(1 << k);
    mouse_usb_absolute(x, y, btn);
}
