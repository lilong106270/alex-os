#ifndef LONGOS_PVSCSI_H
#define LONGOS_PVSCSI_H
#include "types.h"

/* s131 VMware PVSCSI (PCI 15ad:07c0), BAR0 MMIO.
   COMMAND 0x0, COMMAND_DATA 0x4, COMMAND_STATUS 0x8,
   INTR_STATUS 0x100c, KICK_NON_RW_IO 0x3014, KICK_RW_IO 0x4018.
   SETUP_RINGS command descriptor: reqRingNumPages u32,
   cmpRingNumPages u32, ringsStatePPN u64, reqRingPPNs[32] u64,
   cmpRingPPNs[32] u64 (528B, written as dwords to COMMAND_DATA
   after writing the command id to COMMAND).
   RingsState page: reqProdIdx/reqConsIdx/reqNumEntriesLog2,
   cmpProdIdx/cmpConsIdx/cmpNumEntriesLog2, reqCallThreshold
   (u32 each at +0..+24).
   RingReqDesc 128B: context u64 @0, dataAddr u64 @8,
   dataLen u64 @16, senseAddr u64 @24, senseLen u32 @32,
   flags u32 @36, cdb[16] @40, cdbLen u8 @56, lun[8] @57
   (lun[1] = LUN), bus u8 @65, target u8 @66, tag u8 @67,
   vcpuHint u8 @68, unused @69.
   RingCmpDesc 32B: context u64 @0, dataLen u64 @8,
   senseLen u32 @16, hostStatus u16 @20, scsiStatus u16 @22.
   Clean implementation from the PVSCSI interface layout. */
#define PVSCSI_CMD_SETUP_RINGS 3u
#define PVSCSI_FLAG_DIR_NONE 0x04u
#define PVSCSI_FLAG_DIR_TOHOST 0x08u
#define PVSCSI_FLAG_DIR_TODEVICE 0x10u
#define PVSCSI_SETUP_DWORDS 132u

static inline bool pvscsi_id_match(u16 vendor, u16 device){
    return vendor == 0x15ad && device == 0x07c0;
}
static inline void pvscsi_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline void pvscsi_put64(u8 *p, u64 v){
    pvscsi_put32(p, (u32)v); pvscsi_put32(p + 4, (u32)(v >> 32));
}
static inline u32 pvscsi_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 pvscsi_get64(const u8 *p){
    return (u64)pvscsi_get32(p) | ((u64)pvscsi_get32(p + 4) << 32);
}
static inline u32 pvscsi_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}
/* Build the SETUP_RINGS descriptor (1 req page, 1 cmp page). */
static inline void pvscsi_setup_rings_desc(u8 *p, u64 state_pa,
                                           u64 req_pa, u64 cmp_pa){
    for(u32 i = 0; i < PVSCSI_SETUP_DWORDS * 4; i++) p[i] = 0;
    pvscsi_put32(p + 0, 1);
    pvscsi_put32(p + 4, 1);
    pvscsi_put64(p + 8, state_pa >> 12);
    pvscsi_put64(p + 16, req_pa >> 12);
    pvscsi_put64(p + 16 + 32 * 8, cmp_pa >> 12);
}
/* Fill one 128B request descriptor. */
static inline void pvscsi_req_desc(u8 *p, u64 context, u64 data_pa,
                                   u64 data_len, u64 sense_pa,
                                   u32 flags, const u8 *cdb,
                                   u32 cdb_len, u8 target){
    for(u32 i = 0; i < 128; i++) p[i] = 0;
    pvscsi_put64(p + 0, context);
    pvscsi_put64(p + 8, data_pa);
    pvscsi_put64(p + 16, data_len);
    pvscsi_put64(p + 24, sense_pa);
    pvscsi_put32(p + 32, 64);
    pvscsi_put32(p + 36, flags);
    for(u32 i = 0; i < cdb_len && i < 16; i++) p[40 + i] = cdb[i];
    p[56] = (u8)cdb_len;
    p[66] = target;
}
static inline bool pvscsi_cmp_ok(const u8 *p, u64 context){
    if(pvscsi_get64(p) != context) return false;
    u16 host = (u16)(p[20] | (p[21] << 8));
    u16 scsi = (u16)(p[22] | (p[23] << 8));
    return host == 0 && scsi == 0;
}
bool pvscsi_init(void);
#endif
