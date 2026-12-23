#ifndef LONGOS_VIRTIO_MEM_H
#define LONGOS_VIRTIO_MEM_H
#include "types.h"

/* s135 virtio-mem (PCI 1af4:1058, device id 24). Modern
   transport, no virtqueue. Config (QEMU 8.2 layout proven
   by rig dump): block_size u64 @0, node_id u16 @8,
   region address u64 @16, usable_region_size u64 @24,
   plugged_size u64 @32, requested_size u64 @48. The host
   requests a plugged size; the guest plugs by writing
   plugged_size (single 64-bit MMIO write) and the memory
   is accessible at the region address. Features bit0+bit1
   must both be acked or FEATURES_OK is cleared.
   Clean implementation from the virtio-mem layout. */
static inline bool vmem_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1058;
}
#define VMEM_CFG_BLOCK_SIZE 0u
#define VMEM_CFG_NODE_ID    8u
#define VMEM_CFG_REGION    16u
#define VMEM_CFG_REQUESTED 48u
#define VMEM_CFG_USABLE    24u
#define VMEM_CFG_PLUGGED   32u
#define VMEM_MAGIC_LEN 8u
static inline bool vmem_cfg_ok(u64 block, u64 requested,
                               u64 usable){
    return block >= 4096 && requested >= block &&
           usable >= requested &&
           (requested % block) == 0;
}
static inline const char *vmem_magic(void){
    return "ALEXS135";
}
static inline bool vmem_magic_ok(const volatile u8 *p){
    const char *m = vmem_magic();
    for(u32 i = 0; i < VMEM_MAGIC_LEN; i++)
        if(p[i] != (u8)m[i]) return false;
    return true;
}
bool virtio_mem_init(void);
#endif
