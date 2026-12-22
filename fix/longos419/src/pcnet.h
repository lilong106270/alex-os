#ifndef LONGOS_PCNET_H
#define LONGOS_PCNET_H
#include "types.h"

/* s127 AMD PCnet (Am79C970A/971/972/973, PCI 1022:2000). 32-bit
   descriptor style (BCR20 SWSTYLE=2), 16-entry TX/RX rings. */
#define PCNET_RING_LOG2 4
#define PCNET_RING      (1u << PCNET_RING_LOG2)
#define PCNET_BUF       2048

static inline bool pcnet_id_match(u16 vendor, u16 device){
    return vendor == 0x1022 && device == 0x2000;
}
/* Descriptor BCNT: bits 11:0 hold the two's complement of the byte
   count, bits 15:12 are all ones. */
static inline u16 pcnet_bcnt(u32 len){
    return (u16)(0xF000u | ((0u - len) & 0x0FFFu));
}
static inline u32 pcnet_bcnt_len(u16 bcnt){
    return (0u - (u32)(bcnt & 0x0FFFu)) & 0x0FFFu;
}
static inline u32 pcnet_ring_next(u32 idx){
    return (idx + 1) & (PCNET_RING - 1);
}
/* TX descriptor status: OWN | STP | ENP (single-buffer frame). */
#define PCNET_TX_OWN_STP_ENP 0x8300u
/* RX descriptor status: OWN only when armed for the chip. */
#define PCNET_RX_OWN         0x8000u
#define PCNET_RX_ERR         0x4000u
/* Received message length sanity: Ethernet frame incl. FCS. */
static inline bool pcnet_rx_len_ok(u32 mcnt){
    return mcnt >= 14 && mcnt <= 1518 + 4;
}
u32 pcnet_init_all(void);
#endif
