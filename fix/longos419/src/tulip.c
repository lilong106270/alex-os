/* tulip.c - s134 DEC 21140 Tulip, polled descriptor rings.
   Registers as a netdev external backend; when it is the only
   NIC it becomes primary and DHCP runs over it. No device is
   silent; a present device is loud, never fatal. */
#include "tulip.h"
#ifndef TULIP_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"

static u16 tu_io;
static u8 tu_mac[6] = {0x52, 0x54, 0x00, 0x13, 0x40, 0x01};
static bool tu_ready;
static u32 tu_magic;
static u32 tu_rx_idx, tu_tx_idx;

static u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static void tu_delay(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }

typedef struct {
    volatile u32 status;
    u32 control;
    u32 buffer1;
    u32 buffer2;
} tu_desc_t;

static tu_desc_t tu_rx_desc[TULIP_RING] __attribute__((aligned(16)));
static tu_desc_t tu_tx_desc[TULIP_RING] __attribute__((aligned(16)));
static u8 tu_rx_buf[TULIP_RING][TULIP_BUF] __attribute__((aligned(16)));
static u8 tu_tx_buf[TULIP_RING][TULIP_BUF] __attribute__((aligned(16)));
static u8 tu_setup[192] __attribute__((aligned(16)));

static bool tu_tx(const u8 *frame, u32 len){
    if(!tu_ready || len > 1518) return false;
    if(len < 60) len = 60;
    u32 idx = tu_tx_idx;
    tu_desc_t *d = &tu_tx_desc[idx];
    for(u32 t = 0; t < 2000000u; t++){
        if((d->status & TULIP_DESC_OWN) == 0) break;
        __asm__ volatile("pause");
    }
    if(d->status & TULIP_DESC_OWN) return false;
    for(u32 i = 0; i < len; i++) tu_tx_buf[idx][i] = frame[i];
    d->control = tulip_tx_ctl(len, idx == TULIP_RING - 1);
    d->buffer1 = (u32)(uptr)tu_tx_buf[idx];
    d->buffer2 = 0;
    __asm__ volatile("mfence" ::: "memory");
    d->status = TULIP_DESC_OWN;
    __asm__ volatile("mfence" ::: "memory");
    tu_tx_idx = (idx + 1) & (TULIP_RING - 1);
    outl((u16)(tu_io + TULIP_CSR1), 0);   /* TX poll demand */
    { static u32 tu_tx_seen;
      if(tu_tx_seen < 6){
        tu_tx_seen++;
        serial_text("[TULIP] tx len=");
        serial_hex32(len);
        serial_text(" csr5=");
        serial_hex32(inl((u16)(tu_io + TULIP_CSR5)));
        serial_text("\r\n");
      } }
    return true;
}

static void tu_rx_poll(void){
    if(!tu_ready) return;
    for(u32 guard = 0; guard < TULIP_RING; guard++){
        tu_desc_t *d = &tu_rx_desc[tu_rx_idx];
        u32 st = d->status;
        if(st & TULIP_DESC_OWN) break;
        u32 flen = tulip_rx_frame_len(st);
        { static u32 tu_rx_frames;
          if(tu_rx_frames < 6){
            tu_rx_frames++;
            serial_text("[TULIP] rxframe st=");
            serial_hex32(st);
            serial_text(" flen=");
            serial_hex32(flen);
            serial_text(" dst=");
            for(u32 k = 0; k < 6; k++)
                serial_hex32(tu_rx_buf[tu_rx_idx][k]);
            serial_text(" etype=");
            serial_hex32(((u32)tu_rx_buf[tu_rx_idx][12] << 8) |
                         tu_rx_buf[tu_rx_idx][13]);
            serial_text("\r\n");
          } }
        /* Frame length includes the 4-byte CRC. */
        if(tulip_rx_ok(st) && flen >= 18 && flen <= 1522)
            netdev_rx_deliver(tu_rx_buf[tu_rx_idx], flen - 4);
        d->control = tulip_rx_ctl(TULIP_BUF,
                                  tu_rx_idx == TULIP_RING - 1);
        d->buffer1 = (u32)(uptr)tu_rx_buf[tu_rx_idx];
        d->buffer2 = 0;
        __asm__ volatile("mfence" ::: "memory");
        d->status = TULIP_DESC_OWN;
        __asm__ volatile("mfence" ::: "memory");
        tu_rx_idx = (tu_rx_idx + 1) & (TULIP_RING - 1);
    }
    outl((u16)(tu_io + TULIP_CSR2), 0);   /* RX poll demand */
}

