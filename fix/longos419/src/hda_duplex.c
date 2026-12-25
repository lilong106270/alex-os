/* hda_duplex.c - s160 HDA codec duplex claim,
   polled verbs over the Immediate Command
   interface (same layout as hda.c/hda_micro.c).
   Silent when no HDA controller, no codec, no
   ADC, or no line-in pin (hda-micro/hda-output);
   present duplex face is loud. */
#include "hda_duplex.h"
#ifndef HDA_DUPLEX_HOST_TEST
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
static void pcfgw(u8 bus, u8 dev, u8 fn, u8 off, u32 v){
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) |
         ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    outl(0xCFC, v);
}

static volatile u8 *mmio;
#define R32(off) (*(volatile u32 *)(mmio + (off)))
#define W32(off, v) (*(volatile u32 *)(mmio + (off)) = (u32)(v))
#define R16(off) (*(volatile u16 *)(mmio + (off)))
#define R8(off) (*(volatile u8 *)(mmio + (off)))
#define W8(off, v) (*(volatile u8 *)(mmio + (off)) = (u8)(v))

static u32 verb_imm(u32 v){
    W32(0x60, v);                    /* ICOI */
    W8(0x68, (u8)(R8(0x68) | 0x01)); /* ICB: go */
    u32 guard = 1000000;
    while((R8(0x68) & 0x01) && guard--){ }
    if(!guard || !(R8(0x68) & 0x02)) return 0xFFFFFFFFu;
    u32 resp = R32(0x64);            /* ICII */
    W8(0x68, 0x02);                  /* clear IRV */
    return resp;
}
static u32 get_parm(u8 node, u8 parm){
    return verb_imm(((u32)node << 20) |
                    ((u32)0xF00u << 8) | parm);
}

bool hda_duplex_init(void){
    u32 bar = 0; u8 fb = 0, fd = 0, ff = 0; bool found = false;
    for(u32 bus = 0; bus < 8 && !found; bus++)
        for(u32 dev = 0; dev < 32 && !found; dev++)
            for(u32 fn = 0; fn < 8 && !found; fn++){
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                u32 cls = pcfg((u8)bus, (u8)dev, (u8)fn, 8);
                if(hda_duplex_class_ok((u8)(cls >> 24),
                                      (u8)(cls >> 16))){
                    bar = pcfg((u8)bus, (u8)dev, (u8)fn, 0x10) &
                          0xFFFFFFF0u;
                    fb = (u8)bus; fd = (u8)dev; ff = (u8)fn;
                    found = true;
                }
            }
    if(!found || !bar) return false;   /* absent: silent */
    pcfgw(fb, fd, ff, 4, pcfg(fb, fd, ff, 4) | 0x6);
    mmio = (volatile u8 *)(uptr)bar;
    W32(0x08, R32(0x08) | 1);          /* GCTL.CRST out of reset */
    u32 guard = 1000000;
    while(!(R32(0x08) & 1) && guard--){ }
    if(!guard) return false;
    { volatile u32 i; for(i = 0; i < 2000000; i++){ } }
    if(!(R16(0x0E) & 1)) return false; /* no codec: silent */
    u32 codec_id = get_parm(0, 0x00);
    u32 sub = get_parm(0, 0x04);
    u8 first = (u8)(sub >> 16), count = (u8)(sub & 0xFF);
    u8 afg = 0;
    for(u8 n = first; n < first + count; n++)
        if((get_parm(n, 0x05) & 0xFF) == 1){ afg = n; break; }
    if(!afg) return false;
    sub = get_parm(afg, 0x04);
    first = (u8)(sub >> 16); count = (u8)(sub & 0xFF);
    u32 adc = 0, linein = 0, micin = 0;
    for(u8 n = first; n < first + count; n++){
        u32 wcaps = get_parm(n, 0x09);
        if(hda_duplex_is_adc(wcaps)) adc++;
        if(hda_duplex_widget_type(wcaps) ==
               HDA_DUPLEX_WTYPE_PIN){
            u32 cfg = verb_imm(((u32)n << 20) |
                               (0xF1Cu << 8));
            if(hda_duplex_is_line_in(wcaps, cfg))
                linein++;
            if(hda_duplex_is_mic_in(wcaps, cfg))
                micin++;
        }
    }
    if(!hda_duplex_face_ok(adc, linein))
        return false;   /* micro/output codec: silent */
    serial_text("[HDA-DUPLEX] codec=");
    serial_hex32(codec_id);
    serial_text(" adc=");
    serial_hex32(adc);
    serial_text(" linein=");
    serial_hex32(linein);
    serial_text(" micin=");
    serial_hex32(micin);
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
