#ifndef LONGOS_USB_MSC_H
#define LONGOS_USB_MSC_H
#include "types.h"
#include "usb_enum.h"
/* If the enumerated device exposes a Mass Storage (BOT/SCSI) interface,
   configure its bulk endpoints, probe it with SCSI commands, and register
   it as a block device. Returns true when a block device was registered. */
bool usb_msc_attach(usb_enum_device_t*d);

/* s121: BOT CBW/CSW pure helpers (USB MSC BOT spec 5.1/5.2), shared
 * by the xHCI claim path and the EHCI bulk probe; host-testable. */
static inline void usb_bot_put_le32(u8 *p, u32 v){
    p[0]=(u8)v; p[1]=(u8)(v>>8); p[2]=(u8)(v>>16); p[3]=(u8)(v>>24);
}
static inline u32 usb_bot_get_le32(const u8 *p){
    return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
/* Build a 31-byte CBW: signature USBC, tag, transfer length,
 * flags (0x80 = data IN), LUN 0, CDB length + CDB. */
static inline void usb_bot_cbw(u8 *cbw, u32 tag, u32 len, bool in,
                               const u8 *cdb, u8 cdb_len){
    for(int i=0;i<31;i++) cbw[i]=0;
    usb_bot_put_le32(cbw+0, 0x43425355u);
    usb_bot_put_le32(cbw+4, tag);
    usb_bot_put_le32(cbw+8, len);
    cbw[12] = in ? 0x80 : 0x00;
    cbw[13] = 0;
    cbw[14] = cdb_len;
    for(int i=0;i<cdb_len && i<16;i++) cbw[15+i]=cdb[i];
}
/* Validate a 13-byte CSW against the CBW tag; returns status byte
 * (0 pass, 1 check condition, 2 phase error) or -1 on bad
 * signature/tag. Residue (bytes not transferred) via *residue. */
static inline int usb_bot_csw_status(const u8 *csw, u32 tag, u32 *residue){
    if(usb_bot_get_le32(csw+0) != 0x53425355u) return -1;
    if(usb_bot_get_le32(csw+4) != tag) return -1;
    if(residue) *residue = usb_bot_get_le32(csw+8);
    return csw[12];
}
#endif
