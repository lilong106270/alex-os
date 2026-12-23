/* ramfb.c - s141 ramfb fw_cfg framebuffer, polled.
   Allocates a 640x480 XRGB8888 framebuffer from the PMM,
   fills a pattern, programs etc/ramfb via the fw_cfg
   PIO data port and reads the config back. Silent when
   the fw_cfg file is absent (no ramfb device / real
   hardware); present but failing is loud, never fatal. */
#include "ramfb.h"
#ifndef RAMFB_HOST_TEST
#include "fwcfg.h"
#include "memory.h"
#include "serial.h"

static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void fw_select(u16 sel){ outw(FWCFG_SEL_PORT, sel); }
static void fw_read(u8 *dst, u32 len){
    for(u32 i = 0; i < len; i++) dst[i] = inb(FWCFG_DATA_PORT);
}
/* fw_cfg DMA interface (ports 0x514 high / 0x518 low,
   big-endian address): writable files with a write
   callback (etc/ramfb) need one atomic DMA transfer;
   PIO byte writes invoke the callback per byte and the
   config is parsed piecemeal (rig diag1: w=0 h=1024
   stride=768 readback). Access struct fields are BE:
   control, length, address. Control bits: error 0x01,
   read 0x02, skip 0x04, select 0x08|(sel<<16),
   write 0x10. Identity-mapped .bss gives phys=virt. */
#define FWCFG_DMA_ADDR_HIGH 0x514u
#define FWCFG_DMA_ADDR_LOW  0x518u
struct fwcfg_dma {
    volatile u32 control;
    u32 length;
    u64 address;
};
static struct fwcfg_dma fw_dma __attribute__((aligned(16)));
static u8 fw_dma_buf[RAMFB_CFG_LEN] __attribute__((aligned(16)));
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

bool ramfb_init(void){
    u32 size = 0;
    u16 sel = fw_find(RAMFB_FILE, &size);
    if(!sel) return false;       /* absent: silent */
    if(size < RAMFB_CFG_LEN){
        serial_text("[RAMFB] FAIL cfg size=");
        serial_hex32(size); serial_text("\r\n");
        return false;
    }
    u32 pages = (RAMFB_FB_BYTES + 4095u) / 4096u;
    u64 fb = pmm_alloc_frames(pages);
    if(!fb){
        serial_text("[RAMFB] FAIL fb alloc\r\n");
        return false;
    }
    volatile u32 *px = (volatile u32 *)(uptr)fb;
    for(u32 y = 0; y < RAMFB_HEIGHT; y++)
        for(u32 x = 0; x < RAMFB_WIDTH; x++)
            px[y * RAMFB_WIDTH + x] = ramfb_pixel(x, y);
    __asm__ volatile("mfence" ::: "memory");
    u8 cfg[RAMFB_CFG_LEN];
    ramfb_cfg_encode(cfg, fb);
    bool dma_ok = fw_dma_write(sel, cfg, RAMFB_CFG_LEN);
    u8 back[RAMFB_CFG_LEN];
    fw_select(sel);
    fw_read(back, RAMFB_CFG_LEN);
    bool ok = dma_ok && ramfb_cfg_matches(back, fb) &&
              px[0] == RAMFB_PIXEL_FIRST &&
              px[RAMFB_WIDTH * RAMFB_HEIGHT - 1] ==
                  RAMFB_PIXEL_LAST;
    serial_text("[RAMFB] fb=");
    serial_hex64(fb);
    serial_text(" fourcc=");
    serial_hex32(ramfb_get_be32(back + 8));
    serial_text(" w=");
    serial_hex32(ramfb_get_be32(back + 12));
    serial_text(" h=");
    serial_hex32(ramfb_get_be32(back + 16));
    serial_text(" stride=");
    serial_hex32(ramfb_get_be32(back + 20));
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
