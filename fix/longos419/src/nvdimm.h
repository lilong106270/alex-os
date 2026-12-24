#ifndef LONGOS_NVDIMM_H
#define LONGOS_NVDIMM_H
#include "types.h"

/* s145 NVDIMM via ACPI NFIT (NVDIMM Firmware
   Interface Table): standard ACPI header (36) plus
   reserved (4), then a walk of structures, each
   type u16 + length u16. Type 0 is the System
   Physical Address Range Structure: index u16,
   flags u16, reserved u32, proximity domain u32,
   address range type GUID 16 bytes, SPA base u64
   at +32, SPA size u64 at +40. Clean implementation
   from the NFIT layout; claim only, the persistent
   range is not mapped or written. */
#define NFIT_HDR_LEN 40u
#define NFIT_TYPE_SPA 0u
#define NFIT_SPA_MIN_LEN 56u

static inline u16 nvdimm_rd16(const u8 *p){
    return (u16)(p[0] | ((u16)p[1] << 8));
}
static inline u64 nvdimm_rd64(const u8 *p){
    u64 v = 0;
    for(u32 i = 0; i < 8; i++) v |= (u64)p[i] << (8u * i);
    return v;
}
/* Find the first SPA range with nonzero size.
   Returns false when absent/malformed (bounded). */
static inline bool nvdimm_nfit_spa(const u8 *t, u32 len,
                                   u64 *base_out, u64 *size_out){
    if(!t || len < NFIT_HDR_LEN + 4u) return false;
    u32 off = NFIT_HDR_LEN;
    while(off + 4u <= len){
        u16 type = nvdimm_rd16(t + off);
        u16 slen = nvdimm_rd16(t + off + 2);
        if(slen < 4u || off + slen > len) return false;
        if(type == NFIT_TYPE_SPA && slen >= NFIT_SPA_MIN_LEN){
            u64 base = nvdimm_rd64(t + off + 32);
            u64 size = nvdimm_rd64(t + off + 40);
            if(size){
                *base_out = base;
                *size_out = size;
                return true;
            }
        }
        off += slen;
    }
    return false;
}
bool nvdimm_init(void);
#endif
