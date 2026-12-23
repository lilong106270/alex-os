/* cirrus.c - s135 Cirrus CL-GD5446 VGA claim. Framebuffer
   dword probe (saved/restored) plus SR6 extended-register
   unlock. No device is silent; a present device is loud,
   never fatal. */
#include "cirrus.h"
#ifndef CIRRUS_HOST_TEST
#include "pci.h"
#include "serial.h"

static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static u8 sr_read(u8 idx){
    outb(CIRRUS_SR_INDEX, idx);
    return inb(CIRRUS_SR_DATA);
}
static void sr_write(u8 idx, u8 v){
    outb(CIRRUS_SR_INDEX, idx);
    outb(CIRRUS_SR_DATA, v);
}

bool cirrus_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !cirrus_id_match(dv->vendor, dv->device))
            continue;
        uptr fb = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            if(b == 0) fb = (uptr)(dv->bars[b] & ~0xFull);
        }
        serial_text("[CIRRUS] claim fb=");
        serial_hex64(fb);
        serial_text("\r\n");
        if(!fb){
            serial_text("[CIRRUS] FAIL bars\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x2));
        volatile u32 *cell =
            (volatile u32 *)(fb + CIRRUS_FB_PROBE_OFF);
        u32 saved = *cell;
        *cell = CIRRUS_FB_PROBE_VAL;
        __asm__ volatile("mfence" ::: "memory");
        u32 got = *cell;
        *cell = saved;
        u8 sr6_before = sr_read(CIRRUS_SR_UNLOCK_REG);
        sr_write(CIRRUS_SR_UNLOCK_REG, CIRRUS_SR_UNLOCK_VAL);
        u8 sr6_after = sr_read(CIRRUS_SR_UNLOCK_REG);
        serial_text("[CIRRUS] fb got=");
        serial_hex32(got);
        serial_text(" sr6=");
        serial_hex32(sr6_before);
        serial_text("->");
        serial_hex32(sr6_after);
        serial_text("\r\n");
        if(got != CIRRUS_FB_PROBE_VAL ||
           !cirrus_unlocked(sr6_after)){
            serial_text("[CIRRUS] FAIL probe\r\n");
            return false;
        }
        serial_text("[CIRRUS] PASS fb+sr6 unlock"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
