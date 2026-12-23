/* am53c974.c - s137 AMD PCscsi ESP HBA, polled PIO FIFO.
   Select-with-ATN sends IDENTIFY+CDB, Information Transfer
   moves data through the 16-byte FIFO, ICCSEQ+MOK complete.
   INQUIRY/CAPACITY/READ(10) selftest, registers 512B block
   device. No device silent; present device loud, never fatal. */
#include "am53c974.h"
#ifndef AM53C974_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static u16 am_io;
static u64 am_sectors;
static u8 am_data[4096];

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 am_rd(u32 r){ return inb((u16)(am_io + r * 4)); }
static void am_wr(u32 r, u8 v){ outb((u16)(am_io + r * 4), v); }
static void am_delay(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void am_dma_wr(u32 reg, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v),
                     "Nd"((u16)(am_io + reg * 4)));
}
static u32 am_dma_rd(u32 reg){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) :
                            "Nd"((u16)(am_io + reg * 4)));
    return v;
}

typedef struct { u8 status, intr, step, fflags; } am_evt_t;

/* Wait for interrupt pending; read status/intr/step/fflags
   (reading intr clears the interrupt). */
static bool am_wait(am_evt_t *e){
    for(u32 t = 0; t < 600000u; t++){
        u8 st = am_rd(AM53_STATUS);
        u8 intr = am_rd(AM53_INTR);
        u8 step = am_rd(AM53_SEQSTEP) & 7;
        if(intr || (st & AM53_STAT_INTR) || step >= 4){
            e->status = st;
            e->intr = intr;
            e->step = am_rd(AM53_SEQSTEP) & 7;
            e->fflags = am_rd(AM53_FFLAGS);
            return true;
        }
        __asm__ volatile("pause");
    }
    e->status = am_rd(AM53_STATUS);
    e->intr = 0; e->step = am_rd(AM53_SEQSTEP) & 7;
    e->fflags = am_rd(AM53_FFLAGS);
    return false;
}
static void am_diag(const char *tag, const am_evt_t *e){
    serial_text("[AM53C974] "); serial_text(tag);
    serial_text(" st="); serial_hex32(e->status);
    serial_text(" intr="); serial_hex32(e->intr);
    serial_text(" step="); serial_hex32(e->step);
    serial_text(" ff="); serial_hex32(e->fflags);
    serial_text("\r\n");
}
static void am_set_tc(u32 n){
    am_wr(AM53_TCLO, (u8)n);
    am_wr(AM53_TCMID, (u8)(n >> 8));
    am_wr(AM53_TCHI, (u8)(n >> 16));
}
/* PIO data-in via TI: drain FIFO as it fills until interrupt. */
static long am_ti_in(u8 *buf, u32 want, am_evt_t *e){
    u32 got = 0;
    am_set_tc(want);
    am_dma_wr(0x11, want);                 /* STC */
    am_dma_wr(0x12, (u32)(uptr)buf);       /* SPA */
    am_wr(AM53_CMD, AM53_CMD_TI | 0x80);
    am_dma_wr(0x10, 0x80 | 0x20 | 0x03);   /* DIR|INTE_P|START */
    for(u32 t = 0; t < 2000000u; t++){
        u32 fc = am_rd(AM53_FFLAGS) & 0x1F;
        while(fc && got < want){
            buf[got++] = am_rd(AM53_FIFO);
            fc--;
        }
        u8 st = am_rd(AM53_STATUS);
        if((got >= want && am53_phase(st) != AM53_PH_DATAIN) ||
           am53_phase(st) == AM53_PH_STATUS ||
           am53_phase(st) == AM53_PH_MSGIN){
            /* Drain any tail bytes still in FIFO. */
            fc = am_rd(AM53_FFLAGS) & 0x1F;
            while(fc && got < want){
                buf[got++] = am_rd(AM53_FIFO);
                fc--;
            }
            e->status = st;
            e->intr = am_rd(AM53_INTR);
            e->step = am_rd(AM53_SEQSTEP) & 7;
            e->fflags = am_rd(AM53_FFLAGS);
            return (long)got;
        }
        if(got >= want && fc == 0){
            /* TC exhausted; interrupt should follow. */
        }
        __asm__ volatile("pause");
    }
    e->status = am_rd(AM53_STATUS); e->intr = 0;
    e->step = am_rd(AM53_SEQSTEP) & 7;
    e->fflags = am_rd(AM53_FFLAGS);
    serial_text("[AM53C974] ti-in timeout got=");
    serial_hex32(got); serial_text(" want=");
    serial_hex32(want); serial_text(" data0=");
    serial_hex32(buf[0]); serial_hex32(buf[1]);
    serial_hex32(buf[2]); serial_hex32(buf[3]);
    serial_text("\r\n");
    return -1;
}
static long am_ti_out(const u8 *buf, u32 want, am_evt_t *e){
    u32 sent = 0;
    am_set_tc(want);
    am_dma_wr(0x11, want);
    am_dma_wr(0x12, (u32)(uptr)buf);
    /* Preload up to FIFO depth, then TI and refill. */
    sent = want;
    am_wr(AM53_CMD, AM53_CMD_TI | 0x80);
    am_dma_wr(0x10, 0x20 | 0x03);          /* INTE_P|START */
    for(u32 t = 0; t < 2000000u; t++){
        u32 fc = am_rd(AM53_FFLAGS) & 0x1F;
        while(sent < want && fc < 16){
            am_wr(AM53_FIFO, buf[sent++]);
            fc++;
        }
        u8 st = am_rd(AM53_STATUS);
        if(sent >= want &&
           am53_phase(st) != AM53_PH_DATAOUT &&
           am53_phase(st) != AM53_PH_CMD &&
           am53_phase(st) != AM53_PH_MSGOUT){
            e->status = st;
            e->intr = am_rd(AM53_INTR);
            e->step = am_rd(AM53_SEQSTEP) & 7;
            e->fflags = am_rd(AM53_FFLAGS);
            return (long)sent;
        }
        __asm__ volatile("pause");
    }
    e->status = am_rd(AM53_STATUS); e->intr = 0;
    e->step = am_rd(AM53_SEQSTEP) & 7;
    e->fflags = am_rd(AM53_FFLAGS);
    return -1;
}

