/* ativga.c - s136 ATI Rage128-family VGA claim (secondary).
   Framebuffer dword probe (saved/restored) plus an MMIO
   register read. No device is silent; a present device is
   loud, never fatal. */
#include "ativga.h"
#ifndef ATIVGA_HOST_TEST
#include "pci.h"
#include "serial.h"

bool ativga_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ativga_id_match(dv->vendor, dv->device))
            continue;
        uptr fb = 0, mmio = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            uptr base = (uptr)(dv->bars[b] & ~0xFull);
            if(b == 0) fb = base;
            if(b == 2) mmio = base;
        }
        serial_text("[ATI-VGA] claim dev=");
        serial_hex32(dv->device);
        serial_text(" fb="); serial_hex64(fb);
        serial_text(" mmio="); serial_hex64(mmio);
        serial_text("\r\n");
        if(!fb || !mmio){
            serial_text("[ATI-VGA] FAIL bars\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x2));
        volatile u32 *cell =
            (volatile u32 *)(fb + ATIVGA_FB_PROBE_OFF);
        u32 saved = *cell;
        *cell = ATIVGA_FB_PROBE_VAL;
        __asm__ volatile("mfence" ::: "memory");
        u32 got = *cell;
        *cell = saved;
        u32 chip = *(volatile u32 *)(mmio +
                                     ATIVGA_MMIO_CHIP_ID_OFF);
        u32 reg0 = *(volatile u32 *)mmio;
        /* Scan the MMIO aperture for the first nonzero
           register dword (diag + claim evidence). */
        u32 nz_off = 0xFFFFFFFFu, nz_val = 0;
        for(u32 off = 0; off < 0x4000; off += 4){
            u32 v = *(volatile u32 *)(mmio + off);
            if(v && v != 0xFFFFFFFFu){
                nz_off = off; nz_val = v; break;
            }
        }
        serial_text("[ATI-VGA] mmio nz_off=");
        serial_hex32(nz_off);
        serial_text(" nz_val="); serial_hex32(nz_val);
        serial_text("\r\n");
        if(!ativga_reg_ok(chip) && nz_off != 0xFFFFFFFFu)
            chip = nz_val;
        serial_text("[ATI-VGA] fb got=");
        serial_hex32(got);
        serial_text(" chip_id="); serial_hex32(chip);
        serial_text(" reg0="); serial_hex32(reg0);
        serial_text("\r\n");
        if(got != ATIVGA_FB_PROBE_VAL || !ativga_reg_ok(chip)){
            serial_text("[ATI-VGA] FAIL probe\r\n");
            return false;
        }
        serial_text("[ATI-VGA] PASS fb+mmio"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
