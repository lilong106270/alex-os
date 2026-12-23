/* mioe3680.c - s143 Advantech dual SJA1000 CAN card,
   polled claim. Locates an SJA1000 window in the IO
   BARs (MOD reset bit + CDR PeliCAN + ACR/AMR
   roundtrip as proof, BAR/offset/stride printed),
   left in reset mode; no frames sent. Silent when
   absent; present but failing is loud with dumps. */
#include "mioe3680.h"
#ifndef MIOE3680_HOST_TEST
#include "pci.h"
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static u8 sja_read(u16 base, u32 stride, u32 reg){
    return inb((u16)(base + sja_reg_off(reg, stride)));
}
static void sja_write(u16 base, u32 stride, u32 reg, u8 v){
    outb((u16)(base + sja_reg_off(reg, stride)), v);
}
static bool sja_probe(u16 base, u32 stride, u8 *mod_out){
    u8 mod = sja_read(base, stride, SJA_REG_MOD);
    *mod_out = mod;
    if(!sja_mod_reset(mod)) return false;
    sja_write(base, stride, SJA_REG_CDR,
              (u8)(SJA_CDR_CAN_MODE));
    sja_write(base, stride, SJA_REG_ACR0, 0xA5u);
    sja_write(base, stride, SJA_REG_AMR0, 0x5Au);
    return sja_read(base, stride, SJA_REG_ACR0) == 0xA5u &&
           sja_read(base, stride, SJA_REG_AMR0) == 0x5Au;
}

bool mioe3680_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !mioe3680_id_match(dv->vendor, dv->device))
            continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0001u));   /* IO space on */
        static const u32 strides[3] = {1u, 2u, 4u};
        for(u32 bar = 0; bar < 6; bar++){
            if(!dv->bar_is_io[bar] || !dv->bars[bar]) continue;
            for(u32 wi = 0; wi < 4; wi++){
                u32 off = mioe3680_window_off(wi);
                for(u32 si = 0; si < 3; si++){
                    u16 base = (u16)(dv->bars[bar] + off);
                    u8 mod = 0;
                    if(!sja_probe(base, strides[si], &mod))
                        continue;
                    bool ok =
                        (sja_read(base, strides[si],
                                  SJA_REG_CDR) &
                         SJA_CDR_CAN_MODE) != 0 &&
                        sja_mod_reset(sja_read(base, strides[si],
                                               SJA_REG_MOD));
                    serial_text("[MIOE3680] bar=");
                    serial_hex32(bar);
                    serial_text(" off=");
                    serial_hex32(off);
                    serial_text(" stride=");
                    serial_hex32(strides[si]);
                    serial_text(" mod=");
                    serial_hex32(mod);
                    serial_text(" cdr=");
                    serial_hex32(sja_read(base, strides[si],
                                          SJA_REG_CDR));
                    serial_text(ok ?
                        " PASS (unverified on real hw)\r\n" :
                        " FAIL\r\n");
                    return ok;
                }
            }
        }
        serial_text("[MIOE3680] FAIL no SJA1000 window\r\n");
        for(u32 bar = 0; bar < 6; bar++){
            if(!dv->bar_is_io[bar] || !dv->bars[bar]) continue;
            for(u32 row = 0; row < 4; row++){
                serial_text("[MIOE3680] dump bar=");
                serial_hex32(bar);
                serial_text("+");
                serial_hex32(row * 0x100u);
                serial_text(":");
                for(u32 k = 0; k < 32; k++){
                    serial_text(" ");
                    serial_hex32(inb((u16)(dv->bars[bar] +
                                           row * 0x100u + k)));
                }
                serial_text("\r\n");
            }
        }
        return false;
    }
    return false;   /* absent: silent */
}
#endif
