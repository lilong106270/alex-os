/* pvpanic_isa.c - s158 pvpanic ISA claim via a
   self-contained fw_cfg PIO directory scan
   (selector 0x510, data 0x511, big-endian
   directory entries, same layout as fwcfg.c).
   Silent when fw_cfg or the file is absent;
   present but implausible is loud, never fatal.
   The event port is never written. */
#include "pvpanic_isa.h"
#ifndef PVPANIC_ISA_HOST_TEST
#include "fwcfg.h"
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }

static void fw_select(u16 sel){ outw(FWCFG_SEL_PORT, sel); }
static void fw_read(u8 *dst, u32 len){
    for(u32 i = 0; i < len; i++) dst[i] = inb(FWCFG_DATA_PORT);
}

bool pvpanic_isa_init(void){
    u8 sig[4];
    fw_select(FWCFG_SEL_SIGNATURE);
    fw_read(sig, 4);
    if(!fwcfg_sig_ok(sig)) return false;   /* absent: silent */
    u8 cntb[4];
    fw_select(FWCFG_SEL_FILE_DIR);
    fw_read(cntb, 4);
    u32 count = fwcfg_be32(cntb);
    if(count > 4096) return false;   /* host-controlled cap */
    u16 want_sel = 0;
    u32 want_size = 0;
    for(u32 i = 0; i < count; i++){
        u8 e[FWCFG_DIR_ENTRY_LEN];
        fw_read(e, FWCFG_DIR_ENTRY_LEN);
        if(fwcfg_entry_name_is(e, PVPANIC_ISA_FWCFG_NAME)){
            want_sel = fwcfg_entry_select(e);
            want_size = fwcfg_entry_size(e);
        }
    }
    if(!want_sel) return false;   /* no ISA pvpanic: silent */
    serial_text("[PVPANIC-ISA] size=");
    serial_hex32(want_size);
    if(!pvpanic_isa_size_ok(want_size)){
        serial_text(" FAIL size (unverified on real hw)\r\n");
        return true;
    }
    u8 buf[2];
    fw_select(want_sel);
    fw_read(buf, 2);
    u16 port = pvpanic_isa_port_le(buf);
    serial_text(" port=");
    serial_hex32(port);
    if(pvpanic_isa_port_ok(port))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL port (unverified on real hw)\r\n");
    return true;
}
#endif
