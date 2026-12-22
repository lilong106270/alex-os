/* ne2k.c - s126 NE2000/DP8390 PCI driver, polled, word-wide remote
   DMA. Registers as a netdev external backend (s100); when it is the
   only NIC it becomes primary and DHCP runs over it. */
#include "ne2k.h"
#ifndef NE2K_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"

static u16 nk_io;
static u8 nk_mac[6];
static bool nk_ready;
static u32 nk_magic;

static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

/* Page-0 register offsets */
#define R_CR    0x00
#define R_PSTART 0x01
#define R_PSTOP 0x02
#define R_BNRY  0x03
#define R_TPSR  0x04
#define R_TBCR0 0x05
#define R_TBCR1 0x06
#define R_ISR   0x07
#define R_RSAR0 0x08
#define R_RSAR1 0x09
#define R_RBCR0 0x0A
#define R_RBCR1 0x0B
#define R_RCR   0x0C
#define R_TCR   0x0D
#define R_DCR   0x0E
#define R_IMR   0x0F
#define R_DATA  0x10
#define R_RESET 0x1F
/* Page-1: PAR0..5 at 0x01..0x06, CURR 0x07, MAR0..7 0x08..0x0F */

static void nk_dma_read(u16 addr, u8 *out, u32 len){
    outb(nk_io + R_RBCR0, (u8)len);
    outb(nk_io + R_RBCR1, (u8)(len >> 8));
    outb(nk_io + R_RSAR0, (u8)addr);
    outb(nk_io + R_RSAR1, (u8)(addr >> 8));
    outb(nk_io + R_CR, 0x0A);            /* STA + remote read */
    for(u32 i = 0; i < len; i += 2){
        u16 w = inw(nk_io + R_DATA);
        out[i] = (u8)w;
        if(i + 1 < len) out[i + 1] = (u8)(w >> 8);
    }
    for(u32 t = 0; t < 100000 && !(inb(nk_io + R_ISR) & 0x40); t++)
        __asm__ volatile("pause");
    outb(nk_io + R_ISR, 0x40);           /* clear RDC */
}

static bool nk_tx(const u8 *frame, u32 len){
    if(!nk_ready || len > 1518) return false;
    u32 plen = ne2k_tx_len(len);
    for(u32 t = 0; t < 100000 && (inb(nk_io + R_CR) & 0x04); t++)
        __asm__ volatile("pause");       /* previous TXP */
    outb(nk_io + R_ISR, 0x0A);           /* clear PTX|TXE */
    outb(nk_io + R_RBCR0, (u8)plen);
    outb(nk_io + R_RBCR1, (u8)(plen >> 8));
    outb(nk_io + R_RSAR0, 0);
    outb(nk_io + R_RSAR1, NE2K_TX_PAGE);
    outb(nk_io + R_CR, 0x12);            /* STA + remote write */
    for(u32 i = 0; i < plen; i += 2){
        u16 w = i < len ? frame[i] : 0;
        if(i + 1 < len) w |= (u16)frame[i + 1] << 8;
        outw(nk_io + R_DATA, w);
    }
    for(u32 t = 0; t < 100000 && !(inb(nk_io + R_ISR) & 0x40); t++)
        __asm__ volatile("pause");
    outb(nk_io + R_ISR, 0x40);
    outb(nk_io + R_TPSR, NE2K_TX_PAGE);
    outb(nk_io + R_TBCR0, (u8)plen);
    outb(nk_io + R_TBCR1, (u8)(plen >> 8));
    outb(nk_io + R_CR, 0x26);            /* STA + TXP + abort DMA */
    for(u32 t = 0; t < 100000; t++){
        u8 isr = inb(nk_io + R_ISR);
        if(isr & 0x0A) break;            /* PTX or TXE */
        __asm__ volatile("pause");
    }
    return (inb(nk_io + R_ISR) & 0x02) != 0;
}

