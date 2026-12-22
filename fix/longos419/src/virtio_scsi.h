#ifndef LONGOS_VIRTIO_SCSI_H
#define LONGOS_VIRTIO_SCSI_H
#include "types.h"

/* s125 virtio-scsi (virtio 1.x 5.6). Modern transport, request
   queue index 2 (0=control, 1=event). Request/response layouts are
   the spec structs with the default cdb_size=32 / sense_size=96. */
#define VSCSI_CDB_SIZE   32
#define VSCSI_SENSE_SIZE 96
#define VSCSI_REQ_SIZE   (8 + 8 + 3 + VSCSI_CDB_SIZE)          /* 51 */
#define VSCSI_RESP_SIZE  (4 + 4 + 2 + 1 + 1 + VSCSI_SENSE_SIZE) /* 108 */
#define VSCSI_RESP_OK    0

/* LUN encoding: byte0=1, byte1=target, byte2=0x40|(lun>>8) for
   single-level LUN addressing, byte3=lun&0xff, rest 0. */
static inline void vscsi_lun_encode(u8 lun[8], u8 target, u16 lun_id){
    lun[0] = 1; lun[1] = target;
    lun[2] = (u8)(0x40u | ((lun_id >> 8) & 0x3fu));
    lun[3] = (u8)(lun_id & 0xffu);
    lun[4] = lun[5] = lun[6] = lun[7] = 0;
}
/* READ CAPACITY(10) data: last LBA BE32 + block length BE32.
   Returns sector count (last+1), 0 when block length is not 512. */
static inline u64 vscsi_capacity_sectors(const u8 d[8]){
    u32 last = ((u32)d[0]<<24)|((u32)d[1]<<16)|((u32)d[2]<<8)|d[3];
    u32 blen = ((u32)d[4]<<24)|((u32)d[5]<<16)|((u32)d[6]<<8)|d[7];
    if(blen != 512) return 0;
    return (u64)last + 1;
}
static inline void vscsi_cdb_read10(u8 cdb[10], u32 lba, u16 count){
    cdb[0]=0x28; cdb[1]=0;
    cdb[2]=(u8)(lba>>24); cdb[3]=(u8)(lba>>16); cdb[4]=(u8)(lba>>8); cdb[5]=(u8)lba;
    cdb[6]=0; cdb[7]=(u8)(count>>8); cdb[8]=(u8)count; cdb[9]=0;
}
bool virtio_scsi_init(void);
#endif
