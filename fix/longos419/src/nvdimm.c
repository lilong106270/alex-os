/* nvdimm.c - s145 NVDIMM NFIT claim. Parses the ACPI
   NFIT table for a System Physical Address range.
   The range is reported, not mapped or written.
   Silent when no NFIT table exists; present but
   malformed is loud, never fatal. */
#include "nvdimm.h"
#ifndef NVDIMM_HOST_TEST
#include "acpi.h"
#include "serial.h"

bool nvdimm_init(void){
    u32 len = 0;
    const u8 *t = acpi_find_table("NFIT", &len);
    if(!t) return false;   /* absent: silent */
    u64 base = 0, size = 0;
    bool ok = nvdimm_nfit_spa(t, len, &base, &size);
    serial_text("[NVDIMM] nfitlen=");
    serial_hex32(len);
    serial_text(" base=");
    serial_hex64(base);
    serial_text(" size=");
    serial_hex64(size);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
