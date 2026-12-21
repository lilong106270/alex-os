#ifndef LONGOS_USB_UAS_H
#define LONGOS_USB_UAS_H
#include "types.h"
#include "usb_enum.h"
/* s110 P7: USB Attached SCSI (UAS, class 08 subclass 06 protocol
 * 0x62). Command/status/data pipes with Information Units;
 * streams are optional in this implementation (single command
 * outstanding, stream id 0). BOT devices stay on usb_msc. */
#define UAS_IU_COMMAND 0x01
#define UAS_IU_SENSE   0x03
#define UAS_IU_RESPONSE 0x04
#define UAS_IU_TASK    0x05
u32 uas_build_command_iu(u8 *buf, u32 cap, u16 tag, const u8 *cdb, u8 cdb_len);
int uas_parse_status_iu(const u8 *buf, u32 len, u16 *tag, u8 *status);
typedef struct {
    bool found; u8 iface;
    u8 cmd_addr, stat_addr, in_addr, out_addr;
    u16 cmd_mps, stat_mps, in_mps, out_mps;
} usb_uas_info_t;
bool usb_uas_scan_config(const u8 *p, u32 n, usb_uas_info_t *out);
bool usb_uas_attach(usb_enum_device_t *d);
#endif
