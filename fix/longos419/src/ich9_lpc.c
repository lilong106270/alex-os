/* ich9_lpc.c - s162 LPC/ISA bridge claim, PCI config
   scan. Silent when absent; present is loud,
   never fatal. */
#include "ich9_lpc.h"
#ifndef LONGOS_ICH9_LPC_HOST_TEST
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

bool ich9_lpc_init(void){
    for(u32 bus = 0; bus < 8; bus++)
        for(u32 dev = 0; dev < 32; dev++)
            for(u32 fn = 0; fn < 8; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                if(!ich9_lpc_id_match((u16)id,
                                    (u16)(id >> 16)))
                    continue;
                u32 cls = pcfg((u8)bus, (u8)dev, (u8)fn, 8);
                if(!ich9_lpc_class_ok((u8)(cls >> 24),
                                    (u8)(cls >> 16)))
                    continue;
                serial_text("[LPC-ISA] id=");
                serial_hex32(id & 0xFFFF);
                serial_text(":");
                serial_hex32(id >> 16);
                serial_text(" class=");
                serial_hex32(cls >> 16);
                serial_text(" rev=");
                serial_hex32(cls & 0xFF);
                serial_text(" PASS (unverified on real hw)\r\n");
                return true;
            }
    return false;   /* absent: silent */
}
#endif
