#ifndef LONGOS_EDU_H
#define LONGOS_EDU_H
#include "types.h"

/* s139 QEMU edu PCI device (1234:11e8, BAR0 1MiB MMIO):
   identification 0x00 RO (0x010000ed), liveness 0x04
   (write v, read ~v), factorial 0x08, status 0x20
   (bit0 computing RO, bit7 IRQ enable), irq status 0x24,
   irq raise 0x60 WO, irq ack 0x64 WO, DMA src 0x80 /
   dst 0x88 / count 0x90 / cmd 0x98 (bit0 run, bit1
   direction, bit2 irq-on-complete), on-device DMA buffer
   at BAR offset 0x40000 (4KiB). Clean implementation
   from the edu register layout. */
#define EDU_REG_IDENT   0x00u
#define EDU_REG_LIVE    0x04u
#define EDU_REG_FACT    0x08u
#define EDU_REG_STATUS  0x20u
#define EDU_REG_IRQSTAT 0x24u
#define EDU_REG_IRQRAISE 0x60u
#define EDU_REG_IRQACK  0x64u
#define EDU_REG_DMA_SRC 0x80u
#define EDU_REG_DMA_DST 0x88u
#define EDU_REG_DMA_CNT 0x90u
#define EDU_REG_DMA_CMD 0x98u
#define EDU_STATUS_COMPUTING 0x01u
#define EDU_STATUS_IRQEN     0x80u
#define EDU_DMA_RUN  0x1ull
#define EDU_DMA_DIR  0x2ull
#define EDU_DMA_IRQ  0x4ull
#define EDU_DMA_BUF_OFF 0x40000ull
#define EDU_DMA_BUF_LEN 4096ull
static inline bool edu_id_match(u16 vendor, u16 device){
    return vendor == 0x1234 && device == 0x11e8;
}
static inline bool edu_ident_ok(u32 v){
    return (v & 0xFFFFu) == 0x00EDu && (v >> 24) >= 1;
}
static inline u32 edu_liveness_expect(u32 v){ return ~v; }
static inline u32 edu_factorial_expect(u32 n){
    u32 r = 1;
    for(u32 i = 2; i <= n; i++) r *= i;
    return r;
}
/* Direction bit measured in rig diag1/diag2: DIR clear
   is RAM -> EDU buffer (dst in bounds), DIR set is EDU
   buffer -> RAM (src in bounds). An out-of-bounds DMA
   range aborts QEMU, so the order must be right first
   time, never trial-and-error. */
static inline u64 edu_dma_cmd(bool from_edu){
    return EDU_DMA_RUN | (from_edu ? EDU_DMA_DIR : 0);
}
static inline bool edu_dma_range_ok(u64 count){
    return count > 0 && count <= EDU_DMA_BUF_LEN;
}
/* Default edu DMA mask is 28 bits. */
static inline bool edu_dma_addr_ok(u64 addr, u64 count){
    return addr + count <= (1ull << 28);
}
bool edu_init(void);
#endif
