#ifndef LONGOS_TULIP_H
#define LONGOS_TULIP_H
#include "types.h"

/* s134 DEC 21140/21143 Tulip (PCI 1011:0009/0019), polled descriptor
   rings over the I/O BAR. CSRs are 8 bytes apart: CSR0 bus
   mode (+0x00, bit0 software reset), CSR1 TX poll demand
   (+0x08), CSR2 RX poll demand (+0x10), CSR3 RX descriptor
   list (+0x18), CSR4 TX descriptor list (+0x20), CSR5 status
   (+0x28), CSR6 operation mode (+0x30), CSR7 interrupt enable
   (+0x38). CSR6: SR bit1, PR (promiscuous) bit6, PM (pass
   all multicast) bit7, FD bit9, ST bit13, bit25 must be one.
   Descriptor: status, control, buffer1, buffer2 (16B).
   Control: buffer1 size bits 10:0, buffer2 size bits 21:11,
   CH (second address chained) bit24, ER (end of ring) bit25,
   SET (setup packet) bit27, FS bit29, LS bit30, IC bit31.
   Setup frame is exactly 192 bytes, FS/LS both 0, holding 16
   perfect-filter addresses, each 12 bytes (address twice).
   RX status: OWN bit31, frame length bits 29:16 (includes
   CRC), error summary bit15, FS bit9, LS bit8.
   Clean implementation from the 21140 CSR/descriptor layout. */
#define TULIP_RING 16u
#define TULIP_BUF  1600u

static inline bool tulip_id_match(u16 vendor, u16 device){
    return vendor == 0x1011 &&
           (device == 0x0009 || device == 0x0019);
}
#define TULIP_CSR0 0x00u
#define TULIP_CSR1 0x08u
#define TULIP_CSR2 0x10u
#define TULIP_CSR3 0x18u
#define TULIP_CSR4 0x20u
#define TULIP_CSR5 0x28u
#define TULIP_CSR6 0x30u
#define TULIP_CSR7 0x38u
#define TULIP_CSR0_SWR 0x00000001u
#define TULIP_CSR6_SR  0x00000002u
#define TULIP_CSR6_PR  0x00000040u
#define TULIP_CSR6_PM  0x00000080u
#define TULIP_CSR6_FD  0x00000200u
#define TULIP_CSR6_ST  0x00002000u
#define TULIP_CSR6_MB1 0x02000000u
static inline u32 tulip_csr6_run(void){
    return TULIP_CSR6_MB1 | TULIP_CSR6_PR | TULIP_CSR6_PM |
           TULIP_CSR6_FD | TULIP_CSR6_ST | TULIP_CSR6_SR;
}
#define TULIP_DESC_OWN 0x80000000u
#define TULIP_CTL_ER   0x02000000u
#define TULIP_CTL_SET  0x08000000u
#define TULIP_CTL_FS   0x20000000u
#define TULIP_CTL_LS   0x40000000u
static inline u32 tulip_tx_ctl(u32 len, bool last){
    return TULIP_CTL_FS | TULIP_CTL_LS |
           (last ? TULIP_CTL_ER : 0u) | (len & 0x7FFu);
}
static inline u32 tulip_setup_ctl(bool last){
    return TULIP_CTL_SET | (last ? TULIP_CTL_ER : 0u) | 192u;
}
static inline u32 tulip_rx_ctl(u32 size, bool last){
    return (last ? TULIP_CTL_ER : 0u) | (size & 0x7FFu);
}
static inline u32 tulip_rx_frame_len(u32 status){
    return (status >> 16) & 0x3FFFu;
}
static inline bool tulip_rx_ok(u32 status){
    return (status & TULIP_DESC_OWN) == 0 &&
           (status & 0x8000u) == 0 &&      /* error summary */
           (status & 0x0100u) != 0;        /* last segment */
}
/* Perfect-filtering setup frame: 16 slots of 12 bytes, the
   address stored twice per slot. Slot 0 = our MAC, slot 1 =
   broadcast, the rest zero. */
static inline void tulip_setup_frame(u8 buf[192],
                                     const u8 mac[6]){
    for(u32 i = 0; i < 192; i++) buf[i] = 0;
    for(u32 slot = 0; slot < 2; slot++){
        for(u32 k = 0; k < 6; k++){
            u8 v = slot == 0 ? mac[k] : 0xFFu;
            buf[slot * 12 + k] = v;
            buf[slot * 12 + 6 + k] = v;
        }
    }
}
u32 tulip_init_all(void);
#endif
