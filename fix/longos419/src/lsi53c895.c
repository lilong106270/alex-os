/* lsi53c895.c - s138 LSI53C895A SCRIPTS HBA, polled.
   One SCRIPTS program per command: SELECT ATN, MSG_OUT
   identify, CMD, DATA, STATUS, MSG_IN, INT. Completion via
   ISTAT DIP + DSTAT SIR, DSPS carries the INT code.
   INQUIRY/CAPACITY/READ(10) selftest, registers 512B block
   device. No device silent; present device loud, never fatal. */
#include "lsi53c895.h"
#ifndef LSI53C895_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static uptr lsi_mmio;
static u16 lsi_io;
static u64 lsi_sectors;
static u32 lsi_script[64] __attribute__((aligned(16)));
static u8 lsi_cdb[16] __attribute__((aligned(16)));
static u8 lsi_msg[8] __attribute__((aligned(16)));
static u8 lsi_status[8] __attribute__((aligned(16)));
static u8 lsi_data[4096] __attribute__((aligned(16)));

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 lsi_rd8(u32 r){
    if(lsi_mmio) return *(volatile u8 *)(lsi_mmio + r);
    return inb((u16)(lsi_io + r));
}
static void lsi_wr8(u32 r, u8 v){
    if(lsi_mmio) *(volatile u8 *)(lsi_mmio + r) = v;
    else outb((u16)(lsi_io + r), v);
}
static u32 lsi_rd32(u32 r){
    if(lsi_mmio) return *(volatile u32 *)(lsi_mmio + r);
    u32 v = 0;
    for(u32 k = 0; k < 4; k++)
        v |= (u32)inb((u16)(lsi_io + r + k)) << (8 * k);
    return v;
}
static void lsi_wr32(u32 r, u32 v){
    if(lsi_mmio){ *(volatile u32 *)(lsi_mmio + r) = v; return; }
    for(u32 k = 0; k < 4; k++)
        outb((u16)(lsi_io + r + k), (u8)(v >> (8 * k)));
}
static void lsi_delay(u32 n){
    for(u32 i = 0; i < n; i++) __asm__ volatile("pause");
}
static void lsi_diag(const char *tag){
    serial_text("[LSI53C895] "); serial_text(tag);
    serial_text(" istat="); serial_hex32(lsi_rd8(L895_ISTAT));
    serial_text(" dstat="); serial_hex32(lsi_rd8(L895_DSTAT));
    serial_text(" sstat0="); serial_hex32(lsi_rd8(L895_SSTAT0));
    serial_text(" dsp="); serial_hex32(lsi_rd32(L895_DSP));
    serial_text(" dsps="); serial_hex32(lsi_rd32(L895_DSPS));
    serial_text(" data="); serial_hex32(lsi_data[0]);
    serial_hex32(lsi_data[1]); serial_hex32(lsi_data[2]);
    serial_hex32(lsi_data[3]); serial_hex32(lsi_data[4]);
    serial_text(" stat="); serial_hex32(lsi_status[0]);
    serial_text(" msg="); serial_hex32(lsi_msg[7]);
    serial_text("\r\n");
}

/* Run one SCSI command via SCRIPTS. Returns 0 on INT done
   code, -1 otherwise. */
