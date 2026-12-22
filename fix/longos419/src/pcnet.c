/* pcnet.c - s127 AMD PCnet PCI driver, polled, 16-bit register IO
   with 32-bit descriptor style. Registers as a netdev external
   backend (s100); when it is the only NIC it becomes primary and
   DHCP runs over it. Clean implementation from the Am79C970A
   register/descriptor layout. */
#include "pcnet.h"
#ifndef PCNET_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"

static u16 pn_io;
static u8 pn_mac[6];
static bool pn_ready;
static u32 pn_magic;
static u32 pn_tx_idx, pn_rx_idx;
static u32 pn_mcast_rx;

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

/* 16-bit IO register offsets */
#define PN_RDP   0x10
#define PN_RAP   0x12
#define PN_RESET 0x14
#define PN_BDP   0x16
/* CSR0 bits */
#define CSR0_INIT 0x0001
#define CSR0_STRT 0x0002
#define CSR0_STOP 0x0004
#define CSR0_TDMD 0x0008
#define CSR0_IDON 0x0100
#define CSR0_TINT 0x0200
#define CSR0_RINT 0x0400

typedef struct {
    u32 addr;
    u16 bcnt;
    u16 status;
    u32 misc;       /* TX: error/misc; RX: message byte count */
    u32 reserved;
} pn_desc_t;

typedef struct {
    u16 mode;
    u8 tlen_rlen;
    u8 reserved;
    u8 padr[6];          /* @4 */
    u16 reserved2;
    u8 ladrf[8];         /* @12 */
    u32 rdra;            /* @20 */
    u32 tdra;            /* @24 */
} pn_init_t;   /* s129: padr/ladrf shifted one byte vs the s127
                 layout; broadcast RX worked but unicast/mcast
                 address matching never did (rig evidence). */

static pn_init_t pn_init __attribute__((aligned(16)));
static pn_desc_t pn_txr[PCNET_RING] __attribute__((aligned(16)));
static pn_desc_t pn_rxr[PCNET_RING] __attribute__((aligned(16)));
static u8 pn_txbuf[PCNET_RING][PCNET_BUF] __attribute__((aligned(16)));
static u8 pn_rxbuf[PCNET_RING][PCNET_BUF] __attribute__((aligned(16)));

static u16 pn_csr_read(u16 reg){
    outw(pn_io + PN_RAP, reg);
    return inw(pn_io + PN_RDP);
}
static void pn_csr_write(u16 reg, u16 v){
    outw(pn_io + PN_RAP, reg);
    outw(pn_io + PN_RDP, v);
}
static void pn_bcr_write(u16 reg, u16 v){
    outw(pn_io + PN_RAP, reg);
    outw(pn_io + PN_BDP, v);
}

static bool pn_tx(const u8 *frame, u32 len){
    if(!pn_ready || len > 1518) return false;
    u32 orig = len;
    if(len < 60) len = 60;
    u32 idx = pn_tx_idx;
    if(pn_txr[idx].status & 0x8000) return false;   /* still chip-owned */
    for(u32 i = 0; i < len; i++) pn_txbuf[idx][i] = i < orig ? frame[i] : 0;
    pn_txr[idx].addr = (u32)(uptr)pn_txbuf[idx];
    pn_txr[idx].bcnt = pcnet_bcnt(len);
    pn_txr[idx].misc = 0;
    pn_txr[idx].reserved = 0;
    __asm__ volatile("mfence" ::: "memory");
    pn_txr[idx].status = PCNET_TX_OWN_STP_ENP;
    __asm__ volatile("mfence" ::: "memory");
    pn_tx_idx = pcnet_ring_next(idx);
    pn_csr_write(0, CSR0_TDMD);
    for(u32 t = 0; t < 200000; t++){
        if(!(pn_txr[idx].status & 0x8000)) break;
        __asm__ volatile("pause");
    }
    return !(pn_txr[idx].status & 0x8000);
}

static void pn_rx_poll(void){
    if(!pn_ready) return;
    for(u32 guard = 0; guard < PCNET_RING; guard++){
        u32 idx = pn_rx_idx;
        u16 st = pn_rxr[idx].status;
        if(st & 0x8000) break;                      /* chip still owns */
        u32 mcnt = pn_rxr[idx].misc & 0x0FFF;
        if(!(st & PCNET_RX_ERR) && pcnet_rx_len_ok(mcnt)){
            /* s129: count multicast arrivals (LADRF evidence);
               print only the first few so LAN chatter cannot
               flood the serial log. */
            { static u32 pn_rx_seen;
              if(pn_rx_seen < 16){
                pn_rx_seen++;
                serial_text("[PCNET] RX dst_last=");
                serial_hex32(pn_rxbuf[idx][5]);
                serial_text(" etype=");
                serial_hex32(((u32)pn_rxbuf[idx][12] << 8) | pn_rxbuf[idx][13]);
                serial_text("\r\n");
              } }
            if(pcnet_is_multicast(pn_rxbuf[idx])){
                pn_mcast_rx++;
                if(pn_mcast_rx <= 8){
                    serial_text("[PCNET] MCAST dst_last=");
                    serial_hex32(pn_rxbuf[idx][5]);
                    serial_text(" count="); serial_hex32(pn_mcast_rx);
                    serial_text("\r\n");
                }
            }
            /* MCNT includes the 4-byte FCS on real hardware; the
               stack tolerates trailing bytes via IP total length. */
            netdev_rx_deliver(pn_rxbuf[idx], mcnt);
        }
        pn_rxr[idx].addr = (u32)(uptr)pn_rxbuf[idx];
        pn_rxr[idx].bcnt = pcnet_bcnt(PCNET_BUF);
        pn_rxr[idx].misc = 0;
        __asm__ volatile("mfence" ::: "memory");
        pn_rxr[idx].status = PCNET_RX_OWN;
        pn_rx_idx = pcnet_ring_next(idx);
    }
    /* Acknowledge RINT/TINT so status does not latch. */
    u16 csr0 = pn_csr_read(0);
    if(csr0 & (CSR0_RINT | CSR0_TINT))
        pn_csr_write(0, (u16)(csr0 & (CSR0_RINT | CSR0_TINT)));
}

