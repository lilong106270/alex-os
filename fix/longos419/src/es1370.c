/* es1370.c - s131 Ensoniq AudioPCI ES1370 DAC2 playback, polled.
   Selftest at init: program a 4096-frame stereo/16-bit buffer
   at 44100 Hz, enable DAC2, and watch the sample count move
   (or the DAC2 status bit land). No device is silent; a
   present device is loud, never fatal. Playback is stopped
   again before returning. */
#include "es1370.h"
#ifndef ES1370_HOST_TEST
#include "pci.h"
#include "serial.h"

static u8 es_buf[16384] __attribute__((aligned(4096)));

static void outl(u16 p, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static u32 inl(u16 p){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool es1370_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !es1370_id_match(dv->vendor, dv->device))
            continue;
        if(!dv->bar_is_io[0]) continue;
        u16 io = (u16)(dv->bars[0] & ~3ull);
        if(io == 0) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        serial_text("[ES1370] claim io=");
        serial_hex32(io);
        serial_text(" status="); serial_hex32(inl(io + ES1370_REG_STATUS));
        serial_text("\r\n");
        /* Tone-ish pattern, explicit fill (.bss is not zeroed). */
        for(u32 k = 0; k < sizeof(es_buf); k += 4){
            u16 s = (u16)(((k / 4) & 63) < 32 ? 6000 : -6000);
            es_buf[k] = (u8)s; es_buf[k + 1] = (u8)(s >> 8);
            es_buf[k + 2] = (u8)s; es_buf[k + 3] = (u8)(s >> 8);
        }
        outl(io + ES1370_REG_CONTROL, 0);
        outl(io + ES1370_REG_SERIAL, ES1370_SCTRL_P2_16BIT_STEREO);
        outl(io + ES1370_REG_MEMPAGE, 0x0c);
        outl(io + ES1370_REG_DAC2_FRAMEADR, (u32)(uptr)es_buf);
        outl(io + ES1370_REG_DAC2_FRAMECNT,
             es1370_framecnt(sizeof(es_buf)));
        u32 frames = sizeof(es_buf) / 4;    /* stereo 16-bit */
        outl(io + ES1370_REG_DAC2_SCOUNT, frames - 1);
        u32 before = inl(io + ES1370_REG_DAC2_SCOUNT);
        outl(io + ES1370_REG_CONTROL, es1370_control(44100));
        u32 scount = before, status = 0;
        bool moved = false;
        for(u32 t = 0; t < 60000000u; t++){
            status = inl(io + ES1370_REG_STATUS);
            scount = inl(io + ES1370_REG_DAC2_SCOUNT);
            if((status & ES1370_STAT_DAC2) || scount != before){
                moved = true; break;
            }
            __asm__ volatile("pause");
        }
        outl(io + ES1370_REG_CONTROL, 0);
        serial_text("[ES1370] dac2 before=");
        serial_hex32(before);
        serial_text(" scount="); serial_hex32(scount);
        serial_text(" status="); serial_hex32(status);
        serial_text("\r\n");
        if(!moved){
            serial_text("[ES1370] FAIL dac2 no progress\r\n");
            return false;
        }
        serial_text("[ES1370] PASS dac2 playback progress"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
