#ifndef LONGOS_VMGENID_H
#define LONGOS_VMGENID_H
#include "types.h"

/* s140 VM Generation ID (QEMU vmgenid / Hyper-V style):
   GUID exposed via fw_cfg file etc/vmgenid_guid, a 4KiB
   blob with 40 zero bytes up front (so firmware does not
   mistake it for an ACPI table) and the 16-byte GUID at
   offset 40, little-endian field order. etc/vmgenid_addr
   holds the 8-byte guest address of the blob. Clean
   implementation from the vmgenid specification layout. */
#define VMGENID_GUID_FILE "etc/vmgenid_guid"
#define VMGENID_ADDR_FILE "etc/vmgenid_addr"
#define VMGENID_GUID_OFF 40u
#define VMGENID_GUID_LEN 16u
#define VMGENID_BLOB_MIN (VMGENID_GUID_OFF + VMGENID_GUID_LEN)
static inline bool vmgenid_guid_nonzero(const u8 *g){
    u8 acc = 0;
    for(u32 i = 0; i < VMGENID_GUID_LEN; i++) acc |= g[i];
    return acc != 0;
}
/* First GUID field as stored: LE u32 of bytes 0..3. */
static inline u32 vmgenid_guid_lo(const u8 *g){
    return (u32)g[0] | ((u32)g[1] << 8) |
           ((u32)g[2] << 16) | ((u32)g[3] << 24);
}
static inline u64 vmgenid_addr_le(const u8 *p){
    u64 v = 0;
    for(u32 i = 0; i < 8; i++) v |= (u64)p[i] << (8 * i);
    return v;
}
bool vmgenid_init(void);
#endif
