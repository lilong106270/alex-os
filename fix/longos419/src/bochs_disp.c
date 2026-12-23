/* bochs_disp.c - s139 bochs-display MMIO DISPI, polled.
   Secondary display (class 0380) beside std VGA: save the
   firmware mode, modeset 800x600x32 with LFB through the
   BAR2 MMIO DISPI registers, verify first/last pixel
   write+readback through BAR0, then restore the saved
   mode exactly. No device is silent; a present device
   that fails the roundtrip is loud, never fatal.
   Clean implementation from the DISPI register layout. */
#include "bochs_disp.h"
#ifndef BDISP_HOST_TEST
#include "pci.h"
#include "serial.h"

static volatile u8 *bdisp_mmio;

static u16 bdisp_read(u32 reg){
    return *(volatile u16 *)(bdisp_mmio + bdisp_reg_off(reg));
}
static void bdisp_write(u32 reg, u16 v){
    *(volatile u16 *)(bdisp_mmio + bdisp_reg_off(reg)) = v;
}

bool bochs_disp_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !bdisp_id_match(dv->vendor, dv->device,
                                  dv->class_code, dv->subclass))
            continue;
        if(dv->bar_is_io[0] || !dv->bars[0] ||
           dv->bar_is_io[2] || !dv->bars[2])
            continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        bdisp_mmio = (volatile u8 *)(uptr)(dv->bars[2] & ~0xFull);
        u16 id = bdisp_read(BDISP_REG_ID);
        serial_text("[BOCHS-DISP] claim id=");
        serial_hex32(id);
        serial_text(" bar0=");
        serial_hex64(dv->bars[0]);
        serial_text(" bar2=");
        serial_hex64(dv->bars[2]);
        serial_text("\r\n");
        if(!bdisp_dispi_id_ok(id)){
            serial_text("[BOCHS-DISP] FAIL dispi id\r\n");
            return false;
        }
        u16 sx = bdisp_read(BDISP_REG_XRES);
        u16 sy = bdisp_read(BDISP_REG_YRES);
        u16 sbpp = bdisp_read(BDISP_REG_BPP);
        u16 svw = bdisp_read(BDISP_REG_VIRT_WIDTH);
        u16 svh = bdisp_read(BDISP_REG_VIRT_HEIGHT);
        u16 sxo = bdisp_read(BDISP_REG_X_OFFSET);
        u16 syo = bdisp_read(BDISP_REG_Y_OFFSET);
        u16 sen = bdisp_read(BDISP_REG_ENABLE);
        volatile u32 *lfb =
            (volatile u32 *)(uptr)(dv->bars[0] & ~0xFull);
        bdisp_write(BDISP_REG_ENABLE, 0);
        bdisp_write(BDISP_REG_XRES, 800);
        bdisp_write(BDISP_REG_YRES, 600);
        bdisp_write(BDISP_REG_BPP, 32);
        bdisp_write(BDISP_REG_VIRT_WIDTH, 800);
        bdisp_write(BDISP_REG_VIRT_HEIGHT, 600);
        bdisp_write(BDISP_REG_X_OFFSET, 0);
        bdisp_write(BDISP_REG_Y_OFFSET, 0);
        bdisp_write(BDISP_REG_ENABLE,
                    BDISP_ENABLE_ON | BDISP_ENABLE_LFB |
                    BDISP_ENABLE_NOCLEAR);
        bool mode_ok = bdisp_read(BDISP_REG_XRES) == 800 &&
                       bdisp_read(BDISP_REG_YRES) == 600 &&
                       bdisp_read(BDISP_REG_BPP) == 32;
        u32 first_off = bdisp_lfb_off32(800, 0, 0) / 4;
        u32 last_off = bdisp_lfb_off32(800, 799, 599) / 4;
        lfb[first_off] = 0xB139139u;
        lfb[last_off] = 0x139B139u;
        __asm__ volatile("mfence" ::: "memory");
        bool pix_ok = lfb[first_off] == 0xB139139u &&
                      lfb[last_off] == 0x139B139u;
        bdisp_write(BDISP_REG_ENABLE, 0);
        bdisp_write(BDISP_REG_XRES, sx);
        bdisp_write(BDISP_REG_YRES, sy);
        bdisp_write(BDISP_REG_BPP, sbpp);
        bdisp_write(BDISP_REG_VIRT_WIDTH, svw);
        bdisp_write(BDISP_REG_VIRT_HEIGHT, svh);
        bdisp_write(BDISP_REG_X_OFFSET, sxo);
        bdisp_write(BDISP_REG_Y_OFFSET, syo);
        bdisp_write(BDISP_REG_ENABLE, sen);
        bool restored = bdisp_read(BDISP_REG_XRES) == sx &&
                        bdisp_read(BDISP_REG_YRES) == sy &&
                        bdisp_read(BDISP_REG_BPP) == sbpp;
        if(mode_ok && pix_ok && restored){
            serial_text("[BOCHS-DISP] PASS id=");
            serial_hex32(id);
            serial_text(" saved_x="); serial_hex32(sx);
            serial_text(" saved_y="); serial_hex32(sy);
            serial_text(" saved_bpp="); serial_hex32(sbpp);
            serial_text(" (unverified on real hw)\r\n");
            return true;
        }
        serial_text("[BOCHS-DISP] FAIL mode=");
        serial_hex32(mode_ok ? 1 : 0);
        serial_text(" pix="); serial_hex32(pix_ok ? 1 : 0);
        serial_text(" restored="); serial_hex32(restored ? 1 : 0);
        serial_text("\r\n");
        return false;
    }
    return false;
}
#endif
