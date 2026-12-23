/* eepro100.c - s133 Intel 8255x PRO/100, polled CU/RU.
   Registers as a netdev external backend; when it is the only
   NIC it becomes primary and DHCP runs over it. No device is
   silent; a present device is loud, never fatal. */
#include "eepro100.h"
#ifndef EEPRO100_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"

static u16 ee_io;
static u8 ee_mac[6];
static bool ee_ready;
static u32 ee_magic;
static u32 ee_rx_idx;

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static void ee_delay(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }

#define EE_SCB_STATUS 0x00
#define EE_SCB_CMD    0x02
#define EE_SCB_PTR    0x04
#define EE_PORT       0x08
#define EE_EEPROM     0x0E
#define EE_EE_SK 0x0001u
#define EE_EE_CS 0x0002u
#define EE_EE_DI 0x0004u
#define EE_EE_DO 0x0008u

typedef struct {
    u16 status;
    u16 command;
    u32 link;
    u32 tbd_addr;
    u16 byte_count;
    u8 threshold;
    u8 tbd_count;
    u8 data[EEPRO100_BUF];
} ee_cb_t;

typedef struct {
    u16 status;
    u16 command;
    u32 link;
    u32 reserved;
    u16 actual_count;
    u16 size;
    u8 data[EEPRO100_BUF];
} ee_rfd_t;

static ee_cb_t ee_cb __attribute__((aligned(16)));
static ee_rfd_t ee_rfd[EEPRO100_RING] __attribute__((aligned(16)));

