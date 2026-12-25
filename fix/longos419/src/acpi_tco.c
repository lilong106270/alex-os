/* acpi_tco.c - s169 ACPI TCO watchdog claim. */
#include "acpi_tco.h"
#ifndef LONGOS_ACPI_TCO_HOST_TEST
#include "serial.h"
static inline void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off){
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) |
         ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}
bool acpi_tco_init(void){
    for(u32 bus = 0; bus < 8; bus++)
        for(u32 dev = 0; dev < 32; dev++)
            for(u32 fn = 0; fn < 8; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                if(!acpi_tco_id_match((u16)id, (u16)(id >> 16))) continue;
                u32 pmba = pcfg((u8)bus, (u8)dev, (u8)fn, 0x40);
                if(!acpi_tco_enabled(pmba)) return false;
                u16 base = acpi_tco_base(pmba);
                u16 rld = inw((u16)(base + 0x60));
                u16 sts = inw((u16)(base + 0x64));
                u16 cnt = inw((u16)(base + 0x68));
                u8 tmr = inb((u16)(base + 0x72));
                serial_text("[ACPI-TCO] pmba="); serial_hex32(pmba);
                serial_text(" rld="); serial_hex32(rld);
                serial_text(" sts="); serial_hex32(sts);
                serial_text(" cnt="); serial_hex32(cnt);
                serial_text(" tmr="); serial_hex32(tmr);
                serial_text(acpi_tco_face_ok(pmba, rld, sts, cnt, tmr) ?
                    " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
                return acpi_tco_face_ok(pmba, rld, sts, cnt, tmr);
            }
    return false;
}
#endif
