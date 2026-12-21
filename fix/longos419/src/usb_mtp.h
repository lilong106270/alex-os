/* usb_mtp.h — s118 P7: USB MTP/PTP still-image class (06/01/01).
 * Pure helpers (PTP container build/parse, config scan) are
 * host-testable; claim path in usb_mtp.c. QEMU usb-mtp model
 * verified in rig; real cameras/phones unverified, stated. */
#ifndef LONGOS_USB_MTP_H
#define LONGOS_USB_MTP_H
#include "types.h"
#include "usb_enum.h"

#define MTP_CONTAINER_COMMAND  1
#define MTP_CONTAINER_DATA     2
#define MTP_CONTAINER_RESPONSE 3
#define MTP_OP_GET_DEVICE_INFO 0x1001
#define MTP_RESP_OK            0x2001
#define MTP_HDR_LEN 12

/* Build a PTP bulk container header: length LE, type, code, tid.
 * Returns total container length (header + payload). */
static inline u32 mtp_build_header(u8 *out, u16 type, u16 code, u32 tid,
                                   u32 payload_len) {
    if (!out) return 0;
    u32 total = MTP_HDR_LEN + payload_len;
    out[0] = (u8)total; out[1] = (u8)(total >> 8);
    out[2] = (u8)(total >> 16); out[3] = (u8)(total >> 24);
    out[4] = (u8)type; out[5] = (u8)(type >> 8);
    out[6] = (u8)code; out[7] = (u8)(code >> 8);
    out[8] = (u8)tid; out[9] = (u8)(tid >> 8);
    out[10] = (u8)(tid >> 16); out[11] = (u8)(tid >> 24);
    return total;
}
/* Parse a PTP bulk container header; false on short/invalid. */
static inline bool mtp_parse_header(const u8 *p, u32 n, u32 *total,
                                    u16 *type, u16 *code, u32 *tid) {
    if (!p || n < MTP_HDR_LEN || !total || !type || !code) return false;
    *total = (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
             ((u32)p[3] << 24);
    *type = (u16)(p[4] | (p[5] << 8));
    *code = (u16)(p[6] | (p[7] << 8));
    if (tid) *tid = (u32)p[8] | ((u32)p[9] << 8) | ((u32)p[10] << 16) |
                    ((u32)p[11] << 24);
    return *total >= MTP_HDR_LEN;
}
/* Scan config blob for a 06/01/01 interface bulk pair (pure). */
static inline bool mtp_scan_config(const u8 *p, u32 n, u8 *iface,
                                   u8 *in_addr, u8 *out_addr,
                                   u16 *in_mps, u16 *out_mps) {
    if (!p || !iface || !in_addr || !out_addr || !in_mps || !out_mps)
        return false;
    *iface = 0; *in_addr = 0; *out_addr = 0; *in_mps = 64; *out_mps = 64;
    bool in_mtp = false, found = false;
    u32 off = 0;
    while (off + 2 <= n) {
        u8 len = p[off], type = p[off + 1];
        if (len < 2 || off + len > n) break;
        if (type == 4 && len >= 9) {
            in_mtp = p[off + 5] == 0x06 && p[off + 6] == 0x01 &&
                     p[off + 7] == 0x01;
            if (in_mtp) { *iface = p[off + 2]; found = true; }
        } else if (type == 5 && len >= 7 && in_mtp && (p[off + 3] & 3) == 2) {
            u8 a = p[off + 2];
            u16 m = (u16)(p[off + 4] | ((p[off + 5] & 0x07) << 8));
            if ((a & 0x80) && !*in_addr) { *in_addr = a; *in_mps = m; }
            else if (!(a & 0x80) && !*out_addr) { *out_addr = a; *out_mps = m; }
        }
        off += len;
    }
    return found && *in_addr && *out_addr;
}

bool usb_mtp_attach(usb_enum_device_t *d);
bool usb_mtp_ready(void);
#endif
