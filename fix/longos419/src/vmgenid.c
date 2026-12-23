/* vmgenid.c - s140 VM Generation ID via fw_cfg, polled.
   Silent when the fw_cfg files are absent (no vmgenid
   device / real hardware); present but malformed is loud,
   never fatal. */
#include "vmgenid.h"
#ifndef VMGENID_HOST_TEST
#include "fwcfg.h"
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void fw_select(u16 sel){ outw(FWCFG_SEL_PORT, sel); }
static void fw_read(u8 *dst, u32 len){
    for(u32 i = 0; i < len; i++) dst[i] = inb(FWCFG_DATA_PORT);
}

/* Find a fw_cfg file by name; returns select key or 0. */
static u16 fw_find(const char *name, u32 *size_out){
    u8 sig[4];
    fw_select(FWCFG_SEL_SIGNATURE);
    fw_read(sig, 4);
    if(!fwcfg_sig_ok(sig)) return 0;
    u8 cntb[4];
    fw_select(FWCFG_SEL_FILE_DIR);
    fw_read(cntb, 4);
    u32 count = fwcfg_be32(cntb);
    if(count > 4096) return 0;   /* host-controlled sanity cap */
    u16 sel = 0;
    for(u32 i = 0; i < count; i++){
        u8 e[FWCFG_DIR_ENTRY_LEN];
        fw_read(e, FWCFG_DIR_ENTRY_LEN);
        if(fwcfg_entry_name_is(e, name)){
            sel = fwcfg_entry_select(e);
            *size_out = fwcfg_entry_size(e);
        }
    }
    return sel;
}

bool vmgenid_init(void){
    u32 gsize = 0, asize = 0;
    u16 gsel = fw_find(VMGENID_GUID_FILE, &gsize);
    if(!gsel) return false;      /* absent: silent */
    u16 asel = fw_find(VMGENID_ADDR_FILE, &asize);
    u8 blob[VMGENID_BLOB_MIN];
    if(gsize < VMGENID_BLOB_MIN){
        serial_text("[VMGENID] FAIL blob size=");
        serial_hex32(gsize); serial_text("\r\n");
        return false;
    }
    fw_select(gsel);
    fw_read(blob, VMGENID_BLOB_MIN);
    const u8 *guid = blob + VMGENID_GUID_OFF;
    u64 addr = 0;
    if(asel && asize >= 8){
        u8 ab[8];
        fw_select(asel);
        fw_read(ab, 8);
        addr = vmgenid_addr_le(ab);
    }
    serial_text("[VMGENID] guid=");
    serial_hex32(vmgenid_guid_lo(guid));
    serial_text(" addr=");
    serial_hex64(addr);
    if(vmgenid_guid_nonzero(guid) && addr){
        serial_text(" PASS (unverified on real hw)\r\n");
        return true;
    }
    serial_text(" FAIL\r\n");
    return false;
}
#endif