static long lsi_cmd(const u8 *cdb, u32 cdb_len, u8 *data,
                    u32 data_len, bool dir_in, u8 *scsi_status){
    *scsi_status = 0xFF;
    lsi_wr8(L895_ISTAT, L895_ISTAT_SRST);
    lsi_delay(20000);
    lsi_wr8(L895_ISTAT, 0);
    lsi_delay(20000);
    (void)lsi_rd8(L895_DSTAT);
    (void)lsi_rd8(L895_SSTAT0);
    lsi_wr8(L895_SCNTL0, 0xC0);
    lsi_wr8(L895_SCNTL1, 0);
    lsi_wr8(L895_SCNTL2, 0);
    lsi_wr8(L895_SCNTL3, 0x05);
    lsi_wr8(L895_SCID, 0x47);
    lsi_wr8(L895_SXFER, 0x0F);
    lsi_wr8(L895_DMODE, 0xC0);
    lsi_wr8(L895_DIEN, 0xFF);
    lsi_wr8(L895_DCNTL, 0x01);
    lsi_wr32(L895_DSA, 0);
    for(u32 k = 0; k < cdb_len; k++) lsi_cdb[k] = cdb[k];
    lsi_msg[0] = 0xC0; /* IDENTIFY LUN0 */
    lsi_msg[1] = 0x01; lsi_msg[2] = 0x03; lsi_msg[3] = 0x01;
    lsi_msg[4] = 25; lsi_msg[5] = 0; /* SDTR async */
    lsi_status[0] = 0xFF; lsi_msg[7] = 0xFF;
    u32 n = 0;
    u32 base = (u32)(uptr)lsi_script;
    (void)base;
    lsi_msg[0] = 0x80; lsi_msg[1] = 0x08; /* IDENTIFY+NOP */
    /* SeaBIOS-style script: select, msgout, cmd,
       disconnect/reselect handling, data, status, msgin. */
    lsi_script[n++] = 0x40000000u; /* SELECT id0 */
    lsi_script[n++] = 0;
    lsi_script[n++] = 0x06000002u; /* MSG_OUT 2 */
    lsi_script[n++] = (u32)(uptr)lsi_msg;
    lsi_script[n++] = 0x02000000u | cdb_len; /* CMD */
    lsi_script[n++] = (u32)(uptr)lsi_cdb;
    lsi_script[n++] = 0x87820000u; /* JUMP if MSG_IN */
    lsi_script[n++] = 0x18;
    lsi_script[n++] = 0x07000002u; /* MSG_IN 2 */
    lsi_script[n++] = (u32)(uptr)(lsi_msg + 2);
    lsi_script[n++] = 0x50000000u; /* WAIT RESELECT */
    lsi_script[n++] = 0;
    lsi_script[n++] = 0x07000002u; /* MSG_IN 2 */
    lsi_script[n++] = (u32)(uptr)(lsi_msg + 2);
    if(data_len){
        lsi_script[n++] = (dir_in ? 0x01000000u : 0x00000000u)
                          | data_len;
        lsi_script[n++] = (u32)(uptr)data;
    } else {
        lsi_script[n++] = 0x01000000u;
        lsi_script[n++] = (u32)(uptr)data;
    }
    lsi_script[n++] = 0x03000001u; /* STATUS */
    lsi_script[n++] = (u32)(uptr)lsi_status;
    lsi_script[n++] = 0x07000001u; /* MSG_IN */
    lsi_script[n++] = (u32)(uptr)(lsi_msg + 7);
    lsi_script[n++] = 0x98080000u; /* INT */
    lsi_script[n++] = 0x138;
    /* Clear stale interrupts: read DSTAT/SSTAT0. */
    (void)lsi_rd8(L895_DSTAT);
    (void)lsi_rd8(L895_SSTAT0);
    __asm__ volatile("mfence" ::: "memory");
    { int i; serial_text("[LSI53C895] script");
      for(i=0;i<20;i++){ serial_text(" ");
        serial_hex32(lsi_script[i]); }
      serial_text(" cdb="); serial_hex32(lsi_cdb[0]);
      serial_hex32(lsi_cdb[1]); serial_text("\r\n"); }
    lsi_wr32(L895_DSPS, 0);
    lsi_wr32(L895_DSP, base);
    for(u32 t = 0; t < 2000000u; t++){
        if(lsi_rd32(L895_DSPS) == 0x138){
            *scsi_status = lsi_status[0];
            lsi_diag("dsps-done");
            (void)lsi_rd8(L895_DSTAT);
            (void)lsi_rd8(L895_SSTAT0);
            return 0;
        }
        u8 ist = lsi_rd8(L895_ISTAT);
        if(ist & (L895_ISTAT_DIP | L895_ISTAT_SIP)){
            u8 dst = lsi_rd8(L895_DSTAT);
            u8 sst = lsi_rd8(L895_SSTAT0);
            u32 dsps = lsi_rd32(L895_DSPS);
            serial_text("[LSI53C895] irq istat=");
            serial_hex32(ist);
            serial_text(" dstat="); serial_hex32(dst);
            serial_text(" sstat0="); serial_hex32(sst);
            serial_text(" dsps="); serial_hex32(dsps);
            serial_text(" dsp="); serial_hex32(lsi_rd32(L895_DSP));
            serial_text("\r\n");
            if((dst & L895_DSTAT_SIR) && dsps == 0x138){
                *scsi_status = lsi_status[0];
                return 0;
            }
            return -1;
        }
        __asm__ volatile("pause");
    }
    lsi_diag("timeout");
    /* Abort SCRIPTS so the chip does not run on. */
    lsi_wr8(L895_ISTAT, L895_ISTAT_ABRT);
    lsi_delay(20000);
    (void)lsi_rd8(L895_DSTAT);
    (void)lsi_rd8(L895_SSTAT0);
    return -1;
}

