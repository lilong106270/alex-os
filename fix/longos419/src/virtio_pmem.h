#ifndef LONGOS_VIRTIO_PMEM_H
#define LONGOS_VIRTIO_PMEM_H
#include "types.h"

/* s130 virtio-pmem (PCI 1af4:105b, device id 27). Modern
   transport; config: start u64 @0 (guest physical address of the
   persistent region), size u64 @8. Request queue 0 carries
   flush requests: req {type u32} type 0 = FLUSH, resp {ret u32}
   0 = success. Clean implementation from the virtio-pmem layout. */
#define VPMEM_REQ_FLUSH 0u
#define VPMEM_MAGIC_LEN 12u

static inline bool vpmem_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x105b;
}
static inline bool vpmem_cfg_ok(u64 start, u64 size){
    return start != 0 && size >= 4096 && (start & 0xFFF) == 0;
}
static inline void vpmem_flush_req(u8 *p){
    p[0] = (u8)VPMEM_REQ_FLUSH; p[1] = 0; p[2] = 0; p[3] = 0;
}
static inline bool vpmem_flush_ok(const u8 *resp, u32 got){
    if(got < 4) return false;
    return resp[0] == 0 && resp[1] == 0 && resp[2] == 0 && resp[3] == 0;
}
static inline const char *vpmem_magic(void){ return "ALEXS130PMEM"; }
static inline bool vpmem_magic_ok(const volatile u8 *p){
    const char *m = vpmem_magic();
    for(u32 i = 0; i < VPMEM_MAGIC_LEN; i++)
        if(p[i] != (u8)m[i]) return false;
    return true;
}
bool virtio_pmem_init(void);
#endif
