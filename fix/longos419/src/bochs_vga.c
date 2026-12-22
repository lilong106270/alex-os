/* bochs_vga.c - s128 Bochs VGA DISPI driver, polled.
   Probe + modeset roundtrip at init: save the firmware mode,
   set 800x600x32 with LFB, verify first/last pixel write+readback
   through BAR0, then restore the saved mode exactly so the GOP
   desktop path is undisturbed. No device is silent; a present
   device that fails the roundtrip is loud, never fatal.
   Clean implementation from the Bochs DISPI register layout. */
#include "bochs_vga.h"
#ifndef BOCHS_HOST_TEST
#include "pci.h"
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

static u16 dispi_read(u16 reg){
    outw(BOCHS_DISPI_INDEX_PORT, reg);
    return inw(BOCHS_DISPI_DATA_PORT);
}
static void dispi_write(u16 reg, u16 v){
    outw(BOCHS_DISPI_INDEX_PORT, reg);
    outw(BOCHS_DISPI_DATA_PORT, v);
}

bool bochs_vga_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !bochs_id_match(dv->vendor, dv->device)) continue;
        if(dv->bar_is_io[0] || !dv->bars[0]) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x7));
        u16 id = dispi_read(BOCHS_REG_ID);
        if(!bochs_dispi_id_ok(id)){
            serial_text("[BOCHS-VGA] FAIL dispi id=");
            serial_hex32(id); serial_text("\r\n");
            return false;
        }
        u16 sx = dispi_read(BOCHS_REG_XRES);
        u16 sy = dispi_read(BOCHS_REG_YRES);
        u16 sbpp = dispi_read(BOCHS_REG_BPP);
        u16 svw = dispi_read(BOCHS_REG_VIRT_WIDTH);
        u16 svh = dispi_read(BOCHS_REG_VIRT_HEIGHT);
        u16 sxo = dispi_read(BOCHS_REG_X_OFFSET);
        u16 syo = dispi_read(BOCHS_REG_Y_OFFSET);
        u16 sen = dispi_read(BOCHS_REG_ENABLE);
        volatile u32 *lfb = (volatile u32 *)(uptr)dv->bars[0];
        /* Modeset 800x600x32. */
        dispi_write(BOCHS_REG_ENABLE, 0);
        dispi_write(BOCHS_REG_XRES, 800);
        dispi_write(BOCHS_REG_YRES, 600);
        dispi_write(BOCHS_REG_BPP, 32);
        dispi_write(BOCHS_REG_VIRT_WIDTH, 800);
        dispi_write(BOCHS_REG_VIRT_HEIGHT, 600);
        dispi_write(BOCHS_REG_X_OFFSET, 0);
        dispi_write(BOCHS_REG_Y_OFFSET, 0);
        dispi_write(BOCHS_REG_ENABLE,
                    BOCHS_ENABLE_ON | BOCHS_ENABLE_LFB | BOCHS_ENABLE_NOCLEAR);
        bool mode_ok = dispi_read(BOCHS_REG_XRES) == 800 &&
                       dispi_read(BOCHS_REG_YRES) == 600 &&
                       dispi_read(BOCHS_REG_BPP) == 32;
        u32 first_off = bochs_lfb_off32(800, 0, 0) / 4;
        u32 last_off = bochs_lfb_off32(800, 799, 599) / 4;
        lfb[first_off] = 0xA128128u;
        lfb[last_off] = 0x128A128u;
        __asm__ volatile("mfence" ::: "memory");
        bool pix_ok = lfb[first_off] == 0xA128128u &&
                      lfb[last_off] == 0x128A128u;
        /* Restore the firmware mode exactly. */
        dispi_write(BOCHS_REG_ENABLE, 0);
        dispi_write(BOCHS_REG_XRES, sx);
        dispi_write(BOCHS_REG_YRES, sy);
        dispi_write(BOCHS_REG_BPP, sbpp);
        dispi_write(BOCHS_REG_VIRT_WIDTH, svw);
        dispi_write(BOCHS_REG_VIRT_HEIGHT, svh);
        dispi_write(BOCHS_REG_X_OFFSET, sxo);
        dispi_write(BOCHS_REG_Y_OFFSET, syo);
        dispi_write(BOCHS_REG_ENABLE, sen);
        bool restored = dispi_read(BOCHS_REG_XRES) == sx &&
                        dispi_read(BOCHS_REG_YRES) == sy &&
                        dispi_read(BOCHS_REG_BPP) == sbpp;
        if(mode_ok && pix_ok && restored){
            serial_text("[BOCHS-VGA] PASS id=");
            serial_hex32(id);
            serial_text(" saved_x="); serial_hex32(sx);
            serial_text(" saved_y="); serial_hex32(sy);
            serial_text(" saved_bpp="); serial_hex32(sbpp);
            serial_text(" (unverified on real hw)\r\n");
            return true;
        }
        serial_text("[BOCHS-VGA] FAIL mode=");
        serial_hex32(mode_ok ? 1 : 0);
        serial_text(" pix="); serial_hex32(pix_ok ? 1 : 0);
        serial_text(" restored="); serial_hex32(restored ? 1 : 0);
        serial_text("\r\n");
        return false;
    }
    return false;
}
#endif
