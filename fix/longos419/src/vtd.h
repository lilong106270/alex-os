#ifndef LONGOS_VTD_H
#define LONGOS_VTD_H
#include "types.h"

/* s144 Intel VT-d DMA remapping: ACPI DMAR table with
   DRHD (DMA Remapping Hardware Unit Definition, type 0)
   entries pointing at the register block: VER +0x00,
   CAP +0x08, ECAP +0x10, GCMD +0x18, GSTS +0x1C.
   Clean implementation from the DMAR/VT-d register
   layout; claim only, translation not enabled. */
#define VTD_REG_VER  0x00u
#define VTD_REG_CAP  0x08u
#define VTD_REG_ECAP 0x10u
#define VTD_REG_GSTS 0x1Cu

#define DMAR_HDR_LEN   48u  /* ACPI hdr 36 + HAW/flags/rsvd */
#define DMAR_TYPE_DRHD 0u

static inline u16 vtd_rd16(const u8 *p){
    return (u16)(p[0] | ((u16)p[1] << 8));
}
static inline u64 vtd_rd64(const u8 *p){
    u64 v = 0;
    for(u32 i = 0; i < 8; i++) v |= (u64)p[i] << (8u * i);
    return v;
}
/* Find first DRHD register base in a DMAR table body.
   Returns 0 when absent/malformed (bounded walk). */
static inline u64 vtd_dmar_drhd_base(const u8 *t, u32 len){
    if(!t || len < DMAR_HDR_LEN + 16u) return 0;
    u32 off = DMAR_HDR_LEN;
    while(off + 16u <= len){
        u16 type = vtd_rd16(t + off);
        u16 slen = vtd_rd16(t + off + 2);
        if(slen < 16u || off + slen > len) return 0;
        if(type == DMAR_TYPE_DRHD){
            u64 base = vtd_rd64(t + off + 8);
            if(base) return base;
        }
        off += slen;
    }
    return 0;
}
static inline bool vtd_ver_ok(u32 ver){
    return ver != 0 && ver != 0xFFFFFFFFu;
}
bool vtd_init(void);
#endif
