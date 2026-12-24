#ifndef LONGOS_AMD_IOMMU_H
#define LONGOS_AMD_IOMMU_H
#include "types.h"

/* s145 AMD-Vi (AMD IOMMU) DMA remapping. The PCI
   function (1022:0000 class 08/06 in QEMU, 1022:1419
   on real silicon) has no BARs; the MMIO register
   block base comes from the ACPI IVRS table IVHD
   entry (type 10h/11h: devid u16, cap_ptr u16,
   mmio_phys u64 at +8), the same firmware-table
   route as the s144 Intel VT-d DMAR claim. MMIO
   layout from the AMD IOMMU register map:
   +0x00 Device Table Base, +0x08 Command Buffer
   Base, +0x10 Event Log Base, +0x18 Control,
   +0x20 Exclusion Base, +0x28 Exclusion Limit,
   +0x30 Extended Feature. Clean implementation;
   claim only, translation not enabled. */
#define AMDIOMMU_VENDOR 0x1022u
#define AMDIOMMU_DEVICE 0x1419u
#define AMDIOMMU_CLASS 0x08u
#define AMDIOMMU_SUBCLASS 0x06u
#define AMDIOMMU_REG_DEV_TBL  0x00u
#define AMDIOMMU_REG_CONTROL  0x18u
#define AMDIOMMU_REG_EXT_FEAT 0x30u

#define IVRS_HDR_LEN 48u
#define IVHD_TYPE_10 0x10u
#define IVHD_TYPE_11 0x11u

static inline bool amd_iommu_id_match(u16 vendor, u16 device,
                                      u8 class_code, u8 subclass){
    return vendor == AMDIOMMU_VENDOR &&
           (device == AMDIOMMU_DEVICE ||
            (class_code == AMDIOMMU_CLASS &&
             subclass == AMDIOMMU_SUBCLASS));
}
static inline bool amd_iommu_ext_feat_ok(u64 v){
    return v != 0 && v != 0xFFFFFFFFFFFFFFFFull;
}
static inline u16 amd_iommu_rd16(const u8 *p){
    return (u16)(p[0] | ((u16)p[1] << 8));
}
static inline u64 amd_iommu_rd64(const u8 *p){
    u64 v = 0;
    for(u32 i = 0; i < 8; i++) v |= (u64)p[i] << (8u * i);
    return v;
}
/* Find first IVHD MMIO base in an IVRS table body.
   Returns 0 when absent/malformed (bounded walk). */
static inline u64 amd_iommu_ivrs_base(const u8 *t, u32 len){
    if(!t || len < IVRS_HDR_LEN + 16u) return 0;
    u32 off = IVRS_HDR_LEN;
    while(off + 16u <= len){
        u8 type = t[off];
        u16 slen = amd_iommu_rd16(t + off + 2);
        if(slen < 16u || off + slen > len) return 0;
        if(type == IVHD_TYPE_10 || type == IVHD_TYPE_11){
            u64 base = amd_iommu_rd64(t + off + 8);
            if(base) return base;
        }
        off += slen;
    }
    return 0;
}
bool amd_iommu_init(void);
#endif
