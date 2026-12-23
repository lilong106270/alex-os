/* qxl.c - s134 Red Hat QXL paravirtual GPU, ROM/RAM/modes
   claim. The native command ring is not driven this step.
   No device is silent; a present device is loud, never fatal. */
#include "qxl.h"
#ifndef QXL_HOST_TEST
#include "pci.h"
#include "serial.h"

static u32 qx_magic;
static bool qx_ready;

static u32 qx_rd32(uptr base, u32 off){
    return *(volatile u32 *)(base + off);
}

bool qxl_init(void){
    if(qx_magic == 0x13400002u) return qx_ready;
    qx_magic = 0x13400002u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !qxl_id_match(dv->vendor, dv->device))
            continue;
        uptr ram = 0, rom = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            if(b == 0) ram = (uptr)(dv->bars[b] & ~0xFull);
            if(b == 2) rom = (uptr)(dv->bars[b] & ~0xFull);
        }
        serial_text("[QXL] claim ram=");
        serial_hex64(ram);
        serial_text(" rom=");
        serial_hex64(rom);
        serial_text("\r\n");
        if(!ram || !rom){
            serial_text("[QXL] FAIL bars\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x2));
        u32 rom_magic = qx_rd32(rom, QXL_ROM_OFF_MAGIC);
        u32 rom_id = qx_rd32(rom, QXL_ROM_OFF_ID);
        u32 ram_hdr = qx_rd32(rom, QXL_ROM_OFF_RAM_HDR);
        u32 modes_off = qx_rd32(rom, QXL_ROM_OFF_MODES);
        serial_text("[QXL] rom magic=");
        serial_hex32(rom_magic);
        serial_text(" id=");
        serial_hex32(rom_id);
        serial_text(" ram_hdr=");
        serial_hex32(ram_hdr);
        serial_text(" modes_off=");
        serial_hex32(modes_off);
        serial_text("\r\n");
        if(rom_magic != QXL_ROM_MAGIC){
            serial_text("[QXL] FAIL rom magic\r\n");
            return false;
        }
        u32 ram_magic = qx_rd32(ram, ram_hdr);
        u32 num_modes = qx_rd32(rom, modes_off);
        u32 m0 = modes_off + 4;
        u32 x = qx_rd32(rom, m0 + 4);
        u32 y = qx_rd32(rom, m0 + 8);
        u32 bits = qx_rd32(rom, m0 + 12);
        serial_text("[QXL] ram magic=");
        serial_hex32(ram_magic);
        serial_text(" modes=");
        serial_hex32(num_modes);
        serial_text(" mode0=");
        serial_hex32(x);
        serial_text("x");
        serial_hex32(y);
        serial_text("x");
        serial_hex32(bits);
        serial_text("\r\n");
        if(ram_magic != QXL_RAM_MAGIC || num_modes == 0 ||
           num_modes > 256 || !qxl_mode_ok(x, y, bits)){
            serial_text("[QXL] FAIL ram/modes\r\n");
            return false;
        }
        qx_ready = true;
        serial_text("[QXL] PASS (native ring not driven, "
                    "unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
