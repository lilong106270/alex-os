/* fwcfg.c - s128 QEMU fw_cfg PIO driver.
   Reads the signature, walks the file directory, and when the
   rig-injected opt/alex.s128 file is present verifies its content.
   Absent signature (real hardware) is silent; present signature
   without the file reports the file count only, never FAIL, so
   gate boots without injection stay clean. */
#include "fwcfg.h"
#ifndef FWCFG_HOST_TEST
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }

static void fw_select(u16 sel){ outw(FWCFG_SEL_PORT, sel); }
static void fw_read(u8 *dst, u32 len){
    for(u32 i = 0; i < len; i++) dst[i] = inb(FWCFG_DATA_PORT);
}

bool fwcfg_init(void){
    u8 sig[4];
    fw_select(FWCFG_SEL_SIGNATURE);
    fw_read(sig, 4);
    if(!fwcfg_sig_ok(sig)) return false;
    u8 cntb[4];
    fw_select(FWCFG_SEL_FILE_DIR);
    fw_read(cntb, 4);
    u32 count = fwcfg_be32(cntb);
    if(count > 4096){   /* sanity cap: directory is host-controlled */
        serial_text("[FWCFG] FAIL dir count=");
        serial_hex32(count); serial_text("\r\n");
        return false;
    }
    u16 want_sel = 0;
    u32 want_size = 0;
    for(u32 i = 0; i < count; i++){
        u8 e[FWCFG_DIR_ENTRY_LEN];
        fw_read(e, FWCFG_DIR_ENTRY_LEN);
        if(fwcfg_entry_name_is(e, "opt/alex.s128")){
            want_sel = fwcfg_entry_select(e);
            want_size = fwcfg_entry_size(e);
        }
    }
    if(!want_sel){
        serial_text("[FWCFG] present files=");
        serial_hex32(count); serial_text("\r\n");
        return true;
    }
    if(want_size > 4096){
        serial_text("[FWCFG] FAIL file size=");
        serial_hex32(want_size); serial_text("\r\n");
        return false;
    }
    u8 buf[64];
    u32 n = want_size < sizeof(buf) ? want_size : sizeof(buf);
    fw_select(want_sel);
    fw_read(buf, n);
    const char *want = "ALEXS128FW";
    bool ok = want_size == 10;
    for(u32 i = 0; ok && i < 10; i++)
        if(buf[i] != (u8)want[i]) ok = false;
    if(ok){
        serial_text("[FWCFG] PASS files=");
        serial_hex32(count);
        serial_text(" size="); serial_hex32(want_size);
        serial_text(" (unverified on real hw)\r\n");
        return true;
    }
    serial_text("[FWCFG] FAIL content size=");
    serial_hex32(want_size); serial_text("\r\n");
    return false;
}
bool fwcfg_has_file(const char *name){
    u8 sig[4];
    fw_select(FWCFG_SEL_SIGNATURE);
    fw_read(sig, 4);
    if(!fwcfg_sig_ok(sig)) return false;
    u8 cntb[4];
    fw_select(FWCFG_SEL_FILE_DIR);
    fw_read(cntb, 4);
    u32 count = fwcfg_be32(cntb);
    if(count > 4096) return false;   /* host-controlled sanity cap */
    for(u32 i = 0; i < count; i++){
        u8 e[FWCFG_DIR_ENTRY_LEN];
        fw_read(e, FWCFG_DIR_ENTRY_LEN);
        if(fwcfg_entry_name_is(e, name)) return true;
    }
    return false;
}
#endif
