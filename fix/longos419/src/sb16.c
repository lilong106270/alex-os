/* sb16.c - s132 Creative Sound Blaster 16 DSP + ISA DMA.
   Probe the classic bases silently; on a hit, reset, read
   the DSP version, speaker on, then play 8192 bytes of
   8-bit unsigned PCM at 22050 Hz through ISA DMA channel 1
   single-cycle and watch the DSP interrupt status land.
   No device is silent; a present device is loud, never
   fatal. Playback is halted before returning. */
#include "sb16.h"
#ifndef SB16_HOST_TEST
#include "serial.h"

static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static void io_delay(void){
    for(u32 i = 0; i < 64; i++) inb(0x80);
}
static bool dsp_write(u16 base, u8 v){
    for(u32 t = 0; t < 1000000u; t++){
        if(!(inb((u16)(base + SB16_DSP_WRITE)) & 0x80)){
            outb((u16)(base + SB16_DSP_WRITE), v);
            return true;
        }
    }
    return false;
}
static bool dsp_read(u16 base, u8 *out){
    for(u32 t = 0; t < 1000000u; t++){
        if(inb((u16)(base + SB16_DSP_RSTATUS)) & 0x80){
            *out = inb((u16)(base + SB16_DSP_READ));
            return true;
        }
    }
    return false;
}
static bool dsp_reset(u16 base){
    outb((u16)(base + SB16_DSP_RESET), 1);
    io_delay();
    outb((u16)(base + SB16_DSP_RESET), 0);
    u8 v = 0;
    if(!dsp_read(base, &v)) return false;
    return v == 0xAA;
}

bool sb16_init(void){
    static const u16 bases[] = {0x220, 0x240, 0x260, 0x280,
                                0x2a0, 0x2c0, 0x2e0, 0x300};
    u16 base = 0;
    for(u32 i = 0; i < sizeof(bases) / sizeof(bases[0]); i++){
        if(dsp_reset(bases[i])){ base = bases[i]; break; }
    }
    if(!base) return false;         /* silent when absent */
    u8 major = 0, minor = 0;
    if(!dsp_write(base, SB16_CMD_VERSION) ||
       !dsp_read(base, &major) || !dsp_read(base, &minor)){
        serial_text("[SB16] FAIL version\r\n");
        return false;
    }
    serial_text("[SB16] claim base=");
    serial_hex32(base);
    serial_text(" dsp=");
    serial_hex32(major);
    serial_text(".");
    serial_hex32(minor);
    serial_text("\r\n");
    if(!sb16_version_ok(major)){
        serial_text("[SB16] FAIL dsp version\r\n");
        return false;
    }
    /* DMA buffer: PMM reserves everything below 64MiB (legacy
       first megabyte plus the LX load band [4MiB,64MiB)), so
       no allocator chunk can ever satisfy the 24-bit ISA DMA
       limit. Borrow one page inside the LX band at 15MiB for
       this boot-time selftest only: no LX process exists yet,
       nothing kernel-resident lives there, and the page is
       abandoned after playback (later LX loads overwrite it).
       Guard with a write/readback probe before trusting it. */
    const u32 len = 8192;
    const u32 addr = 0x00F00000u;
    if(!sb16_dma_ok(addr, len)){
        serial_text("[SB16] FAIL dma addr\r\n");
        return false;
    }
    u8 *buf = (u8 *)(uptr)addr;
    for(u32 k = 0; k < len; k++)
        buf[k] = (u8)(((k & 63) < 32) ? 0xC0 : 0x40);
    __asm__ volatile("mfence" ::: "memory");
    if(buf[0] != 0xC0 || buf[len - 1] != 0x40){
        serial_text("[SB16] FAIL dma buf readback\r\n");
        return false;
    }
    /* Program ISA DMA channel 1. */
    outb(SB16_DMA1_MASK, 0x05);             /* mask ch1 */
    outb(SB16_DMA1_CLEAR_FF, 0);
    outb(SB16_DMA1_MODE, SB16_DMA1_MODE_SINGLE_READ);
    outb(SB16_DMA1_ADDR, (u8)sb16_dma_offset(addr));
    outb(SB16_DMA1_ADDR, (u8)(sb16_dma_offset(addr) >> 8));
    outb(SB16_DMA1_PAGE, sb16_dma_page(addr));
    outb(SB16_DMA1_CLEAR_FF, 0);
    outb(SB16_DMA1_COUNT, (u8)((len - 1) & 0xFF));
    outb(SB16_DMA1_COUNT, (u8)(((len - 1) >> 8) & 0xFF));
    outb(SB16_DMA1_MASK, 0x01);             /* unmask ch1 */
    /* DSP: speaker on, rate, start 8-bit DMA output. */
    dsp_write(base, SB16_CMD_SPEAKER_ON);
    dsp_write(base, SB16_CMD_TIME_CONST);
    dsp_write(base, sb16_time_const(22050));
    dsp_write(base, SB16_CMD_DMA8_OUT);
    dsp_write(base, (u8)((len - 1) & 0xFF));
    dsp_write(base, (u8)(((len - 1) >> 8) & 0xFF));
    /* Completion: DSP 8-bit IRQ status bit (read +0xE). The
       transfer is 8192 samples at 22050 Hz, about 0.37 s;
       poll generously. Reading the status acknowledges. */
    /* Completion: mixer IRQ status reg 0x82 bit0 (8-bit DMA
       IRQ pending); the DSP read-status bit alone never lands
       in QEMU once the transfer drains (wav evidence). Ack by
       reading DSP status +0xE. Poll bounded so a stuck DSP
       cannot stall boot for minutes. */
    bool done = false;
    for(u32 t = 0; t < 60000000u; t++){
        outb((u16)(base + 4), 0x82);
        if(inb((u16)(base + 5)) & 0x01){
            (void)inb((u16)(base + SB16_DSP_RSTATUS));
            done = true;
            break;
        }
        __asm__ volatile("pause");
    }
    dsp_write(base, SB16_CMD_HALT_DMA);
    outb(SB16_DMA1_MASK, 0x05);
    serial_text("[SB16] dma addr=");
    serial_hex32(addr);
    serial_text(" done=");
    serial_hex32(done ? 1 : 0);
    serial_text("\r\n");
    if(!done){
        serial_text("[SB16] FAIL dma no completion\r\n");
        return false;
    }
    serial_text("[SB16] PASS dsp dma8 playback"
                " (unverified on real hw)\r\n");
    return true;
}
#endif
