/* usb_printer.h — O36-7 backend 4: USB printer class (class 7).
 * QEMU has no printer device model, so this backend is framework-only
 * until real hardware is attached: attach scans the configuration
 * descriptor for a class-7 interface and wires its bulk endpoints.
 * Printing itself reuses the PCL generator (print.c). */
#ifndef LONGOS_USB_PRINTER_H
#define LONGOS_USB_PRINTER_H
#include "types.h"
#include "usb_enum.h"

bool usb_printer_attach(usb_enum_device_t *d);
bool usb_printer_ready(void);
/* Send len bytes over bulk OUT; returns bytes actually sent. */
u32 usb_printer_send(const u8 *data, u32 len);

/* s121: printer class requests (USB Printer Class spec 4.2):
 * GET_DEVICE_ID (bm 0xA1, req 0, wValue=config<<8|iface-alt,
 * wIndex=iface), GET_PORT_STATUS (bm 0xA1, req 1, wIndex=iface,
 * 1 byte: bit5 paper-empty, bit4 selected, bit3 not-error),
 * SOFT_RESET (bm 0x21, req 2, wIndex=iface). QEMU has no printer
 * model, so these run only against real hardware; encodings and
 * the IEEE1284 parse below are host-tested. */
#define USB_PRINTER_REQ_GET_DEVICE_ID   0u
#define USB_PRINTER_REQ_GET_PORT_STATUS 1u
#define USB_PRINTER_REQ_SOFT_RESET      2u
static inline bool usb_printer_status_paper_empty(u8 st){ return (st & (1u<<5)) != 0; }
static inline bool usb_printer_status_selected(u8 st){ return (st & (1u<<4)) != 0; }
static inline bool usb_printer_status_no_error(u8 st){ return (st & (1u<<3)) != 0; }
/* IEEE1284 device ID: first two bytes are the total length (BE,
 * including themselves), then "KEY:value;KEY:value;" pairs.
 * Extract the value for `key` (e.g. "MDL", "MFG") into out
 * (NUL-terminated, truncated to cap-1). Returns value length
 * copied, or 0 when absent/malformed. Keys match case-insensitively
 * and must start at a pair boundary (start or after ';'). */
static inline u32 usb_printer_device_id_field(const u8 *id, u32 n,
                                              const char *key,
                                              char *out, u32 cap){
    if(!id || !key || !out || cap < 2 || n < 3) return 0;
    u32 total = ((u32)id[0] << 8) | id[1];
    if(total < 3 || total > n) total = n;
    u32 klen = 0; while(key[klen]) klen++;
    if(!klen) return 0;
    for(u32 pos = 2; pos + klen < total; pos++){
        if(pos > 2 && id[pos-1] != ';') continue;
        u32 i = 0;
        while(i < klen){
            u8 a = id[pos+i], b = (u8)key[i];
            if(a >= 'a' && a <= 'z') a = (u8)(a - 'a' + 'A');
            if(b >= 'a' && b <= 'z') b = (u8)(b - 'a' + 'A');
            if(a != b) break;
            i++;
        }
        if(i != klen || id[pos+klen] != ':') continue;
        u32 v = pos + klen + 1, copied = 0;
        while(v < total && id[v] != ';' && copied + 1 < cap)
            out[copied++] = (char)id[v++];
        out[copied] = 0;
        return copied;
    }
    return 0;
}

#endif
