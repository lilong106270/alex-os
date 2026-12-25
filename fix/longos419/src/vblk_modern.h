#ifndef LONGOS_VBLK_MODERN_H
#define LONGOS_VBLK_MODERN_H
#include "types.h"

/* s160 virtio-blk modern (non-transitional,
   1af4:1042, virtio 1.x 5.2). virtio_blk.c claims
   only the legacy device 0x1001; the modern-only
   variant was uncovered (net/console/balloon/
   scsi/rng modern faces already exist). Claim
   face: modern caps, VERSION_1 feature, config
   capacity, queue 0 READ of sector 0 with status
   byte 0. No block registration yet. */
#define VBLK_MODERN_VENDOR 0x1AF4u
#define VBLK_MODERN_DEVICE 0x1042u
#define VBLK_MODERN_SECTOR 512u

static inline bool vblk_modern_id_ok(u16 vendor,
                                     u16 device){
    return vendor == VBLK_MODERN_VENDOR &&
           device == VBLK_MODERN_DEVICE;
}
static inline bool vblk_modern_cap_ok(u64 sectors){
    return sectors > 0;
}
static inline bool vblk_modern_used_ok(long used,
                                       u32 want){
    return used > 0 && (u32)used <= want;
}
static inline bool vblk_modern_status_ok(u8 status){
    return status == 0;
}
bool vblk_modern_init(void);
#endif
