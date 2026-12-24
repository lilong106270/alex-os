/* ipoctal232.c - s154 IP-Octal 232 UART claim, polled.
   Scans the carrier LAS windows (BAR2..BAR5, as
   s150) for 16C550 scratch-register round-trips at
   byte stride 1 or 2, diag-prints every hit, then
   PASSes on the first proven channel. Silent when
   no carrier; carrier without a proven channel is
   loud, never fatal. Real GE card unverified. */
#include "ipoctal232.h"
#ifndef IPOCTAL232_HOST_TEST
#include "pci.h"
#include "serial.h"

static bool uart_probe(volatile u8 *base, u32 stride, u8 *lsr_out){
    volatile u8 *scr = base + IPOCTAL232_REG_SCRATCH * stride;
    *scr = 0xA5u;
    u8 a = *scr;
    *scr = 0x5Au;
    u8 b = *scr;
    *lsr_out = base[IPOCTAL232_REG_LSR * stride];
    return ipoctal232_scratch_ok(a, b);
}

bool ipoctal232_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ipoctal232_carrier_match(dv->vendor, dv->device))
            continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0006u));
        u32 hits = 0, first_bar = 0, first_off = 0, first_stride = 0;
        u32 diag_printed = 0, scratch_only = 0;
        u8 first_lsr = 0;
        for(u32 bar = 2; bar < 6; bar++){
            if(dv->bar_is_io[bar] || !dv->bars[bar]) continue;
            volatile u8 *r = (volatile u8 *)(uptr)dv->bars[bar];
            for(u32 off = 0x1000; off < 0x6000; off++){
                for(u32 st = 2; st <= 4; st *= 2){
                    u8 lsr = 0;
                    if(!uart_probe(r + off, st, &lsr)) continue;
                    if(!ipoctal232_lsr_ok(lsr)){
                        scratch_only++;
                        if(diag_printed < 4){
                            diag_printed++;
                            serial_text("[IPOCTAL232] diag scratch-only bar=");
                            serial_hex32(bar);
                            serial_text(" off=");
                            serial_hex32(off);
                            serial_text(" stride=");
                            serial_hex32(st);
                            serial_text(" lsr=");
                            serial_hex32(lsr);
                            serial_text("\r\n");
                        }
                        continue;
                    }
                    if(hits < 4){
                        serial_text("[IPOCTAL232] diag hit bar=");
                        serial_hex32(bar);
                        serial_text(" off=");
                        serial_hex32(off);
                        serial_text(" stride=");
                        serial_hex32(st);
                        serial_text(" lsr=");
                        serial_hex32(lsr);
                        serial_text("\r\n");
                    }
                    if(!hits){
                        first_bar = bar; first_off = off;
                        first_stride = st; first_lsr = lsr;
                    }
                    hits++;
                }
            }
        }
        serial_text("[IPOCTAL232] carrier=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" hits=");
        serial_hex32(hits);
        serial_text(" bar=");
        serial_hex32(first_bar);
        serial_text(" off=");
        serial_hex32(first_off);
        serial_text(" stride=");
        serial_hex32(first_stride);
        serial_text(" lsr=");
        serial_hex32(first_lsr);
        serial_text(" scratch_only=");
        serial_hex32(scratch_only);
        if(hits)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL no-uart (unverified on real hw)\r\n");
        return hits != 0;
    }
    return false;   /* absent: silent */
}
#endif
