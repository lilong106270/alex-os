/* ne2k_isa.c - s149 ISA NE2000/DP8390 driver, polled,
   word-wide remote DMA. Probes the jumpered io bases,
   registers as a netdev external backend; when it is
   the only NIC it becomes primary and DHCP runs over
   it. Real ISA card unverified, stated. */
#include "ne2k_isa.h"
#ifndef NE2K_ISA_HOST_TEST
#include "net.h"
#include "serial.h"

static u16 ni_io;
static u8 ni_mac[6];
static bool ni_ready;
static u32 ni_magic;

static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }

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

static void ni_dma_read(u16 addr, u8 *out, u32 len){
    outb(ni_io + R_RBCR0, (u8)len);
    outb(ni_io + R_RBCR1, (u8)(len >> 8));
    outb(ni_io + R_RSAR0, (u8)addr);
    outb(ni_io + R_RSAR1, (u8)(addr >> 8));
    outb(ni_io + R_CR, 0x0A);            /* STA + remote read */
    for(u32 i = 0; i < len; i++)
        out[i] = inb(ni_io + R_DATA);   /* ISA 8-bit DMA */
    for(u32 t = 0; t < 100000 && !(inb(ni_io + R_ISR) & 0x40); t++)
        __asm__ volatile("pause");
    outb(ni_io + R_ISR, 0x40);           /* clear RDC */
}

static bool ni_tx(const u8 *frame, u32 len){
    if(!ni_ready || len > 1518) return false;
    u32 plen = ne2k_tx_len(len);
    for(u32 t = 0; t < 100000 && (inb(ni_io + R_CR) & 0x04); t++)
        __asm__ volatile("pause");       /* previous TXP */
    outb(ni_io + R_ISR, 0x0A);           /* clear PTX|TXE */
    outb(ni_io + R_RBCR0, (u8)plen);
    outb(ni_io + R_RBCR1, (u8)(plen >> 8));
    outb(ni_io + R_RSAR0, 0);
    outb(ni_io + R_RSAR1, NE2K_TX_PAGE);
    outb(ni_io + R_CR, 0x12);            /* STA + remote write */
    for(u32 i = 0; i < plen; i++)
        outb(ni_io + R_DATA, i < len ? frame[i] : 0);
    for(u32 t = 0; t < 100000 && !(inb(ni_io + R_ISR) & 0x40); t++)
        __asm__ volatile("pause");
    outb(ni_io + R_ISR, 0x40);
    outb(ni_io + R_TPSR, NE2K_TX_PAGE);
    outb(ni_io + R_TBCR0, (u8)plen);
    outb(ni_io + R_TBCR1, (u8)(plen >> 8));
    outb(ni_io + R_CR, 0x26);            /* STA + TXP + abort DMA */
    for(u32 t = 0; t < 100000; t++){
        u8 isr = inb(ni_io + R_ISR);
        if(isr & 0x0A) break;            /* PTX or TXE */
        __asm__ volatile("pause");
    }
    return (inb(ni_io + R_ISR) & 0x02) != 0;
}

static void ni_rx_poll(void){
    if(!ni_ready) return;
    if(inb(ni_io + R_ISR) & 0x10){       /* OVW: ring overflow */
        outb(ni_io + R_CR, 0x21);        /* stop + abort DMA */
        outb(ni_io + R_RBCR0, 0); outb(ni_io + R_RBCR1, 0);
        outb(ni_io + R_TCR, 0x02);       /* loopback */
        outb(ni_io + R_CR, 0x22);        /* start */
        outb(ni_io + R_ISR, 0x10);
        outb(ni_io + R_TCR, 0x00);
    }
    for(u32 guard = 0; guard < 16; guard++){
        outb(ni_io + R_CR, 0x62);        /* page 1 */
        u8 curr = inb(ni_io + 0x07);
        outb(ni_io + R_CR, 0x22);        /* page 0 */
        u8 bnry = inb(ni_io + R_BNRY);
        u8 page = ne2k_ring_next(bnry);
        if(page == curr) break;          /* ring empty */
        u8 hdr[4];
        ni_dma_read((u16)(page << 8), hdr, 4);
        u32 flen = ne2k_rx_frame_len(hdr);
        if(!flen){
            /* Implausible header: resync boundary to CURR-1. */
            outb(ni_io + R_BNRY, curr == NE2K_RX_START
                 ? (u8)(NE2K_RX_STOP - 1) : (u8)(curr - 1));
            break;
        }
        static u8 buf[1520];
        u32 total = flen + 4;            /* header + frame */
        u16 addr = (u16)(page << 8);
        u32 ring_bytes = (u32)(NE2K_RX_STOP - page) << 8;
        if(total <= ring_bytes){
            ni_dma_read(addr, buf, total);
        } else {
            ni_dma_read(addr, buf, ring_bytes);
            ni_dma_read((u16)(NE2K_RX_START << 8), buf + ring_bytes,
                        total - ring_bytes);
        }
        netdev_rx_deliver(buf + 4, flen);
        outb(ni_io + R_BNRY, hdr[1] == NE2K_RX_START
             ? (u8)(NE2K_RX_STOP - 1) : (u8)(hdr[1] - 1));
    }
}