u32 pcnet_init_all(void){
    if(pn_magic == 0x12700001u) return pn_ready ? 1 : 0;
    pn_magic = 0x12700001u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pcnet_id_match(dv->vendor, dv->device)) continue;
        if(!dv->bar_is_io[0] || !dv->bars[0]) continue;
        pn_io = (u16)(dv->bars[0] & ~3ull);
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x5));
        for(u32 k = 0; k < 6; k++) pn_mac[k] = inb(pn_io + k);
        /* Reset, then STOP. */
        (void)inw(pn_io + PN_RESET);
        for(u32 t = 0; t < 100000; t++) __asm__ volatile("pause");
        pn_csr_write(0, CSR0_STOP);
        /* 32-bit descriptor style, keep 16-bit register IO. */
        pn_bcr_write(20, 2);
        pn_bcr_write(2, 2);                          /* ASEL: auto media */
        /* Init block + rings. */
        pn_init.mode = 0;
        pn_init.tlen_rlen = (u8)((PCNET_RING_LOG2 << 4) | PCNET_RING_LOG2);
        /* .bss is not zeroed on this boot chain: every init-block
           byte must be written explicitly. reserved doubles as
           the second ring-length byte in some layouts. */
        pn_init.reserved = pn_init.tlen_rlen;
        pn_init.reserved2 = 0;
        for(u32 k = 0; k < 6; k++) pn_init.padr[k] = pn_mac[k];
        /* s129: LADRF hash filter, subscribe all-hosts + mDNS +
           IPv6 all-nodes instead of accepting every group. */
        for(u32 k = 0; k < 8; k++) pn_init.ladrf[k] = 0;
        { static const u8 g1[6] = {0x01,0x00,0x5E,0x00,0x00,0x01};
          static const u8 g2[6] = {0x01,0x00,0x5E,0x00,0x00,0xFB};
          static const u8 g3[6] = {0x33,0x33,0x00,0x00,0x00,0x01};
          pcnet_ladrf_subscribe(pn_init.ladrf, g1);
          pcnet_ladrf_subscribe(pn_init.ladrf, g2);
          pcnet_ladrf_subscribe(pn_init.ladrf, g3); }
        pn_init.rdra = (u32)(uptr)pn_rxr;
        pn_init.tdra = (u32)(uptr)pn_txr;
        for(u32 k = 0; k < PCNET_RING; k++){
            pn_txr[k].addr = (u32)(uptr)pn_txbuf[k];
            pn_txr[k].bcnt = pcnet_bcnt(60);
            pn_txr[k].status = 0;
            pn_txr[k].misc = 0; pn_txr[k].reserved = 0;
            pn_rxr[k].addr = (u32)(uptr)pn_rxbuf[k];
            pn_rxr[k].bcnt = pcnet_bcnt(PCNET_BUF);
            pn_rxr[k].status = PCNET_RX_OWN;
            pn_rxr[k].misc = 0; pn_rxr[k].reserved = 0;
        }
        pn_tx_idx = 0; pn_rx_idx = 0;
        u32 ia = (u32)(uptr)&pn_init;
        pn_csr_write(1, (u16)ia);
        pn_csr_write(2, (u16)(ia >> 16));
        pn_csr_write(3, 0);                          /* polled, no IRQ mask games */
        pn_csr_write(4, 0x0915);                     /* APAD_XMT etc. */
        pn_csr_write(15, 0);                         /* mode: normal */
        pn_csr_write(0, CSR0_INIT);
        bool idon = false;
        for(u32 t = 0; t < 1000000; t++){
            if(pn_csr_read(0) & CSR0_IDON){ idon = true; break; }
            __asm__ volatile("pause");
        }
        if(!idon){
            serial_text("[PCNET] FAIL no IDON\r\n");
            return 0;
        }
        pn_csr_write(0, (u16)(CSR0_STRT | CSR0_IDON));
        pn_ready = true;
        serial_text("[PCNET] csr8-11=");
        for(u32 k = 8; k < 12; k++) serial_hex32(pn_csr_read((u16)k));
        serial_text("\r\n");
        serial_text("[PCNET] ladrf=");
        for(u32 k = 0; k < 8; k++) serial_hex32(pn_init.ladrf[k]);
        serial_text("\r\n");
        serial_text("[PCNET] init mac=");
        for(u32 k = 0; k < 6; k++) serial_hex32(pn_mac[k]);
        serial_text(" csr0="); serial_hex32(pn_csr_read(0));
        serial_text(" ia="); serial_hex32(ia);
        serial_text(" (unverified on real hw)\r\n");
        if(netdev_register_external("PCnet", pn_mac, pn_tx, pn_rx_poll))
            return 1;
        return 0;
    }
    return 0;
}
#endif
