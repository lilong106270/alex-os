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
#endif
