/* acpi_pmt.c - s165 ACPI PM timer claim.
   Silent when no PMBA; present but stopped
   count is loud. */
#include "acpi_pmt.h"
#ifndef LONGOS_ACPI_PMT_HOST_TEST
#include "serial.h"

static inline void outl(u16 p, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static inline u32 inl(u16 p){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off){
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) |
         ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}

bool acpi_pmt_init(void){
    for(u32 bus = 0; bus < 8; bus++)
        for(u32 dev = 0; dev < 32; dev++)
            for(u32 fn = 0; fn < 8; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                if(!acpi_pmt_id_match((u16)id,
                                      (u16)(id >> 16)))
                    continue;
                u32 pmba = pcfg((u8)bus, (u8)dev, (u8)fn, 0x40);
                if(!acpi_pmt_enabled(pmba))
                    return false;   /* absent: silent */
                u16 port = (u16)(acpi_pmt_base(pmba) + 8);
                u32 a = inl(port);
                for(volatile u32 i = 0; i < 200000; i++) { }
                u32 b = inl(port);
                serial_text("[ACPI-PMT] pmba=");
                serial_hex32(pmba);
                serial_text(" count=");
                serial_hex32(a & 0xFFFFFFu);
                serial_text(":");
                serial_hex32(b & 0xFFFFFFu);
                serial_text(acpi_pmt_face_ok(pmba, a, b) ?
                    " PASS (unverified on real hw)\r\n" :
                    " FAIL\r\n");
                return acpi_pmt_face_ok(pmba, a, b);
            }
    return false;   /* absent: silent */
}
#endif
