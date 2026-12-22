/* vmsvga.c - s132 VMware SVGA II probe + modeset roundtrip.
   Save the current mode, set 800x600x32, verify first/last
   pixel write+readback through BAR1, then restore the saved
   mode exactly so any firmware display path is undisturbed.
   No device is silent; a present device that fails the
   roundtrip is loud, never fatal. */
#include "vmsvga.h"
#ifndef VMSVGA_HOST_TEST
#include "pci.h"
#include "serial.h"

static u16 sv_io;
static void outl(u16 p, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static u32 inl(u16 p){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static u32 sv_rd(u32 reg){
    outl(sv_io, reg);
    return inl((u16)(sv_io + 1));
}
static void sv_wr(u32 reg, u32 v){
    outl(sv_io, reg);
    outl((u16)(sv_io + 1), v);
}

bool vmsvga_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vmsvga_id_match(dv->vendor, dv->device))
            continue;
        if(!dv->bar_is_io[0] || dv->bar_is_io[1] || !dv->bars[1])
            continue;
        sv_io = (u16)(dv->bars[0] & ~3ull);
        if(!sv_io) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        /* ID negotiation: highest supported wins. */
        u32 id = 0;
        static const u32 want[3] = {VMSVGA_ID_2, VMSVGA_ID_1,
                                    VMSVGA_ID_0};
        for(u32 k = 0; k < 3; k++){
            sv_wr(VMSVGA_REG_ID, want[k]);
            id = sv_rd(VMSVGA_REG_ID);
            if(id == want[k]) break;
        }
        serial_text("[VMSVGA] claim io=");
        serial_hex32(sv_io);
        serial_text(" id=");
        serial_hex32(id);
        serial_text(" caps=");
        serial_hex32(sv_rd(VMSVGA_REG_CAPABILITIES));
        serial_text("\r\n");
        if(!vmsvga_id_ok(id)){
            serial_text("[VMSVGA] FAIL id\r\n");
            return false;
        }
        u32 max_w = sv_rd(VMSVGA_REG_MAX_WIDTH);
        u32 max_h = sv_rd(VMSVGA_REG_MAX_HEIGHT);
        if(!vmsvga_mode_fits(800, 600, max_w, max_h)){
            serial_text("[VMSVGA] FAIL max mode\r\n");
            return false;
        }
        u32 sw = sv_rd(VMSVGA_REG_WIDTH);
        u32 sh = sv_rd(VMSVGA_REG_HEIGHT);
        u32 sbpp = sv_rd(VMSVGA_REG_BPP);
        u32 sen = sv_rd(VMSVGA_REG_ENABLE);
        /* Modeset 800x600x32. */
        sv_wr(VMSVGA_REG_ENABLE, 0);
        sv_wr(VMSVGA_REG_WIDTH, 800);
        sv_wr(VMSVGA_REG_HEIGHT, 600);
        sv_wr(VMSVGA_REG_BPP, 32);
        sv_wr(VMSVGA_REG_ENABLE, 1);
        bool mode_ok = sv_rd(VMSVGA_REG_WIDTH) == 800 &&
                       sv_rd(VMSVGA_REG_HEIGHT) == 600 &&
                       sv_rd(VMSVGA_REG_BPP) == 32 &&
                       sv_rd(VMSVGA_REG_ENABLE) == 1;
        u32 bpl = sv_rd(VMSVGA_REG_BYTES_PER_LINE);
        u32 fbo = sv_rd(VMSVGA_REG_FB_OFFSET);
        volatile u32 *fb =
            (volatile u32 *)(uptr)(dv->bars[1] & ~0xfull);
        u32 first = vmsvga_pixel_off(fbo, bpl, 0, 0) / 4;
        u32 last = vmsvga_pixel_off(fbo, bpl, 799, 599) / 4;
        fb[first] = 0xA132132u;
        fb[last] = 0x132A132u;
        __asm__ volatile("mfence" ::: "memory");
        bool pix_ok = fb[first] == 0xA132132u &&
                      fb[last] == 0x132A132u;
        serial_text("[VMSVGA] mode bpl=");
        serial_hex32(bpl);
        serial_text(" fb_offset=");
        serial_hex32(fbo);
        serial_text(" vram=");
        serial_hex32(sv_rd(VMSVGA_REG_VRAM_SIZE));
        serial_text("\r\n");
        /* Restore the saved mode exactly. */
        sv_wr(VMSVGA_REG_ENABLE, 0);
        sv_wr(VMSVGA_REG_WIDTH, sw);
        sv_wr(VMSVGA_REG_HEIGHT, sh);
        sv_wr(VMSVGA_REG_BPP, sbpp);
        sv_wr(VMSVGA_REG_ENABLE, sen);
        bool restored = sv_rd(VMSVGA_REG_WIDTH) == sw &&
                        sv_rd(VMSVGA_REG_HEIGHT) == sh &&
                        sv_rd(VMSVGA_REG_BPP) == sbpp &&
                        sv_rd(VMSVGA_REG_ENABLE) == sen;
        if(!mode_ok || !pix_ok || !restored){
            serial_text("[VMSVGA] FAIL roundtrip mode=");
            serial_hex32(mode_ok ? 1 : 0);
            serial_text(" pix=");
            serial_hex32(pix_ok ? 1 : 0);
            serial_text(" restored=");
            serial_hex32(restored ? 1 : 0);
            serial_text("\r\n");
            return false;
        }
        serial_text("[VMSVGA] PASS modeset 800x600x32"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