/* One SCSI command, target 0 LUN 0. Returns data bytes moved
   or -1; *scsi_status set on status phase. */
static long am_cmd(const u8 *cdb, u32 cdb_len, u8 *data,
                   u32 data_len, bool dir_in, u8 *scsi_status){
    am_evt_t e;
    *scsi_status = 0xFF;
    am_wr(AM53_CMD, AM53_CMD_FLUSH);
    am_delay(2000);
    /* Drain any stale interrupt. */
    if(am_rd(AM53_STATUS) & AM53_STAT_INTR){
        (void)am_rd(AM53_INTR);
    }
    { int i; serial_text("[AM53C974] regs");
      for(i=0;i<16;i++){ serial_text(" "); serial_hex32(i);
        serial_text("="); serial_hex32(am_rd(i)); }
      serial_text("\r\n"); }
    am_wr(AM53_BUSID, 0);
    am_set_tc(cdb_len + 1);
    am_wr(AM53_FIFO, 0x80); /* IDENTIFY LUN0, no disconnect */
    for(u32 k = 0; k < cdb_len; k++) am_wr(AM53_FIFO, cdb[k]);
    serial_text("[AM53C974] pre ff=");serial_hex32(am_rd(AM53_FFLAGS));
    serial_text(" st=");serial_hex32(am_rd(AM53_STATUS));
    serial_text("\r\n");
    am_wr(AM53_CMD, AM53_CMD_SELA);
    serial_text("[AM53C974] post st=");serial_hex32(am_rd(AM53_STATUS));
    serial_text(" intr=");serial_hex32(am_rd(AM53_INTR));
    serial_text(" step=");serial_hex32(am_rd(AM53_SEQSTEP));
    serial_text(" ff=");serial_hex32(am_rd(AM53_FFLAGS));
    serial_text("\r\n");
    if(!am_wait(&e)){ am_diag("sel-timeout", &e); return -1; }
    am_diag("sel", &e);
    if(e.intr & AM53_INTR_DC){
        serial_text("[AM53C974] disconnect at select\r\n");
        return -1;
    }
    long moved = 0;
    for(u32 iter = 0; iter < 16; iter++){
        u32 ph = am53_phase(e.status);
        if(ph == AM53_PH_DATAIN){
            if(!dir_in || data_len == 0){
                serial_text("[AM53C974] unexpected datain\r\n");
                return -1;
            }
            long g = am_ti_in(data, data_len, &e);
            am_diag("datain", &e);
            if(g < 0) return -1;
            moved = g;
        } else if(ph == AM53_PH_DATAOUT){
            if(dir_in || data_len == 0){
                serial_text("[AM53C974] unexpected dataout\r\n");
                return -1;
            }
            long g = am_ti_out(data, data_len, &e);
            am_diag("dataout", &e);
            if(g < 0) return -1;
            moved = g;
        } else if(ph == AM53_PH_STATUS){
            am_wr(AM53_CMD, AM53_CMD_ICCSEQ);
            if(!am_wait(&e)){ am_diag("icc-timeout", &e); return -1; }
            am_diag("icc", &e);
            u32 fc = e.fflags & 0x1F;
            u8 bytes[4] = {0, 0, 0, 0};
            for(u32 k = 0; k < fc && k < 4; k++)
                bytes[k] = am_rd(AM53_FIFO);
            *scsi_status = bytes[0];
            serial_text("[AM53C974] status=");
            serial_hex32(bytes[0]);
            serial_text(" msg="); serial_hex32(bytes[1]);
            serial_text("\r\n");
            am_wr(AM53_CMD, AM53_CMD_MOK);
            if(am_wait(&e)) am_diag("mok", &e);
            return moved;
        } else if(ph == AM53_PH_MSGIN){
            u8 msg[8];
            long g = am_ti_in(msg, 1, &e);
            am_diag("msgin", &e);
            if(g < 0) return -1;
            serial_text("[AM53C974] msg=");
            serial_hex32(msg[0]);
            serial_text("\r\n");
            if(msg[0] == 0x00){ /* COMMAND COMPLETE w/o status */
                *scsi_status = 0;
                am_wr(AM53_CMD, AM53_CMD_MOK);
                if(am_wait(&e)) am_diag("mok2", &e);
                return moved;
            }
            am_wr(AM53_CMD, AM53_CMD_MOK);
            if(!am_wait(&e)){ am_diag("mok-timeout", &e); return -1; }
            am_diag("mok3", &e);
            if(e.intr & AM53_INTR_DC) return moved;
        } else if(ph == AM53_PH_MSGOUT){
            u8 id = 0x80;
            long g = am_ti_out(&id, 1, &e);
            am_diag("msgout", &e);
            if(g < 0) return -1;
        } else if(ph == AM53_PH_CMD){
            long g = am_ti_out(cdb, cdb_len, &e);
            am_diag("cmd", &e);
            if(g < 0) return -1;
        } else {
            am_diag("badphase", &e);
            return -1;
        }
        if(e.intr & AM53_INTR_DC){
            serial_text("[AM53C974] disconnect mid\r\n");
            return moved;
        }
    }
    serial_text("[AM53C974] phase loop exhausted\r\n");
    return -1;
}

