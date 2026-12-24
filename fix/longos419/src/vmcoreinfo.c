/* vmcoreinfo.c - s146 vmcoreinfo via fw_cfg, polled.
   Finds etc/vmcoreinfo in the fw_cfg directory, DMA
   writes a probe ELF note and reads it back over the
   PIO data port. Silent when the file is absent (no
   vmcoreinfo device / real hardware); present but
   failing is loud, never fatal. */
#include "vmcoreinfo.h"
#ifndef VMCOREINFO_HOST_TEST
#include "fwcfg.h"
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void fw_select(u16 sel){ outw(FWCFG_SEL_PORT, sel); }
static void fw_read(u8 *dst, u32 len){
    for(u32 i = 0; i < len; i++) dst[i] = inb(FWCFG_DATA_PORT);
}

/* fw_cfg DMA write, same access-struct shape as the
   s141 ramfb driver (BE fields, control select|write). */
#define FWCFG_DMA_ADDR_HIGH 0x514u
#define FWCFG_DMA_ADDR_LOW  0x518u
struct vmcoreinfo_dma {
    volatile u32 control;
    u32 length;
    u64 address;
};
static struct vmcoreinfo_dma fw_dma __attribute__((aligned(16)));
static u8 fw_dma_buf[VMCOREINFO_NOTE_LEN] __attribute__((aligned(16)));
static u32 bswap32(u32 v){
    return (v >> 24) | ((v >> 8) & 0xFF00u) |
           ((v << 8) & 0xFF0000u) | (v << 24);
}
static bool fw_dma_write(u16 sel, const u8 *src, u32 len){
    for(u32 i = 0; i < len; i++) fw_dma_buf[i] = src[i];
    fw_dma.length = bswap32(len);
    u64 buf = (u64)(uptr)fw_dma_buf;
    fw_dma.address = ((u64)bswap32((u32)buf) << 32) |
                     bswap32((u32)(buf >> 32));
    fw_dma.control = bswap32(((u32)sel << 16) | 0x08u | 0x10u);
    __asm__ volatile("mfence" ::: "memory");
    u64 da = (u64)(uptr)&fw_dma;
    outl(FWCFG_DMA_ADDR_HIGH, bswap32((u32)(da >> 32)));
    outl(FWCFG_DMA_ADDR_LOW, bswap32((u32)da));
    for(u32 i = 0; i < 2000000; i++){
        u32 ctl = bswap32(fw_dma.control);
        if(!(ctl & ~0x01u)) return !(ctl & 0x01u);
        __asm__ volatile("pause");
    }
    return false;
}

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

bool vmcoreinfo_init(void){
    u32 size = 0;
    u16 sel = fw_find(VMCOREINFO_FILE, &size);
    if(!sel) return false;      /* absent: silent */
    u8 note[VMCOREINFO_NOTE_LEN];
    vmcoreinfo_build_note(note);
    u32 wlen = size < VMCOREINFO_NOTE_LEN ? size
                                          : VMCOREINFO_NOTE_LEN;
    u8 init[VMCOREINFO_NOTE_LEN];
    for(u32 i = 0; i < VMCOREINFO_NOTE_LEN; i++) init[i] = 0;
    fw_select(sel);
    fw_read(init, wlen);
    bool dma_ok = size >= VMCOREINFO_MIN_SIZE &&
                  fw_dma_write(sel, note, wlen);
    u8 back[VMCOREINFO_NOTE_LEN];
    for(u32 i = 0; i < VMCOREINFO_NOTE_LEN; i++) back[i] = 0;
    if(dma_ok){
        fw_select(sel);
        fw_read(back, wlen);
    }
    bool ok = dma_ok &&
              vmcoreinfo_prefix_ok(back, note, wlen);
    serial_text("[VMCOREINFO] size=");
    serial_hex32(size);
    serial_text(" init=");
    serial_hex32(vmcoreinfo_get32le(init));
    serial_text(":");
    serial_hex32(vmcoreinfo_get32le(init + 4));
    serial_text(" dma=");
    serial_hex32(dma_ok ? 1u : 0u);
    serial_text(" head=");
    serial_hex32(vmcoreinfo_get32le(back));
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
