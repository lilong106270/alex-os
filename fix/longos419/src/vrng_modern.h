#ifndef LONGOS_VRNG_MODERN_H
#define LONGOS_VRNG_MODERN_H
#include "types.h"

/* s159 virtio-rng modern (non-transitional,
   1af4:1044, virtio 1.x 5.4). virtio_rng.c
   claims only the legacy device 0x1005; the
   modern-only variant was uncovered. Claim
   face: modern caps, VERSION_1 feature,
   queue 0, DRIVER_OK, one 32-byte entropy
   read (device writes the posted buffer). */
#define VRNG_MODERN_VENDOR 0x1AF4u
#define VRNG_MODERN_DEVICE 0x1044u
#define VRNG_MODERN_BYTES 32u

static inline bool vrng_modern_id_ok(u16 vendor,
                                     u16 device){
    return vendor == VRNG_MODERN_VENDOR &&
           device == VRNG_MODERN_DEVICE;
}
static inline bool vrng_modern_used_ok(long used,
                                       u32 want){
    return used > 0 && (u32)used <= want;
}
static inline bool vrng_modern_entropy_ok(
        const u8 *buf, u32 n){
    u8 any = 0;
    for(u32 i = 0; i < n; i++) any |= buf[i];
    return n > 0 && any != 0;
}
bool vrng_modern_init(void);
#endif
