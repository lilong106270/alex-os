/* fdc_b.c - s161 ISA floppy drive B: (unit 1),
   polled. VERSION gate, reset + SPECIFY, motor1
   on, RECALIBRATE/SEEK drive 1 via SENSE INTERRUPT
   polling, ISA DMA ch2 READ DATA of CHS 0/0/1,
   magic check. Silent when no unit-1 drive answers
   recalibrate; present-but-wrong magic loud,
   never fatal. */
#include "fdc.h"
#include "fdc_b.h"
#ifndef FDC_B_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void fb_delay(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }

static bool fb_send(u8 v){
    for(u32 t = 0; t < 200000u; t++){
        if(fdc_msr_send_ready(inb(FDC_MSR))){
            outb(FDC_FIFO, v);
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}
static bool fb_recv(u8 *v){
    for(u32 t = 0; t < 200000u; t++){
        if(fdc_msr_recv_ready(inb(FDC_MSR))){
            *v = inb(FDC_FIFO);
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}
/* SENSE INTERRUPT: returns ST0, *pcn = present cylinder.
   ST0 0x80 = no interrupt pending (invalid command). */
static bool fb_sensei(u8 *st0, u8 *pcn){
    if(!fb_send(FDC_CMD_SENSEI)) return false;
    if(!fb_recv(st0)) return false;
    if((*st0 & 0xC0u) == 0x80u) return false;
    if(!fb_recv(pcn)) return false;
    return true;
}
/* Wait for seek/recalibrate completion via sense polling. */
static bool fb_wait_seek(u8 *st0_out, u8 *pcn_out){
    for(u32 t = 0; t < 2000u; t++){
        u8 st0, pcn;
        if(fb_sensei(&st0, &pcn)){
            *st0_out = st0; *pcn_out = pcn;
            if(fdc_st0_seek_end(st0)) return true;
            if((st0 & 0xC0u) != 0) return false;
        }
        fb_delay(20000);
    }
    return false;
}

bool fdc_b_init(void){
    /* VERSION gate: absent controller floats the bus and
       never answers 0x90; stay silent in that case. */
    if(!fb_send(FDC_CMD_VERSION)) return false;
    u8 ver = 0;
    if(!fb_recv(&ver)) return false;
    if(!fdc_version_ok(ver)) return false;
    /* Reset, then release with IRQ/DMA enabled. */
    outb(FDC_DOR, 0);
    fb_delay(50000);
    outb(FDC_DOR, FDC_DOR_ENABLE | FDC_DOR_NRESET);
    fb_delay(50000);
    for(u32 k = 0; k < 4; k++){
        u8 st0, pcn;
        (void)fb_sensei(&st0, &pcn);
    }
    /* SPECIFY: SRT 0xD, HUT 0xF; HLT 1, DMA mode. */
    if(!fb_send(FDC_CMD_SPECIFY) || !fb_send(0xDF) ||
       !fb_send(0x02)){
        serial_text("[FDC-B] FAIL specify\r\n");
        return false;
    }
    outb(FDC_CCR, 0); /* 500 kbps, 1.44M */
    /* Motor 1 on, drive 1 selected; spin-up delay. */
    outb(FDC_DOR, fdc_b_dor());
    fb_delay(4000000);
    /* RECALIBRATE drive 1. */
    if(!fb_send(FDC_CMD_RECAL) || !fb_send(FDC_B_DRIVE)){
        serial_text("[FDC-B] FAIL recal send\r\n");
        return false;
    }
    u8 st0 = 0, pcn = 0xFF;
    if(!fb_wait_seek(&st0, &pcn))
        return false;   /* no unit-1 drive: silent */
    serial_text("[FDC-B] recal st0=");
    serial_hex32(st0);
    serial_text(" pcn="); serial_hex32(pcn);
    serial_text("\r\n");
    /* SEEK cylinder 0 head 0 (already there; exercises path). */
    if(!fb_send(FDC_CMD_SEEK) ||
       !fb_send(fdc_b_head_drive(0)) || !fb_send(0)){
        serial_text("[FDC-B] FAIL seek send\r\n");
        return false;
    }
    if(!fb_wait_seek(&st0, &pcn)){
        serial_text("[FDC-B] FAIL seek st0=");
        serial_hex32(st0);
        serial_text("\r\n");
        return false;
    }
    /* DMA buffer: borrow LX band page at 15MiB+4KiB (sb16/
       cs4231 borrow 0xF00000; distinct page, boot-time only,
       no LX process exists yet). Probe before trusting. */
    const u32 len = 512;
    const u32 addr = 0x00F02000u;
    if(!fdc_dma_ok(addr, len)){
        serial_text("[FDC-B] FAIL dma addr\r\n");
        return false;
    }
    u8 *buf = (u8 *)(uptr)addr;
    for(u32 k = 0; k < len; k++) buf[k] = 0;
    __asm__ volatile("mfence" ::: "memory");
    if(buf[0] != 0 || buf[len - 1] != 0){
        serial_text("[FDC-B] FAIL dma buf readback\r\n");
        return false;
    }
    /* Program ISA DMA channel 2 for read. */
    outb(FDC_DMA_MASK, 0x06);       /* mask ch2 */
    outb(FDC_DMA_CLEAR, 0);
    outb(FDC_DMA_MODE, FDC_DMA_MODE_READ);
    outb(FDC_DMA_ADDR, (u8)fdc_dma_offset(addr));
    outb(FDC_DMA_ADDR, (u8)(fdc_dma_offset(addr) >> 8));
    outb(FDC_DMA_PAGE, fdc_dma_page(addr));
    outb(FDC_DMA_CLEAR, 0);
    outb(FDC_DMA_COUNT, (u8)((len - 1) & 0xFF));
    outb(FDC_DMA_COUNT, (u8)(((len - 1) >> 8) & 0xFF));
    outb(FDC_DMA_MASK, 0x02);       /* unmask ch2 */
    /* READ DATA CHS 0/0/1, 512B sectors, EOT 18, GPL 0x1B,
       DTL 0xFF. */
    static const u8 rd[9] = {FDC_CMD_READ, 1, 0, 0, 1, 2,
                             18, 0x1B, 0xFF};
    for(u32 k = 0; k < 9; k++){
        if(!fb_send(rd[k])){
            serial_text("[FDC-B] FAIL read send\r\n");
            outb(FDC_DMA_MASK, 0x06);
            return false;
        }
    }
    /* Result phase: ST0 ST1 ST2 C H R N (7 bytes). */
    u8 res[7];
    for(u32 k = 0; k < 7; k++){
        if(!fb_recv(&res[k])){
            serial_text("[FDC-B] FAIL read result k=");
            serial_hex32(k);
            serial_text(" msr="); serial_hex32(inb(FDC_MSR));
            serial_text("\r\n");
            outb(FDC_DMA_MASK, 0x06);
            return false;
        }
    }
    outb(FDC_DMA_MASK, 0x06);
    __asm__ volatile("mfence" ::: "memory");
    serial_text("[FDC-B] read st0=");
    serial_hex32(res[0]);
    serial_text(" st1="); serial_hex32(res[1]);
    serial_text(" st2="); serial_hex32(res[2]);
    serial_text(" sec0=");
    for(u32 k = 0; k < 8; k++) serial_hex32(buf[k]);
    serial_text("\r\n");
    bool mok = fdc_b_st0_drive_ok(res[0]) && res[1] == 0 &&
               res[2] == 0 && fdc_b_magic_ok(buf);
    if(!mok){
        serial_text("[FDC-B] FAIL read magic\r\n");
        return false;
    }
    serial_text("[FDC-B] PASS version=");
    serial_hex32(ver);
    serial_text(" magic=1 (unverified on real hw)\r\n");
    return true;
}
#endif
