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
/* s129 LADRF multicast hash filter: the chip indexes the 64-bit
   logical address filter with the top 6 bits of ether_crc_le
   (reflected CRC32, init all-ones, NO final xor) of the group
   MAC. Rig evidence: final-xor indexing admitted the
   unsubscribed group and rejected the subscribed ones. */
static inline u32 pcnet_ether_crc32(const u8 mac[6]){
    u32 crc = 0xFFFFFFFFu;
    for(u32 i = 0; i < 6; i++){
        crc ^= mac[i];
        for(u32 b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static inline u32 pcnet_ladrf_bit(const u8 mac[6]){
    return pcnet_ether_crc32(mac) >> 26;
}
/* LADRF bit order is LSB-first within each byte (ether_crc_le
   convention). s129 rig confusion traced to the init-block
   padr/ladrf one-byte offset, not the bit order. */
static inline void pcnet_ladrf_subscribe(u8 ladrf[8], const u8 mac[6]){
    u32 bit = pcnet_ladrf_bit(mac);
    ladrf[bit >> 3] |= (u8)(1u << (bit & 7u));
}
static inline bool pcnet_ladrf_accepts(const u8 ladrf[8], const u8 mac[6]){
    u32 bit = pcnet_ladrf_bit(mac);
    return (ladrf[bit >> 3] & (u8)(1u << (bit & 7u))) != 0;
}
static inline bool pcnet_is_multicast(const u8 mac[6]){
    return (mac[0] & 1u) != 0 &&
           !(mac[0] == 0xFF && mac[1] == 0xFF && mac[2] == 0xFF &&
             mac[3] == 0xFF && mac[4] == 0xFF && mac[5] == 0xFF);
}
u32 pcnet_init_all(void);
#endif
