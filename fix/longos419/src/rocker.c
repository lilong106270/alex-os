/* rocker.c - s146 Rocker switch claim, polled. Finds
   the PCI function, enables MMIO decode, writes the
   test register pattern and reads it back, reports
   the physical port count. No DMA rings yet. Silent
   when absent; an unknown 1b36 network function gets
   one diag line so the real id is on record. */
#include "rocker.h"
#ifndef ROCKER_HOST_TEST
#include "pci.h"
#include "serial.h"

bool rocker_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv) continue;
        if(rocker_diag_candidate(dv->vendor, dv->device,
                                 dv->class_code)){
            serial_text("[ROCKER] diag unknown id=");
            serial_hex32(dv->vendor);
            serial_text(":");
            serial_hex32(dv->device);
            serial_text(" class=");
            serial_hex32(dv->class_code);
            serial_text("\r\n");
            continue;
        }
        if(!rocker_id_match(dv->vendor, dv->device,
                            dv->class_code))
            continue;
        u64 bar = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bar_is_io[b] && dv->bars[b]){ bar = dv->bars[b]; break; }
        }
        if(!bar){
            serial_text("[ROCKER] FAIL no MMIO BAR id=");
            serial_hex32(dv->vendor);
            serial_text(":");
            serial_hex32(dv->device);
            serial_text("\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0006u));   /* memory + bus master */
        /* rig diag1: first MMIO BAR read 0xDEADBABE at
           +0/+8; walk every MMIO BAR, dump +0/+8, try the
           test register on each, PASS on the one that
           sticks. */
        u32 ports = 0, back = 0;
        u32 win_bar = 0xFFFFFFFFu;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            volatile u8 *r = (volatile u8 *)(uptr)dv->bars[b];
            u32 r0 = *(volatile u32 *)(r + ROCKER_REG_TEST);
            u32 r8 = *(volatile u32 *)(r + ROCKER_REG_PORT_COUNT);
            serial_text("[ROCKER] bar");
            serial_hex32(b);
            serial_text(" addr=");
            serial_hex64(dv->bars[b]);
            serial_text(" r0=");
            serial_hex32(r0);
            serial_text(" r8=");
            serial_hex32(r8);
            serial_text("\r\n");
            *(volatile u32 *)(r + ROCKER_REG_TEST) =
                ROCKER_TEST_PATTERN;
            u32 bk = *(volatile u32 *)(r + ROCKER_REG_TEST);
            if(bk == ROCKER_TEST_PATTERN &&
               win_bar == 0xFFFFFFFFu){
                win_bar = b;
                back = bk;
                ports = r8;
            }
        }
        bool ok = win_bar != 0xFFFFFFFFu &&
                  rocker_ports_ok(ports);
        serial_text("[ROCKER] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" winbar=");
        serial_hex32(win_bar);
        serial_text(" test=");
        serial_hex32(back);
        serial_text(" ports=");
        serial_hex32(ports);
        serial_text(ok ? " PASS (unverified on real hw)\r\n"
                       : " FAIL\r\n");
        return ok;
    }
    return false;   /* absent: silent */
}
#endif
