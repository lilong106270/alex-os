/* acpi_gpe.c - s167 ACPI GPE0 claim. */
#include "acpi_gpe.h"
#ifndef LONGOS_ACPI_GPE_HOST_TEST
#include "serial.h"
static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off){
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) |
         ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}
bool acpi_gpe_init(void){
    for(u32 bus = 0; bus < 8; bus++)
        for(u32 dev = 0; dev < 32; dev++)
            for(u32 fn = 0; fn < 8; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                if(!acpi_gpe_id_match((u16)id, (u16)(id >> 16))) continue;
                u32 pmba = pcfg((u8)bus, (u8)dev, (u8)fn, 0x40);
                if(!acpi_gpe_enabled(pmba)) return false;
                u16 base = acpi_gpe_base(pmba);
                u32 sts = inl((u16)(base + 0x20));
                u32 en = inl((u16)(base + 0x24));
                u32 w28 = inl((u16)(base + 0x28));
                serial_text("[ACPI-GPE] pmba="); serial_hex32(pmba);
                serial_text(" sts="); serial_hex32(sts);
                serial_text(" en="); serial_hex32(en);
                serial_text(" w28="); serial_hex32(w28);
                serial_text(acpi_gpe_face_ok(pmba, sts, en) ?
                    " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
                return acpi_gpe_face_ok(pmba, sts, en);
            }
    return false;
}
#endif
