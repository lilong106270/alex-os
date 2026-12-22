#ifndef LONGOS_AHCI_H
#define LONGOS_AHCI_H
#include "types.h"
#include "device.h"
bool ahci_probe(device_t*);
bool ahci_start(device_t*);
void ahci_stop(device_t*);
extern driver_t ahci_driver;

/* s124 NCQ pure helpers. HBA CAP (offset 0x00) bit30 SNCQ;
 * IDENTIFY word 76 bit8 = NCQ supported, word 75 bits 4:0 =
 * queue depth - 1 (ATA IDENTIFY DEVICE data). FPDMA QUEUED FIS:
 * features = sector count, sector-count field = tag << 3. */
static inline bool ahci_ncq_supported(u32 cap, u16 id76){
    return (cap & (1u<<30)) && (id76 & (1u<<8));
}
static inline u32 ahci_queue_depth(u16 id75){
    return (u32)(id75 & 0x1fu) + 1u;
}
static inline u8 ahci_ncq_tag_field(u32 tag){
    return (u8)((tag & 0x1fu) << 3);
}

/* s125 ATAPI pure helpers. PxSIG signatures: ATA disk 0x00000101,
 * ATAPI (packet) device 0xEB140101. PACKET command FIS: features
 * bit0 = DMA, LBA mid/high = byte-count limit. READ CAPACITY data:
 * last LBA BE32 + block length BE32 (2048 for optical). */
static inline bool ahci_sig_atapi(u32 sig){ return sig == 0xEB140101u; }
static inline bool ahci_sig_ata(u32 sig){ return sig == 0x00000101u; }
static inline u64 ahci_atapi_capacity_sectors(const u8 d[8]){
    u32 last = ((u32)d[0]<<24)|((u32)d[1]<<16)|((u32)d[2]<<8)|d[3];
    u32 blen = ((u32)d[4]<<24)|((u32)d[5]<<16)|((u32)d[6]<<8)|d[7];
    if(blen != 2048) return 0;
    return (u64)last + 1;
}
static inline void ahci_atapi_cdb_read10(u8 cdb[12], u32 lba, u16 count){
    for(int i=0;i<12;i++) cdb[i]=0;
    cdb[0]=0x28;
    cdb[2]=(u8)(lba>>24); cdb[3]=(u8)(lba>>16); cdb[4]=(u8)(lba>>8); cdb[5]=(u8)lba;
    cdb[7]=(u8)(count>>8); cdb[8]=(u8)count;
}
#endif
