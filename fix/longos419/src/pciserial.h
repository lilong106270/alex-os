#ifndef LONGOS_PCISERIAL_H
#define LONGOS_PCISERIAL_H
#include "types.h"

/* s134 Red Hat/QEMU PCI serial (PCI 1b36:0002), a 16550 UART
   on IO BAR0. Registers: RBR/THR +0 (DLL with DLAB), IER +1
   (DLM with DLAB), IIR/FCR +2, LCR +3 (DLAB bit7, 8N1 = 0x03),
   MCR +4 (DTR bit0, RTS bit1, OUT2 bit3, loopback bit4),
   LSR +5 (DR bit0, THRE bit5, TEMT bit6), MSR +6, SCR +7.
   Clean implementation from the 16550 register layout. */
static inline bool pciserial_id_match(u16 vendor, u16 device){
    return vendor == 0x1b36 && device == 0x0002;
}
#define PS_RBR 0u
#define PS_THR 0u
#define PS_IER 1u
#define PS_FCR 2u
#define PS_LCR 3u
#define PS_MCR 4u
#define PS_LSR 5u
#define PS_SCR 7u
#define PS_LCR_DLAB 0x80u
#define PS_LCR_8N1  0x03u
#define PS_MCR_DTR  0x01u
#define PS_MCR_RTS  0x02u
#define PS_MCR_OUT2 0x08u
#define PS_MCR_LOOP 0x10u
#define PS_LSR_DR   0x01u
#define PS_LSR_THRE 0x20u
/* 115200 baud from the 1.8432 MHz UART clock: divisor 1. */
static inline u16 pciserial_divisor(u32 baud){
    if(baud == 0) return 1;
    u32 d = 115200u / baud;
    if(d == 0) d = 1;
    if(d > 0xFFFFu) d = 0xFFFFu;
    return (u16)d;
}
bool pciserial_init(void);
#endif