bool ne2k_isa_init(void){
    if(ni_magic == 0x14900001u) return ni_ready;
    ni_magic = 0x14900001u;
    ni_ready = false;   /* .bss not guaranteed zeroed */
    for(u32 b = 0; b < 4; b++){
        u16 io = ne2k_isa_base(b);
        /* Presence gate: CR stop+abort reads back 0x21
           on a DP8390, 0xFF on a floating bus. */
        outb(io + R_CR, 0x21);
        if(!ne2k_isa_cr_present(inb(io + R_CR))) continue;
        ni_io = io;
        /* Reset, then stop + abort DMA. */
        outb(ni_io + R_RESET, inb(ni_io + R_RESET));
        for(u32 t = 0; t < 100000; t++) __asm__ volatile("pause");
        outb(ni_io + R_CR, 0x21);
        outb(ni_io + R_DCR, 0x48);       /* byte DMA, FIFO 8B */
        outb(ni_io + R_RBCR0, 0); outb(ni_io + R_RBCR1, 0);
        outb(ni_io + R_RCR, 0x20);       /* monitor while configuring */
        outb(ni_io + R_TCR, 0x02);       /* internal loopback */
        outb(ni_io + R_TPSR, NE2K_TX_PAGE);
        outb(ni_io + R_PSTART, NE2K_RX_START);
        outb(ni_io + R_PSTOP, NE2K_RX_STOP);
        outb(ni_io + R_BNRY, NE2K_RX_START);
        outb(ni_io + R_ISR, 0xFF);
        outb(ni_io + R_IMR, 0x00);       /* polled */
        /* MAC from PROM: word mode doubles each byte. */
        u8 prom[32];
        outb(ni_io + R_CR, 0x22);
        ni_dma_read(0, prom, 32);
        for(u32 k = 0; k < 6; k++) ni_mac[k] = prom[2 * k]; /* PROM byte-doubled in card memory */
        if(!ne2k_isa_mac_ok(ni_mac)){
            serial_text("[NE2K-ISA] diag base=");
            serial_hex32(io);
            serial_text(" prom:");
            for(u32 k = 0; k < 16; k++){
                serial_text(" ");
                serial_hex32(prom[2 * k]);
            }
            serial_text(" FAIL mac\r\n");
            continue;
        }
        /* Page 1: physical address, CURR, multicast accept-all. */
        outb(ni_io + R_CR, 0x61);
        for(u32 k = 0; k < 6; k++) outb(ni_io + 0x01 + k, ni_mac[k]);
        outb(ni_io + 0x07, NE2K_RX_START + 1);
        for(u32 k = 0; k < 8; k++) outb(ni_io + 0x08 + k, 0xFF);
        outb(ni_io + R_CR, 0x22);        /* page 0, start */
        outb(ni_io + R_RCR, 0x1C);       /* promiscuous+broadcast+multicast */
        outb(ni_io + R_TCR, 0x00);
        outb(ni_io + R_ISR, 0xFF);
        ni_ready = true;
        serial_text("[NE2K-ISA] regs cr=");
        serial_hex32(inb(ni_io + R_CR));
        serial_text(" isr=");
        serial_hex32(inb(ni_io + R_ISR));
        serial_text(" bnry=");
        serial_hex32(inb(ni_io + R_BNRY));
        serial_text(" pstart=");
        serial_hex32(inb(ni_io + R_PSTART));
        serial_text(" pstop=");
        serial_hex32(inb(ni_io + R_PSTOP));
        outb(ni_io + R_CR, 0x62);
        serial_text(" curr=");
        serial_hex32(inb(ni_io + 0x07));
        serial_text(" par0=");
        serial_hex32(inb(ni_io + 0x01));
        outb(ni_io + R_CR, 0x22);
        serial_text("\r\n");
        serial_text("[NE2K-ISA] init base=");
        serial_hex32(io);
        serial_text(" mac=");
        for(u32 k = 0; k < 6; k++) serial_hex32(ni_mac[k]);
        serial_text(" PASS (unverified on real hw)\r\n");
        netdev_register_external("NE2000-ISA", ni_mac, ni_tx, ni_rx_poll);
        return true;
    }
    return false;   /* absent: silent */
}
#endif