static bool lsi_rd_blk(block_device_t *bd, u64 lba, u32 count,
                       void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        u8 sense[6] = {0x03, 0, 0, 0, 18, 0}; u8 st2;
        (void)lsi_cmd(sense, 6, lsi_data, 18, true, &st2);
        u8 cdb6[6] = {0x08, (u8)(l >> 16), (u8)(l >> 8),
                      (u8)l, 1, 0};
        if(lsi_cmd(cdb6, 6, o + n * 512, 512, true, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static bool lsi_wr_blk(block_device_t *bd, u64 lba, u32 count,
                       const void *in){
    (void)bd;
    u8 *o = (u8 *)(uptr)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(lsi_cmd(cdb, 10, o + n * 512, 512, false, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static u32 lsi_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

bool lsi53c895_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !lsi895_id_match(dv->vendor, dv->device))
            continue;
        lsi_mmio = 0; lsi_io = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] && dv->bars[b] && !lsi_io)
                lsi_io = (u16)(dv->bars[b] & ~3ull);
            if(!dv->bar_is_io[b] && dv->bars[b] && !lsi_mmio)
                lsi_mmio = (uptr)(dv->bars[b] & ~0xfull);
        }
        if(!lsi_mmio && !lsi_io) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        serial_text("[LSI53C895] claim mmio=");
        serial_hex64(lsi_mmio);
        serial_text(" io="); serial_hex32(lsi_io);
        serial_text("\r\n");
        /* Software reset, then clear. */
        lsi_wr8(L895_ISTAT, L895_ISTAT_SRST);
        lsi_delay(50000);
        lsi_wr8(L895_ISTAT, 0);
        lsi_delay(50000);
        (void)lsi_rd8(L895_DSTAT);
        (void)lsi_rd8(L895_SSTAT0);
        lsi_wr8(L895_SCNTL0, 0xC0);  /* full arbitration */
        lsi_wr8(L895_SCNTL1, 0);
        lsi_wr8(L895_SCNTL2, 0);
        lsi_wr8(L895_SCNTL3, 0x05);
        lsi_wr8(L895_SCID, 0x47);    /* own ID 7 + respond */
        lsi_wr8(L895_SXFER, 0x0F);      /* async */
        lsi_wr8(L895_DMODE, 0xC0);   /* DIOM */
        lsi_wr8(L895_DIEN, 0xFF);
        lsi_wr8(L895_DCNTL, 0x01);   /* COM */
        lsi_wr32(L895_DSA, 0);
        lsi_diag("init");
        u8 st;
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) lsi_data[k] = 0;
        if(lsi_cmd(inq, 6, lsi_data, 36, true, &st) < 0 || st != 0){
            serial_text("[LSI53C895] FAIL inquiry\r\n");
            return false;
        }
        serial_text("[LSI53C895] inquiry type=");
        serial_hex32(lsi_data[0] & 0x1F);
        serial_text("\r\n");
        { u8 sense[6] = {0x03, 0, 0, 0, 18, 0}; u8 st2;
           (void)lsi_cmd(sense, 6, lsi_data, 18, true, &st2); }
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) lsi_data[k] = 0;
        if(lsi_cmd(cap, 10, lsi_data, 8, true, &st) < 0 || st != 0){
            serial_text("[LSI53C895] FAIL capacity\r\n");
            return false;
        }
        lsi_sectors = (u64)lsi_be32(lsi_data) + 1;
        u32 blksz = lsi_be32(lsi_data + 4);
        serial_text("[LSI53C895] capacity sectors=");
        serial_hex64(lsi_sectors);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        if(blksz != 512 || lsi_sectors == 0){
            serial_text("[LSI53C895] FAIL geometry\r\n");
            return false;
        }
        { u8 sense[6] = {0x03, 0, 0, 0, 18, 0}; u8 st2;
          (void)lsi_cmd(sense, 6, lsi_data, 18, true, &st2); }
        static u8 sec0[512];
        for(u32 k = 0; k < 512; k++) sec0[k] = 0;
        bool rdok = lsi_rd_blk(0, 0, 1, lsi_data);
        for(u32 k = 0; k < 512; k++) sec0[k] = lsi_data[k];
        const char *magic = "ALEXS138";
        bool mok = rdok;
        for(u32 k = 0; k < 8; k++)
            if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, lsi_sectors, lsi_rd_blk,
                             lsi_wr_blk, 0, 0};
        if(!block_register(&bd)){
            serial_text("[LSI53C895] FAIL block registry full\r\n");
            return false;
        }
        serial_text("[LSI53C895] PASS sectors=");
        serial_hex64(lsi_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0);
        serial_text(" (unverified on real hw)\r\n");
        return mok;
    }
    return false;
}
#endif
