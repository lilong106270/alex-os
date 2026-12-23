/* usb_braille.h - s143 P7: USB HID braille display
 * (Braille Display usage page 0x41). Pure helpers
 * (config scan, report-descriptor usage check, cell
 * report build) are host-testable; claim path in
 * usb_braille.c. QEMU usb-braille verified in rig;
 * real displays unverified, stated. */
#ifndef LONGOS_USB_BRAILLE_H
#define LONGOS_USB_BRAILLE_H
#include "types.h"
#include "usb_enum.h"

#define BRAILLE_USAGE_PAGE 0x41u
#define BRAILLE_CELLS      40u
#define BRAILLE_REPORT_LEN (1u + BRAILLE_CELLS)

/* QEMU usb-braille presents VID:PID 0403:FE72 with a
 * vendor-specific (class FF) interface, not HID class
 * (rig diag1); real HID braille displays use usage
 * page 0x41. Claim accepts either identity. */
#define BRAILLE_QEMU_VID 0x0403u
#define BRAILLE_QEMU_PID 0xFE72u
static inline bool braille_vid_pid_match(u16 vid, u16 pid) {
    return vid == BRAILLE_QEMU_VID && pid == BRAILLE_QEMU_PID;
}

/* Scan config blob for an interface with an interrupt
 * IN and an interrupt OUT endpoint. */
static inline bool braille_scan_config(const u8 *p, u32 n,
                                       u8 *iface,
                                       u8 *in_addr, u8 *out_addr,
                                       u16 *in_mps, u16 *out_mps,
                                       u8 *interval,
                                       u8 *in_type) {
    if (!p || !iface || !in_addr || !out_addr ||
        !in_mps || !out_mps || !interval || !in_type)
        return false;
    *iface = 0; *in_addr = 0; *out_addr = 0;
    *in_mps = 64; *out_mps = 64; *interval = 8; *in_type = 2;
    bool in_hid = false, found = false;
    u32 off = 0;
    while (off + 2 <= n) {
        u8 len = p[off], type = p[off + 1];
        if (len < 2 || off + len > n) break;
        if (type == 4 && len >= 9) {
            in_hid = true;   /* any class; identity checked by caller */
            if (in_hid) { *iface = p[off + 2]; found = true; }
        } else if (type == 5 && len >= 7 && in_hid &&
                   ((p[off + 3] & 3) == 3 ||
                    (p[off + 3] & 3) == 2)) {
            /* QEMU usb-braille endpoints are bulk type
               (rig diag3 config dump: 81/02 type 02);
               HID braille displays use interrupt. */
            u8 a = p[off + 2];
            u16 m = (u16)(p[off + 4] | ((p[off + 5] & 0x07) << 8));
            if ((a & 0x80) && !*in_addr) {
                *in_addr = a; *in_mps = m;
                *in_type = p[off + 3] & 3;
                *interval = p[off + 6] ? p[off + 6] : 8;
            } else if (!(a & 0x80) && !*out_addr) {
                *out_addr = a; *out_mps = m;
            }
        }
        off += len;
    }
    return found && *in_addr && *out_addr;
}

/* Report descriptor declares the Braille Display usage
 * page: global Usage Page item (0x05) with value 0x41,
 * or the 2-byte form (0x06 0x41 0x00). */
static inline bool braille_rdesc_is_braille(const u8 *p, u32 n) {
    if (!p) return false;
    for (u32 i = 0; i + 1 < n; i++) {
        if (p[i] == 0x05 && p[i + 1] == BRAILLE_USAGE_PAGE)
            return true;
        if (p[i] == 0x06 && i + 2 < n &&
            p[i + 1] == BRAILLE_USAGE_PAGE && p[i + 2] == 0)
            return true;
    }
    return false;
}

/* 8-dot braille pattern for a capital letter/digit,
 * dots numbered 1-8 left column top-down then right.
 * Unknown characters map to a blank cell. */
static inline u8 braille_cell_for(char c) {
    /* dot bits: 1=01 2=02 3=04 4=08 5=10 6=20 7=40 8=80 */
    switch (c) {
    case 'A': case '1': return 0x01;
    case 'B': case '2': return 0x03;
    case 'C': case '3': return 0x09;
    case 'D': case '4': return 0x19;
    case 'E': case '5': return 0x11;
    case 'F': case '6': return 0x0B;
    case 'G': case '7': return 0x1B;
    case 'H': case '8': return 0x13;
    case 'I': case '9': return 0x0A;
    case 'J': case '0': return 0x1A;
    case 'K': return 0x05;
    case 'L': return 0x07;
    case 'M': return 0x0D;
    case 'N': return 0x1D;
    case 'O': return 0x15;
    case 'P': return 0x0F;
    case 'Q': return 0x1F;
    case 'R': return 0x17;
    case 'S': return 0x0E;
    case 'T': return 0x1E;
    case 'U': return 0x25;
    case 'V': return 0x27;
    case 'W': return 0x3A;
    case 'X': return 0x2D;
    case 'Y': return 0x3D;
    case 'Z': return 0x35;
    default: return 0;
    }
}

/* Build an output report: report-id byte 0 followed by
 * BRAILLE_CELLS dot patterns for msg (blank padded).
 * Returns BRAILLE_REPORT_LEN. */
static inline u32 braille_build_report(u8 *out, const char *msg) {
    if (!out) return 0;
    out[0] = 0;
    for (u32 i = 0; i < BRAILLE_CELLS; i++)
        out[1 + i] = (msg && msg[i]) ? braille_cell_for(msg[i]) : 0;
    return BRAILLE_REPORT_LEN;
}

bool usb_braille_attach(usb_enum_device_t *d);
bool usb_braille_ready(void);
#endif
