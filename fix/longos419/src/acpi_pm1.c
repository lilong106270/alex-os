/* acpi_pm1.c - s166 ACPI PM1 claim.
   Silent when no PMBA; present but reserved
   bits set / floating reads are loud. */
#include "acpi_pm1.h"
#ifndef LONGOS_ACPI_PM1_HOST_TEST
#include "serial.h"

static inline void outl(u16 p, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static inline u32 inl(u16 p){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline u16 inw(u16 p){
    u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off){
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) |
         ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}

bool acpi_pm1_init(void){
    for(u32 bus = 0; bus < 8; bus++)
        for(u32 dev = 0; dev < 32; dev++)
            for(u32 fn = 0; fn < 8; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                if(!acpi_pm1_id_match((u16)id,
                                      (u16)(id >> 16)))
                    continue;
                u32 pmba = pcfg((u8)bus, (u8)dev, (u8)fn, 0x40);
                if(!acpi_pm1_enabled(pmba))
                    return false;   /* absent: silent */
                u16 base = acpi_pm1_base(pmba);
                u16 sts = inw(base);
                u16 en = inw((u16)(base + 2));
                u16 cnt = inw((u16)(base + 4));
                serial_text("[ACPI-PM1] pmba=");
                serial_hex32(pmba);
                serial_text(" sts=");
                serial_hex32(sts);
                serial_text(" en=");
                serial_hex32(en);
                serial_text(" cnt=");
                serial_hex32(cnt);
                serial_text(acpi_pm1_face_ok(pmba, sts, en, cnt) ?
                    " PASS (unverified on real hw)\r\n" :
                    " FAIL\r\n");
                return acpi_pm1_face_ok(pmba, sts, en, cnt);
            }
    return false;   /* absent: silent */
}
#endif
