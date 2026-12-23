/* edu.c - s139 QEMU edu PCI device, polled.
   Selftest at init: identification, liveness inversion,
   factorial 12, IRQ raise/ack status bits (IRQ enable
   left off), and a DMA roundtrip RAM -> on-device buffer
   -> RAM. No device is silent; a present device that
   fails a step is loud, never fatal.
   Clean implementation from the edu register layout. */
#include "edu.h"
#ifndef EDU_HOST_TEST
#include "pci.h"
#include "serial.h"

static volatile u32 *edu_mmio;
/* DMA buffers must sit inside the edu default 28-bit DMA
   mask; kernel .bss lives far above it and transfers
   silently land on the masked address (rig diag3).
   Borrow two pages inside the LX band at 15MiB+128KiB
   for this boot-time selftest only, like sb16: no LX
   process exists yet and later LX loads overwrite them. */
#define EDU_DMA_SRC_ADDR 0x00F20000u
#define EDU_DMA_DST_ADDR 0x00F21000u

static u32 edu_read(u32 reg){ return edu_mmio[reg / 4]; }
static void edu_write(u32 reg, u32 v){ edu_mmio[reg / 4] = v; }
static void edu_write64(u32 reg, u64 v){
    *(volatile u64 *)((volatile u8 *)edu_mmio + reg) = v;
}
static u64 edu_read64(u32 reg){
    return *(volatile u64 *)((volatile u8 *)edu_mmio + reg);
}

static bool edu_dma(u64 src, u64 dst, u64 count, bool from_edu){
    edu_write64(EDU_REG_DMA_SRC, src);
    edu_write64(EDU_REG_DMA_DST, dst);
    edu_write64(EDU_REG_DMA_CNT, count);
    __asm__ volatile("mfence" ::: "memory");
    edu_write64(EDU_REG_DMA_CMD, edu_dma_cmd(from_edu));
    for(u32 i = 0; i < 2000000; i++){
        if(!(edu_read64(EDU_REG_DMA_CMD) & EDU_DMA_RUN)){
            /* Completion is timer-driven on the device;
               give the copy time to land before the
               caller reads the destination. */
            for(u32 k = 0; k < 2000000; k++)
                __asm__ volatile("pause");
            __asm__ volatile("mfence" ::: "memory");
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}

bool edu_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !edu_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || !dv->bars[0]) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        edu_mmio = (volatile u32 *)(uptr)(dv->bars[0] & ~0xFull);
        u32 ident = edu_read(EDU_REG_IDENT);
        edu_write(EDU_REG_LIVE, 0x13901390u);
        u32 live = edu_read(EDU_REG_LIVE);
        serial_text("[EDU] claim ident=");
        serial_hex32(ident);
        serial_text(" live=");
        serial_hex32(live);
        serial_text("\r\n");
        if(!edu_ident_ok(ident) ||
           live != edu_liveness_expect(0x13901390u)){
            serial_text("[EDU] FAIL ident/liveness\r\n");
            return false;
        }
        /* Factorial 12, polled on the computing bit. */
        edu_write(EDU_REG_FACT, 12);
        bool done = false;
        for(u32 k = 0; k < 5000000; k++){
            if(!(edu_read(EDU_REG_STATUS) &
                 EDU_STATUS_COMPUTING)){ done = true; break; }
            __asm__ volatile("pause");
        }
        u32 fact = edu_read(EDU_REG_FACT);
        /* IRQ status bits via raise/ack, enable left off. */
        edu_write(EDU_REG_IRQRAISE, 0x139u);
        u32 irqst = edu_read(EDU_REG_IRQSTAT);
        edu_write(EDU_REG_IRQACK, 0x139u);
        u32 irqst2 = edu_read(EDU_REG_IRQSTAT);
        serial_text("[EDU] fact=");
        serial_hex32(fact);
        serial_text(" irqst=");
        serial_hex32(irqst);
        serial_text(" irqst2=");
        serial_hex32(irqst2);
        serial_text("\r\n");
        if(!done || fact != edu_factorial_expect(12) ||
           irqst != 0x139u || irqst2 != 0){
            serial_text("[EDU] FAIL factorial/irq\r\n");
            return false;
        }
        /* DMA roundtrip RAM -> edu buffer -> RAM. DIR clear
           is RAM->EDU, DIR set is EDU->RAM (measured, rig
           diag1/diag2); an out-of-bounds range aborts
           QEMU, so no retry with the opposite order. */
        u8 *edu_src = (u8 *)(uptr)EDU_DMA_SRC_ADDR;
        u8 *edu_dst = (u8 *)(uptr)EDU_DMA_DST_ADDR;
        for(u32 k = 0; k < 64; k++){
            edu_src[k] = (u8)(0xA0 + k);
            edu_dst[k] = 0;
        }
        __asm__ volatile("mfence" ::: "memory");
        bool dma_ok = edu_dma((u64)(uptr)edu_src,
                              EDU_DMA_BUF_OFF, 64, false);
        u32 peek = edu_read((u32)EDU_DMA_BUF_OFF);
        serial_text("[EDU] dma peek=");
        serial_hex32(peek);
        serial_text(" src=");
        serial_hex64((u64)(uptr)edu_src);
        serial_text("\r\n");
        dma_ok = dma_ok && edu_dma(EDU_DMA_BUF_OFF,
                                   (u64)(uptr)edu_dst, 64, true);
        __asm__ volatile("mfence" ::: "memory");
        if(dma_ok){
            for(u32 k = 0; k < 64; k++)
                if(edu_dst[k] != (u8)(0xA0 + k)) dma_ok = false;
        }
        serial_text("[EDU] dma_ok=");
        serial_hex32(dma_ok ? 1 : 0);
        serial_text(" dst0=");
        serial_hex32((u32)edu_dst[0] | ((u32)edu_dst[1] << 8) |
                     ((u32)edu_dst[2] << 16) |
                     ((u32)edu_dst[3] << 24));
        serial_text("\r\n");
        if(!dma_ok){
            serial_text("[EDU] FAIL dma roundtrip\r\n");
            return false;
        }
        serial_text("[EDU] PASS ident+liveness+factorial+irq+dma"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