u32 tulip_init_all(void){
    if(tu_magic == 0x13400001u) return tu_ready ? 1 : 0;
    tu_magic = 0x13400001u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !tulip_id_match(dv->vendor, dv->device))
            continue;
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        tu_io = io;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x5));
        /* Software reset, then settle. */
        outl((u16)(tu_io + TULIP_CSR0), TULIP_CSR0_SWR);
        tu_delay(200000);
        outl((u16)(tu_io + TULIP_CSR0), 0x01A0E000u);
        outl((u16)(tu_io + TULIP_CSR7), 0);      /* poll only */
        outl((u16)(tu_io + TULIP_CSR5), 0xFFFFFFFFu);
        for(u32 k = 0; k < TULIP_RING; k++){
            tu_rx_desc[k].control =
                tulip_rx_ctl(TULIP_BUF, k == TULIP_RING - 1);
            tu_rx_desc[k].buffer1 = (u32)(uptr)tu_rx_buf[k];
            tu_rx_desc[k].buffer2 = 0;
            tu_rx_desc[k].status = TULIP_DESC_OWN;
            tu_tx_desc[k].control = 0;
            tu_tx_desc[k].buffer1 = 0;
            tu_tx_desc[k].buffer2 = 0;
            tu_tx_desc[k].status = 0;
        }
        /* Setup frame rides the first TX descriptor. */
        tulip_setup_frame(tu_setup, tu_mac);
        tu_tx_desc[0].control = tulip_setup_ctl(false);
        tu_tx_desc[0].buffer1 = (u32)(uptr)tu_setup;
        tu_tx_desc[0].buffer2 = 0;
        __asm__ volatile("mfence" ::: "memory");
        tu_tx_desc[0].status = TULIP_DESC_OWN;
        tu_rx_idx = 0;
        tu_tx_idx = 1;
        outl((u16)(tu_io + TULIP_CSR3),
             (u32)(uptr)tu_rx_desc);
        outl((u16)(tu_io + TULIP_CSR4),
             (u32)(uptr)tu_tx_desc);
        __asm__ volatile("mfence" ::: "memory");
        outl((u16)(tu_io + TULIP_CSR6), tulip_csr6_run());
        outl((u16)(tu_io + TULIP_CSR1), 0);
        outl((u16)(tu_io + TULIP_CSR2), 0);
        bool setup_done = false;
        for(u32 t = 0; t < 4000000u; t++){
            if((tu_tx_desc[0].status & TULIP_DESC_OWN) == 0){
                setup_done = true;
                break;
            }
            __asm__ volatile("pause");
        }
        serial_text("[TULIP] claim io=");
        serial_hex32(io);
        serial_text(" mac=");
        for(u32 k = 0; k < 6; k++) serial_hex32(tu_mac[k]);
        serial_text(" setup=");
        serial_hex32(setup_done ? 1 : 0);
        serial_text(" csr5=");
        serial_hex32(inl((u16)(tu_io + TULIP_CSR5)));
        serial_text(" csr6=");
        serial_hex32(inl((u16)(tu_io + TULIP_CSR6)));
        serial_text("\r\n");
        if(!setup_done){
            serial_text("[TULIP] FAIL setup frame\r\n");
            return 0;
        }
        tu_ready = true;
        serial_text("[TULIP] init (unverified on real hw)\r\n");
        if(netdev_register_external("Tulip", tu_mac,
                                     tu_tx, tu_rx_poll))
            return 1;
        return 0;
    }
    return 0;
}
#endif
