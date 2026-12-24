/* amd_iommu.c - s145 AMD-Vi claim, polled. Parses
   the ACPI IVRS table for an IVHD MMIO base and
   reads EXT_FEAT/CONTROL. Translation is NOT
   enabled. Silent when no IVRS table exists;
   present but failing is loud, never fatal. */
#include "amd_iommu.h"
#ifndef AMD_IOMMU_HOST_TEST
#include "acpi.h"
#include "serial.h"

bool amd_iommu_init(void){
    u32 len = 0;
    const u8 *t = acpi_find_table("IVRS", &len);
    if(!t) return false;   /* absent: silent */
    u64 base = amd_iommu_ivrs_base(t, len);
    if(!base){
        serial_text("[AMDIOMMU] FAIL no IVHD len=");
        serial_hex32(len);
        serial_text("\r\n");
        return false;
    }
    volatile u8 *r = (volatile u8 *)(uptr)base;
    u64 dev_tbl = *(volatile u64 *)(r + AMDIOMMU_REG_DEV_TBL);
    u64 control = *(volatile u64 *)(r + AMDIOMMU_REG_CONTROL);
    u64 ext = *(volatile u64 *)(r + AMDIOMMU_REG_EXT_FEAT);
    bool ok = amd_iommu_ext_feat_ok(ext);
    serial_text("[AMDIOMMU] base=");
    serial_hex64(base);
    serial_text(" devtbl=");
    serial_hex64(dev_tbl);
    serial_text(" ctl=");
    serial_hex64(control);
    serial_text(" extfeat=");
    serial_hex64(ext);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
