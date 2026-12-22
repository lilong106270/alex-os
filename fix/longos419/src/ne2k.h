#ifndef LONGOS_NE2K_H
#define LONGOS_NE2K_H
#include "types.h"

/* s126 NE2000 / DP8390 (PCI 10ec:8029 and clones). On-card buffer
   pages are 256 B: TX page 0x40, RX ring 0x46..0x80. */
#define NE2K_TX_PAGE    0x40
#define NE2K_RX_START   0x46
#define NE2K_RX_STOP    0x80

static inline bool ne2k_id_match(u16 vendor, u16 device){
    if(vendor == 0x10EC && device == 0x8029) return true;  /* RTL8029 */
    if(vendor == 0x1050 && device == 0x0940) return true;  /* Winbond */
    if(vendor == 0x11F6 && device == 0x1401) return true;  /* Compex */
    if(vendor == 0x8E2E && device == 0x3000) return true;  /* KTI */
    if(vendor == 0x4A14 && device == 0x5000) return true;  /* NetVin */
    if(vendor == 0x12D8 && device == 0x8029) return true;  /* D-Link */
    return false;
}
/* Next ring page after `page`, wrapping inside the RX ring. */
static inline u8 ne2k_ring_next(u8 page){
    u8 n = (u8)(page + 1);
    return n >= NE2K_RX_STOP ? (u8)NE2K_RX_START : n;
}
/* DP8390 receive header: status, next page, length le16. Real
   hardware length covers header(4) + frame + CRC(4); the QEMU model
   stores header + frame only (s126: subtracting 8 truncated the UDP
   tail and DHCP offers failed checksum). Deliver length - 4: on
   real hardware that leaves the CRC as trailing bytes, which the
   stack tolerates via the IP total length. Returns frame length,
   or 0 when the header is implausible. */
static inline u32 ne2k_rx_frame_len(const u8 hdr[4]){
    u32 len = hdr[2] | ((u32)hdr[3] << 8);
    if(len < 4 + 14 || len > 4 + 1518 + 4) return 0;
    if(hdr[1] < NE2K_RX_START || hdr[1] >= NE2K_RX_STOP) return 0;
    return len - 4;
}
/* Transmit length padded to the Ethernet minimum. */
static inline u32 ne2k_tx_len(u32 len){ return len < 60 ? 60 : len; }
u32 ne2k_init_all(void);
#endif
