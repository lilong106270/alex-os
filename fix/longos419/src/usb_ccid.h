/* usb_ccid.h — s118 P7: USB CCID smart-card reader (class 0x0B).
 * Pure helpers (message header build/parse, config scan) are
 * host-testable; claim path in usb_ccid.c. QEMU usb-ccid model
 * verified in rig; real readers unverified, stated. */
#ifndef LONGOS_USB_CCID_H
#define LONGOS_USB_CCID_H
#include "types.h"
#include "usb_enum.h"

#define CCID_PC_TO_RDR_GET_SLOT_STATUS 0x65
#define CCID_RDR_TO_PC_SLOT_STATUS     0x81
#define CCID_HDR_LEN 10

/* Build a 10-byte CCID bulk header: type, dwLength LE, slot, seq,
 * 3 RFU bytes. Returns CCID_HDR_LEN. */
static inline u32 ccid_build_header(u8 *out, u8 type, u32 payload_len,
                                    u8 slot, u8 seq) {
    if (!out) return 0;
    out[0] = type;
    out[1] = (u8)payload_len; out[2] = (u8)(payload_len >> 8);
    out[3] = (u8)(payload_len >> 16); out[4] = (u8)(payload_len >> 24);
    out[5] = slot; out[6] = seq;
    out[7] = 0; out[8] = 0; out[9] = 0;
    return CCID_HDR_LEN;
}
/* Parse a CCID bulk header; false on short buffer. */
static inline bool ccid_parse_header(const u8 *p, u32 n, u8 *type,
                                     u32 *payload_len, u8 *slot, u8 *seq) {
    if (!p || n < CCID_HDR_LEN || !type || !payload_len) return false;
    *type = p[0];
    *payload_len = (u32)p[1] | ((u32)p[2] << 8) | ((u32)p[3] << 16) |
                   ((u32)p[4] << 24);
    if (slot) *slot = p[5];
    if (seq) *seq = p[6];
    return true;
}
/* Scan config blob for a class-0x0B interface bulk pair (pure). */
static inline bool ccid_scan_config(const u8 *p, u32 n, u8 *iface,
                                    u8 *in_addr, u8 *out_addr,
                                    u16 *in_mps, u16 *out_mps) {
    if (!p || !iface || !in_addr || !out_addr || !in_mps || !out_mps)
        return false;
    *iface = 0; *in_addr = 0; *out_addr = 0; *in_mps = 64; *out_mps = 64;
    bool in_ccid = false, found = false;
    u32 off = 0;
    while (off + 2 <= n) {
        u8 len = p[off], type = p[off + 1];
        if (len < 2 || off + len > n) break;
        if (type == 4 && len >= 9) {
            in_ccid = p[off + 5] == 0x0B;
            if (in_ccid) { *iface = p[off + 2]; found = true; }
        } else if (type == 5 && len >= 7 && in_ccid && (p[off + 3] & 3) == 2) {
            u8 a = p[off + 2];
            u16 m = (u16)(p[off + 4] | ((p[off + 5] & 0x07) << 8));
            if ((a & 0x80) && !*in_addr) { *in_addr = a; *in_mps = m; }
            else if (!(a & 0x80) && !*out_addr) { *out_addr = a; *out_mps = m; }
        }
        off += len;
    }
    return found && *in_addr && *out_addr;
}

bool usb_ccid_attach(usb_enum_device_t *d);
bool usb_ccid_ready(void);
#endif