/* Wait until the SCB command byte is accepted (reads back 0). */
static bool ee_scb_wait(void){
    for(u32 t = 0; t < 1000000u; t++){
        if((inw((u16)(ee_io + EE_SCB_CMD)) & 0x00FFu) == 0)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}
static bool ee_scb_cmd(u16 cmd, u32 ptr){
    if(!ee_scb_wait()) return false;
    outl((u16)(ee_io + EE_SCB_PTR), ptr);
    outw((u16)(ee_io + EE_SCB_CMD), cmd);
    return ee_scb_wait();
}

/* Microwire EEPROM word read (64-word part, 6-bit address). */
static u16 ee_eeprom_read(u32 addr){
    u32 cmd = eepro100_eeprom_cmd(addr);
    outw((u16)(ee_io + EE_EEPROM), EE_EE_CS);
    ee_delay(50);
    for(int b = 8; b >= 0; b--){
        u16 v = (u16)(EE_EE_CS | (((cmd >> b) & 1u) ? EE_EE_DI : 0));
        outw((u16)(ee_io + EE_EEPROM), v);
        ee_delay(50);
        outw((u16)(ee_io + EE_EEPROM), (u16)(v | EE_EE_SK));
        ee_delay(50);
        outw((u16)(ee_io + EE_EEPROM), v);
        ee_delay(50);
    }
    u16 data = 0;
    for(int b = 15; b >= 0; b--){
        outw((u16)(ee_io + EE_EEPROM), (u16)(EE_EE_CS | EE_EE_SK));
        ee_delay(50);
        if(inw((u16)(ee_io + EE_EEPROM)) & EE_EE_DO)
            data |= (u16)(1u << b);
        outw((u16)(ee_io + EE_EEPROM), EE_EE_CS);
        ee_delay(50);
    }
    outw((u16)(ee_io + EE_EEPROM), 0);
    ee_delay(50);
    return data;
}

/* Run one command block through the CU and wait for C+OK. */
static bool ee_run_cb(u16 command, const u8 *params, u32 plen){
    ee_cb.status = 0;
    ee_cb.command = command;
    ee_cb.link = (u32)(uptr)&ee_cb;
    u8 *dst = (u8 *)&ee_cb.tbd_addr;
    for(u32 i = 0; i < plen; i++) dst[i] = params[i];
    __asm__ volatile("mfence" ::: "memory");
    if(!ee_scb_cmd(EE_SCB_CU_START, (u32)(uptr)&ee_cb))
        return false;
    for(u32 t = 0; t < 2000000u; t++){
        if(eepro100_cb_done(ee_cb.status))
            return eepro100_cb_ok(ee_cb.status);
        __asm__ volatile("pause");
    }
    return false;
}

static bool ee_tx(const u8 *frame, u32 len){
    if(!ee_ready || len > 1518) return false;
    if(len < 60) len = 60;
    ee_cb.status = 0;
    ee_cb.command = EE_CB_TX;
    ee_cb.link = (u32)(uptr)&ee_cb;
    ee_cb.tbd_addr = 0xFFFFFFFFu;      /* simplified mode */
    ee_cb.byte_count = eepro100_tx_count(len);
    ee_cb.threshold = 0xE0;
    ee_cb.tbd_count = 0;
    for(u32 i = 0; i < len; i++)
        ee_cb.data[i] = i < 1518 ? frame[i] : 0;
    __asm__ volatile("mfence" ::: "memory");
    if(!ee_scb_cmd(EE_SCB_CU_START, (u32)(uptr)&ee_cb))
        return false;
    bool ok = false;
    for(u32 t = 0; t < 2000000u; t++){
        if(eepro100_cb_done(ee_cb.status)){
            ok = eepro100_cb_ok(ee_cb.status);
            break;
        }
        __asm__ volatile("pause");
    }
    { static u32 ee_tx_seen;
      if(ee_tx_seen < 6){
        ee_tx_seen++;
        serial_text("[EEPRO100] tx len=");
        serial_hex32(len);
        serial_text(" st=");
        serial_hex32(ee_cb.status);
        serial_text(" scb=");
        serial_hex32(inw((u16)(ee_io + EE_SCB_STATUS)));
        serial_text("\r\n");
      } }
    return ok;
}

static void ee_rx_poll(void){
    if(!ee_ready) return;
    for(u32 guard = 0; guard < EEPRO100_RING; guard++){
        ee_rfd_t *r = &ee_rfd[ee_rx_idx];
        if(!eepro100_cb_done(r->status)) break;
        u32 len = eepro100_rfd_len(r->actual_count);
        { static u32 ee_rx_frames;
          if(ee_rx_frames < 6){
            ee_rx_frames++;
            serial_text("[EEPRO100] rxframe st=");
            serial_hex32(r->status);
            serial_text(" cnt=");
            serial_hex32(r->actual_count);
            serial_text(" dst=");
            for(u32 k = 0; k < 6; k++) serial_hex32(r->data[k]);
            serial_text(" etype=");
            serial_hex32(((u32)r->data[12] << 8) | r->data[13]);
            serial_text("\r\n");
          } }
        /* QEMU leaves EOF/F clear in actual_count (rig:
           cnt=0x024e pure count); C+OK+length is the proof. */
        if(eepro100_cb_ok(r->status) &&
           eepro100_rx_len_ok(len))
            netdev_rx_deliver(r->data, len);
        /* Rearm this RFD and move on. */
        r->status = 0;
        r->actual_count = 0;
        r->size = EEPRO100_BUF;
        __asm__ volatile("mfence" ::: "memory");
        ee_rx_idx = (ee_rx_idx + 1) & (EEPRO100_RING - 1);
    }
    /* If the RU stopped (no resources / suspended), resume it
       at the current RFD. */
    { static u32 ee_rx_seen;
      if(ee_rx_seen < 6){
        ee_rx_seen++;
        serial_text("[EEPRO100] rxpoll idx=");
        serial_hex32(ee_rx_idx);
        serial_text(" rfd_st=");
        serial_hex32(ee_rfd[ee_rx_idx].status);
        serial_text(" cnt=");
        serial_hex32(ee_rfd[ee_rx_idx].actual_count);
        serial_text(" scb=");
        serial_hex32(inw((u16)(ee_io + EE_SCB_STATUS)));
        serial_text("\r\n");
      } }
    u16 st = inw((u16)(ee_io + EE_SCB_STATUS));
    if((st & EE_SCB_RU_MASK) != EE_SCB_RU_READY){
        outw((u16)(ee_io + EE_SCB_STATUS),
             (u16)(st & 0xF000u));     /* ack STAT bits */
        ee_scb_cmd(EE_SCB_RU_RESUME, 0);
    }
}

u32 eepro100_init_all(void){
    if(ee_magic == 0x13300001u) return ee_ready ? 1 : 0;
    ee_magic = 0x13300001u;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !eepro100_id_match(dv->vendor, dv->device))
            continue;
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        ee_io = io;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x5));
        /* Software reset via PORT, then settle. */
        outl((u16)(ee_io + EE_PORT), 0);
        ee_delay(200000);
        for(u32 w = 0; w < 3; w++){
            u16 v = ee_eeprom_read(w);
            ee_mac[w * 2] = (u8)v;
            ee_mac[w * 2 + 1] = (u8)(v >> 8);
        }
        serial_text("[EEPRO100] claim io=");
        serial_hex32(io);
        serial_text(" mac=");
        for(u32 k = 0; k < 6; k++) serial_hex32(ee_mac[k]);
        serial_text("\r\n");
        if(!ee_scb_cmd(EE_SCB_CU_LOAD_BASE, 0) ||
           !ee_scb_cmd(EE_SCB_RU_LOAD_BASE, 0)){
            serial_text("[EEPRO100] FAIL load base\r\n");
            return 0;
        }
        static const u8 config[22] = {
            0x16,0x08,0x00,0x00,0x00,0x00,0x32,0x03,
            0x01,0x00,0x2E,0x00,0x60,0x00,0xF2,0x48,
            0x00,0x40,0xF2,0x80,0x3F,0x05
        };
        if(!ee_run_cb(EE_CB_CONFIGURE, config, 22)){
            serial_text("[EEPRO100] FAIL configure st=");
            serial_hex32(ee_cb.status);
            serial_text("\r\n");
            return 0;
        }
        if(!ee_run_cb(EE_CB_IA_SETUP, ee_mac, 6)){
            serial_text("[EEPRO100] FAIL ia setup st=");
            serial_hex32(ee_cb.status);
            serial_text("\r\n");
            return 0;
        }
        for(u32 k = 0; k < EEPRO100_RING; k++){
            ee_rfd[k].status = 0;
            ee_rfd[k].command = 0;
            ee_rfd[k].link = (u32)(uptr)
                &ee_rfd[(k + 1) & (EEPRO100_RING - 1)];
            ee_rfd[k].reserved = 0xFFFFFFFFu;
            ee_rfd[k].actual_count = 0;
            ee_rfd[k].size = EEPRO100_BUF;
        }
        ee_rx_idx = 0;
        __asm__ volatile("mfence" ::: "memory");
        if(!ee_scb_cmd(EE_SCB_RU_START, (u32)(uptr)&ee_rfd[0])){
            serial_text("[EEPRO100] FAIL ru start\r\n");
            return 0;
        }
        ee_ready = true;
        serial_text("[EEPRO100] init scb=");
        serial_hex32(inw((u16)(ee_io + EE_SCB_STATUS)));
        serial_text(" (unverified on real hw)\r\n");
        if(netdev_register_external("EEPro100", ee_mac,
                                     ee_tx, ee_rx_poll))
            return 1;
        return 0;
    }
    return 0;
}
#endif
