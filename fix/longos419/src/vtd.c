/* vtd.c - s144 Intel VT-d claim, polled. Parses the
   ACPI DMAR table for a DRHD register base and reads
   VER/CAP/ECAP/GSTS. Translation is NOT enabled (that
   would need page tables + invalidation queues and
   would break DMA for every other driver). Silent
   when no DMAR table exists; present but failing is
   loud, never fatal. */
#include "vtd.h"
#ifndef VTD_HOST_TEST
#include "acpi.h"
#include "serial.h"

bool vtd_init(void){
    u32 len = 0;
    const u8 *t = acpi_find_table("DMAR", &len);
    if(!t) return false;   /* absent: silent */
    u64 base = vtd_dmar_drhd_base(t, len);
    if(!base){
        serial_text("[VTD] FAIL no DRHD len=");
        serial_hex32(len);
        serial_text("\r\n");
        return false;
    }
    volatile u8 *r = (volatile u8 *)(uptr)base;
    u32 ver = *(volatile u32 *)(r + VTD_REG_VER);
    u64 cap = *(volatile u64 *)(r + VTD_REG_CAP);
    u64 ecap = *(volatile u64 *)(r + VTD_REG_ECAP);
    u32 gsts = *(volatile u32 *)(r + VTD_REG_GSTS);
    bool ok = vtd_ver_ok(ver) && cap != 0;
    serial_text("[VTD] base=");
    serial_hex64(base);
    serial_text(" ver=");
    serial_hex32(ver);
    serial_text(" cap=");
    serial_hex64(cap);
    serial_text(" ecap=");
    serial_hex64(ecap);
    serial_text(" gsts=");
    serial_hex32(gsts);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