static bool am_rd_blk(block_device_t *bd, u64 lba, u32 count,
                      void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(am_cmd(cdb, 10, o + n * 512, 512, true, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static bool am_wr_blk(block_device_t *bd, u64 lba, u32 count,
                      const void *in){
    (void)bd;
    u8 *o = (u8 *)(uptr)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(am_cmd(cdb, 10, o + n * 512, 512, false, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static u32 am_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

bool am53c974_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !am53_id_match(dv->vendor, dv->device))
            continue;
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        am_io = io;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x5));
        { int b; serial_text("[AM53C974] bars");
          for(b=0;b<6;b++){ serial_text(" "); serial_hex32(b);
            serial_text("="); serial_hex64(dv->bars[b]);
            serial_text("/"); serial_hex32(dv->bar_is_io[b]); }
          serial_text("\r\n"); }
        serial_text("[AM53C974] claim io=");
        serial_hex32(io);
        serial_text("\r\n");
        { int i; serial_text("[AM53C974] io-dump");
          for(i=0;i<0x50;i++){ serial_text(" ");
            serial_hex32(i); serial_text("=");
            serial_hex32(inb((u16)(io+i))); }
          serial_text("\r\n"); }
        /* DMA engine idle. */
        outb((u16)(io + 0x40), 0x20); /* DMA_CMD INTE_P */
        am_wr(AM53_CMD, AM53_CMD_RESET);
        am_delay(20000);
        if(am_rd(AM53_STATUS) & AM53_STAT_INTR)
            (void)am_rd(AM53_INTR);
        am_wr(AM53_CFG1, 0x57);      /* own ID 7 + parity */
        am_wr(AM53_TIMEOUT, 0xF5);   /* selection timeout */
        am_wr(AM53_SYNCP, 0);
        am_wr(AM53_SYNCOFF, 0);      /* async */
        am_wr(AM53_CCF, 5);
        am_wr(AM53_CFG2, 0x40);      /* features enable */
        am_wr(AM53_CFG3, 0x18);      /* fast scsi + fast clock */
        am_wr(AM53_CFG4, 0x44);
        am_wr(AM53_CMD, AM53_CMD_FLUSH);
        am_delay(2000);
        serial_text("[AM53C974] cfg1=");
        serial_hex32(am_rd(AM53_CFG1));
        serial_text(" st="); serial_hex32(am_rd(AM53_STATUS));
        serial_text("\r\n");
        u8 st;
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) am_data[k] = 0;
        if(am_cmd(inq, 6, am_data, 36, true, &st) < 0 || st != 0){
            serial_text("[AM53C974] FAIL inquiry\r\n");
            return false;
        }
        serial_text("[AM53C974] inquiry type=");
        serial_hex32(am_data[0] & 0x1F);
        serial_text("\r\n");
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) am_data[k] = 0;
        if(am_cmd(cap, 10, am_data, 8, true, &st) < 0 || st != 0){
            u8 sense[6] = {0x03, 0, 0, 0, 18, 0};
            u8 st2;
            for(u32 k = 0; k < 18; k++) am_data[k] = 0;
            long sr = am_cmd(sense, 6, am_data, 18, true, &st2);
            serial_text("[AM] sense rc=");
            serial_hex32((u32)sr);
            serial_text(" st="); serial_hex32(st2);
            serial_text(" key="); serial_hex32(am_data[2] & 0xF);
            serial_text(" asc="); serial_hex32(am_data[12]);
            serial_text(" ascq="); serial_hex32(am_data[13]);
            serial_text("\r\n");
            for(u32 k = 0; k < 8; k++) am_data[k] = 0;
            if(am_cmd(cap, 10, am_data, 8, true, &st) < 0 ||
               st != 0){
            serial_text("[AM53C974] FAIL capacity\r\n");
            return false;
            }
        }
        if(0){
            serial_text("[AM53C974] FAIL capacity\r\n");
            return false;
        }
        am_sectors = (u64)am_be32(am_data) + 1;
        u32 blksz = am_be32(am_data + 4);
        serial_text("[AM53C974] capacity sectors=");
        serial_hex64(am_sectors);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        if(blksz != 512 || am_sectors == 0){
            serial_text("[AM53C974] FAIL geometry\r\n");
            return false;
        }
        static u8 sec0[512];
        for(u32 k = 0; k < 512; k++) sec0[k] = 0;
        bool rdok = am_rd_blk(0, 0, 1, am_data);
        for(u32 k = 0; k < 512; k++) sec0[k] = am_data[k];
        serial_text("[AM53C974] sec0=");
        for(u32 k = 0; k < 16; k++) serial_hex32(sec0[k]);
        serial_text("\r\n");
        const char *magic = "ALEXS137";
        bool mok = rdok;
        for(u32 k = 0; k < 8; k++)
            if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, am_sectors, am_rd_blk,
                             am_wr_blk, 0, 0};
        if(!block_register(&bd)){
            serial_text("[AM53C974] FAIL block registry full\r\n");
            return false;
        }
        serial_text("[AM53C974] PASS sectors=");
        serial_hex64(am_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0);
        serial_text(" (unverified on real hw)\r\n");
        return mok;
    }
    return false;
}
#endif
