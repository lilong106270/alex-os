/* ib700.c - s147 iBASE 700 ISA watchdog selftest,
   fw_cfg gated (see ib700.h). Silent on normal
   boots; never arms without the rig gate file. */
#include "ib700.h"
#ifndef IB700_HOST_TEST
#include "fwcfg.h"
#include "serial.h"

static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

bool ib700_init(void){
    if(!fwcfg_has_file("opt/alex.s147"))
        return false;   /* normal boot: silent, never arm */
    u8 idx = ib700_idx_for_secs(2);
    outb((u16)IB700_ENABLE_PORT, idx);
    serial_text("[IB700] armed timeout=2s idx=");
    serial_hex32(idx);
    if(fwcfg_has_file("opt/alex.s147off")){
        outb((u16)IB700_DISABLE_PORT, 0);
        serial_text(" disabled PASS (unverified on real hw)\r\n");
        return true;
    }
    serial_text(" expire-expected\r\n");
    return true;
}
#endif