static void nk_rx_poll(void){
    if(!nk_ready) return;
    if(inb(nk_io + R_ISR) & 0x10){       /* OVW: ring overflow */
        outb(nk_io + R_CR, 0x21);        /* stop + abort DMA */
        outb(nk_io + R_RBCR0, 0); outb(nk_io + R_RBCR1, 0);
        outb(nk_io + R_TCR, 0x02);       /* loopback */
        outb(nk_io + R_CR, 0x22);        /* start */
        outb(nk_io + R_ISR, 0x10);
        outb(nk_io + R_TCR, 0x00);
    }
    for(u32 guard = 0; guard < 16; guard++){
        outb(nk_io + R_CR, 0x62);        /* page 1 */
        u8 curr = inb(nk_io + 0x07);
        outb(nk_io + R_CR, 0x22);        /* page 0 */
        u8 bnry = inb(nk_io + R_BNRY);
        u8 page = ne2k_ring_next(bnry);
        if(page == curr) break;          /* ring empty */
        u8 hdr[4];
        nk_dma_read((u16)(page << 8), hdr, 4);
        u32 flen = ne2k_rx_frame_len(hdr);
        if(!flen){
            /* Implausible header: resync boundary to CURR-1. */
            outb(nk_io + R_BNRY, curr == NE2K_RX_START
                 ? (u8)(NE2K_RX_STOP - 1) : (u8)(curr - 1));
            break;
        }
        static u8 buf[1520];
        u32 total = flen + 4;            /* header + frame */
        u16 addr = (u16)(page << 8);
        u32 ring_bytes = (u32)(NE2K_RX_STOP - page) << 8;
        if(total <= ring_bytes){
            nk_dma_read(addr, buf, total);
        } else {
            nk_dma_read(addr, buf, ring_bytes);
            nk_dma_read((u16)(NE2K_RX_START << 8), buf + ring_bytes,
                        total - ring_bytes);
        }
        netdev_rx_deliver(buf + 4, flen);
        outb(nk_io + R_BNRY, hdr[1] == NE2K_RX_START
             ? (u8)(NE2K_RX_STOP - 1) : (u8)(hdr[1] - 1));
    }
}

u32 ne2k_init_all(void){
    if(nk_magic == 0x12600001u) return nk_ready ? 1 : 0;
    nk_magic = 0x12600001u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ne2k_id_match(dv->vendor, dv->device)) continue;
        if(!dv->bar_is_io[0] || !dv->bars[0]) continue;
        nk_io = (u16)(dv->bars[0] & ~3ull);
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x5));
        /* Reset, then stop + abort DMA. */
        outb(nk_io + R_RESET, inb(nk_io + R_RESET));
        for(u32 t = 0; t < 100000; t++) __asm__ volatile("pause");
        outb(nk_io + R_CR, 0x21);
        outb(nk_io + R_DCR, 0x49);       /* word DMA, FIFO 8B */
        outb(nk_io + R_RBCR0, 0); outb(nk_io + R_RBCR1, 0);
        outb(nk_io + R_RCR, 0x20);       /* monitor while configuring */
        outb(nk_io + R_TCR, 0x02);       /* internal loopback */
        outb(nk_io + R_TPSR, NE2K_TX_PAGE);
        outb(nk_io + R_PSTART, NE2K_RX_START);
        outb(nk_io + R_PSTOP, NE2K_RX_STOP);
        outb(nk_io + R_BNRY, NE2K_RX_START);
        outb(nk_io + R_ISR, 0xFF);
        outb(nk_io + R_IMR, 0x00);       /* polled */
        /* MAC from PROM: word mode doubles each byte. */
        u8 prom[32];
        outb(nk_io + R_CR, 0x22);
        nk_dma_read(0, prom, 32);
        for(u32 k = 0; k < 6; k++) nk_mac[k] = prom[2 * k];
        /* Page 1: physical address, CURR, multicast accept-all. */
        outb(nk_io + R_CR, 0x61);
        for(u32 k = 0; k < 6; k++) outb(nk_io + 0x01 + k, nk_mac[k]);
        outb(nk_io + 0x07, NE2K_RX_START + 1);
        for(u32 k = 0; k < 8; k++) outb(nk_io + 0x08 + k, 0xFF);
        outb(nk_io + R_CR, 0x22);        /* page 0, start */
        outb(nk_io + R_RCR, 0x0C);       /* accept broadcast+multicast */
        outb(nk_io + R_TCR, 0x00);
        outb(nk_io + R_ISR, 0xFF);
        nk_ready = true;
        serial_text("[NE2K] init mac=");
        for(u32 k = 0; k < 6; k++) serial_hex32(nk_mac[k]);
        serial_text(" (unverified on real hw)\r\n");
        if(netdev_register_external("NE2000", nk_mac, nk_tx, nk_rx_poll))
            return 1;
        return 0;
    }
    return 0;
}
#endif
