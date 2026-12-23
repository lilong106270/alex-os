/* dc390.c - s138 Tekram DC-390 ESP HBA (AM53C974A core), polled PIO FIFO.
   Select-with-ATN sends IDENTIFY+CDB, Information Transfer
   moves data through the 16-byte FIFO, ICCSEQ+MOK complete.
   INQUIRY/CAPACITY/READ(10) selftest, registers 512B block
   device. No device silent; present device loud, never fatal. */
#include "dc390.h"
#ifndef DC390_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static u16 dc_io;
static u64 dc_sectors;
static u8 dc_data[4096];

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 dc_rd(u32 r){ return inb((u16)(dc_io + r * 4)); }
static void dc_wr(u32 r, u8 v){ outb((u16)(dc_io + r * 4), v); }
static void dc_delay(u32 n){ for(u32 i = 0; i < n; i++) __asm__ volatile("pause"); }
static void dc_dma_wr(u32 reg, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v),
                     "Nd"((u16)(dc_io + reg * 4)));
}
static u32 dc_dma_rd(u32 reg){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) :
                            "Nd"((u16)(dc_io + reg * 4)));
    return v;
}

typedef struct { u8 status, intr, step, fflags; } dc_evt_t;

/* Wait for interrupt pending; read status/intr/step/fflags
   (reading intr clears the interrupt). */
static bool dc_wait(dc_evt_t *e){
    for(u32 t = 0; t < 600000u; t++){
        u8 st = dc_rd(DC390_STATUS);
        u8 intr = dc_rd(DC390_INTR);
        u8 step = dc_rd(DC390_SEQSTEP) & 7;
        if(intr || (st & DC390_STAT_INTR) || step >= 4){
            e->status = st;
            e->intr = intr;
            e->step = dc_rd(DC390_SEQSTEP) & 7;
            e->fflags = dc_rd(DC390_FFLAGS);
            return true;
        }
        __asm__ volatile("pause");
    }
    e->status = dc_rd(DC390_STATUS);
    e->intr = 0; e->step = dc_rd(DC390_SEQSTEP) & 7;
    e->fflags = dc_rd(DC390_FFLAGS);
    return false;
}
static void dc_diag(const char *tag, const dc_evt_t *e){
    serial_text("[DC390] "); serial_text(tag);
    serial_text(" st="); serial_hex32(e->status);
    serial_text(" intr="); serial_hex32(e->intr);
    serial_text(" step="); serial_hex32(e->step);
    serial_text(" ff="); serial_hex32(e->fflags);
    serial_text("\r\n");
}
static void dc_set_tc(u32 n){
    dc_wr(DC390_TCLO, (u8)n);
    dc_wr(DC390_TCMID, (u8)(n >> 8));
    dc_wr(DC390_TCHI, (u8)(n >> 16));
}
/* PIO data-in via TI: drain FIFO as it fills until interrupt. */
static long dc_ti_in(u8 *buf, u32 want, dc_evt_t *e){
    u32 got = 0;
    dc_set_tc(want);
    dc_dma_wr(0x11, want);                 /* STC */
    dc_dma_wr(0x12, (u32)(uptr)buf);       /* SPA */
    dc_wr(DC390_CMD, DC390_CMD_TI | 0x80);
    dc_dma_wr(0x10, 0x80 | 0x20 | 0x03);   /* DIR|INTE_P|START */
    for(u32 t = 0; t < 2000000u; t++){
        u32 fc = dc_rd(DC390_FFLAGS) & 0x1F;
        while(fc && got < want){
            buf[got++] = dc_rd(DC390_FIFO);
            fc--;
        }
        u8 st = dc_rd(DC390_STATUS);
        if((got >= want && dc390_phase(st) != DC390_PH_DATAIN) ||
           dc390_phase(st) == DC390_PH_STATUS ||
           dc390_phase(st) == DC390_PH_MSGIN){
            /* Drain any tail bytes still in FIFO. */
            fc = dc_rd(DC390_FFLAGS) & 0x1F;
            while(fc && got < want){
                buf[got++] = dc_rd(DC390_FIFO);
                fc--;
            }
            e->status = st;
            e->intr = dc_rd(DC390_INTR);
            e->step = dc_rd(DC390_SEQSTEP) & 7;
            e->fflags = dc_rd(DC390_FFLAGS);
            return (long)got;
        }
        if(got >= want && fc == 0){
            /* TC exhausted; interrupt should follow. */
        }
        __asm__ volatile("pause");
    }
    e->status = dc_rd(DC390_STATUS); e->intr = 0;
    e->step = dc_rd(DC390_SEQSTEP) & 7;
    e->fflags = dc_rd(DC390_FFLAGS);
    serial_text("[DC390] ti-in timeout got=");
    serial_hex32(got); serial_text(" want=");
    serial_hex32(want); serial_text(" data0=");
    serial_hex32(buf[0]); serial_hex32(buf[1]);
    serial_hex32(buf[2]); serial_hex32(buf[3]);
    serial_text("\r\n");
    return -1;
}
static long dc_ti_out(const u8 *buf, u32 want, dc_evt_t *e){
    u32 sent = 0;
    dc_set_tc(want);
    dc_dma_wr(0x11, want);
    dc_dma_wr(0x12, (u32)(uptr)buf);
    /* Preload up to FIFO depth, then TI and refill. */
    sent = want;
    dc_wr(DC390_CMD, DC390_CMD_TI | 0x80);
    dc_dma_wr(0x10, 0x20 | 0x03);          /* INTE_P|START */
    for(u32 t = 0; t < 2000000u; t++){
        u32 fc = dc_rd(DC390_FFLAGS) & 0x1F;
        while(sent < want && fc < 16){
            dc_wr(DC390_FIFO, buf[sent++]);
            fc++;
        }
        u8 st = dc_rd(DC390_STATUS);
        if(sent >= want &&
           dc390_phase(st) != DC390_PH_DATAOUT &&
           dc390_phase(st) != DC390_PH_CMD &&
           dc390_phase(st) != DC390_PH_MSGOUT){
            e->status = st;
            e->intr = dc_rd(DC390_INTR);
            e->step = dc_rd(DC390_SEQSTEP) & 7;
            e->fflags = dc_rd(DC390_FFLAGS);
            return (long)sent;
        }
        __asm__ volatile("pause");
    }
    e->status = dc_rd(DC390_STATUS); e->intr = 0;
    e->step = dc_rd(DC390_SEQSTEP) & 7;
    e->fflags = dc_rd(DC390_FFLAGS);
    return -1;
}

/* One SCSI command, target 0 LUN 0. Returns data bytes moved
   or -1; *scsi_status set on status phase. */
static long dc_cmd(const u8 *cdb, u32 cdb_len, u8 *data,
                   u32 data_len, bool dir_in, u8 *scsi_status){
    dc_evt_t e;
    *scsi_status = 0xFF;
    dc_wr(DC390_CMD, DC390_CMD_FLUSH);
    dc_delay(2000);
    /* Drain any stale interrupt. */
    if(dc_rd(DC390_STATUS) & DC390_STAT_INTR){
        (void)dc_rd(DC390_INTR);
    }
    { int i; serial_text("[DC390] regs");
      for(i=0;i<16;i++){ serial_text(" "); serial_hex32(i);
        serial_text("="); serial_hex32(dc_rd(i)); }
      serial_text("\r\n"); }
    dc_wr(DC390_BUSID, 0);
    dc_set_tc(cdb_len + 1);
    dc_wr(DC390_FIFO, 0x80); /* IDENTIFY LUN0, no disconnect */
    for(u32 k = 0; k < cdb_len; k++) dc_wr(DC390_FIFO, cdb[k]);
    serial_text("[DC390] pre ff=");serial_hex32(dc_rd(DC390_FFLAGS));
    serial_text(" st=");serial_hex32(dc_rd(DC390_STATUS));
    serial_text("\r\n");
    dc_wr(DC390_CMD, DC390_CMD_SELA);
    serial_text("[DC390] post st=");serial_hex32(dc_rd(DC390_STATUS));
    serial_text(" intr=");serial_hex32(dc_rd(DC390_INTR));
    serial_text(" step=");serial_hex32(dc_rd(DC390_SEQSTEP));
    serial_text(" ff=");serial_hex32(dc_rd(DC390_FFLAGS));
    serial_text("\r\n");
    if(!dc_wait(&e)){ dc_diag("sel-timeout", &e); return -1; }
    dc_diag("sel", &e);
    if(e.intr & DC390_INTR_DC){
        serial_text("[DC390] disconnect at select\r\n");
        return -1;
    }
    long moved = 0;
    for(u32 iter = 0; iter < 16; iter++){
        u32 ph = dc390_phase(e.status);
        if(ph == DC390_PH_DATAIN){
            if(!dir_in || data_len == 0){
                serial_text("[DC390] unexpected datain\r\n");
                return -1;
            }
            long g = dc_ti_in(data, data_len, &e);
            dc_diag("datain", &e);
            if(g < 0) return -1;
            moved = g;
        } else if(ph == DC390_PH_DATAOUT){
            if(dir_in || data_len == 0){
                serial_text("[DC390] unexpected dataout\r\n");
                return -1;
            }
            long g = dc_ti_out(data, data_len, &e);
            dc_diag("dataout", &e);
            if(g < 0) return -1;
            moved = g;
        } else if(ph == DC390_PH_STATUS){
            dc_wr(DC390_CMD, DC390_CMD_ICCSEQ);
            if(!dc_wait(&e)){ dc_diag("icc-timeout", &e); return -1; }
            dc_diag("icc", &e);
            u32 fc = e.fflags & 0x1F;
            u8 bytes[4] = {0, 0, 0, 0};
            for(u32 k = 0; k < fc && k < 4; k++)
                bytes[k] = dc_rd(DC390_FIFO);
            *scsi_status = bytes[0];
            serial_text("[DC390] status=");
            serial_hex32(bytes[0]);
            serial_text(" msg="); serial_hex32(bytes[1]);
            serial_text("\r\n");
            dc_wr(DC390_CMD, DC390_CMD_MOK);
            if(dc_wait(&e)) dc_diag("mok", &e);
            return moved;
        } else if(ph == DC390_PH_MSGIN){
            u8 msg[8];
            long g = dc_ti_in(msg, 1, &e);
            dc_diag("msgin", &e);
            if(g < 0) return -1;
            serial_text("[DC390] msg=");
            serial_hex32(msg[0]);
            serial_text("\r\n");
            if(msg[0] == 0x00){ /* COMMAND COMPLETE w/o status */
                *scsi_status = 0;
                dc_wr(DC390_CMD, DC390_CMD_MOK);
                if(dc_wait(&e)) dc_diag("mok2", &e);
                return moved;
            }
            dc_wr(DC390_CMD, DC390_CMD_MOK);
            if(!dc_wait(&e)){ dc_diag("mok-timeout", &e); return -1; }
            dc_diag("mok3", &e);
            if(e.intr & DC390_INTR_DC) return moved;
        } else if(ph == DC390_PH_MSGOUT){
            u8 id = 0x80;
            long g = dc_ti_out(&id, 1, &e);
            dc_diag("msgout", &e);
            if(g < 0) return -1;
        } else if(ph == DC390_PH_CMD){
            long g = dc_ti_out(cdb, cdb_len, &e);
            dc_diag("cmd", &e);
            if(g < 0) return -1;
        } else {
            dc_diag("badphase", &e);
            return -1;
        }
        if(e.intr & DC390_INTR_DC){
            serial_text("[DC390] disconnect mid\r\n");
            return moved;
        }
    }
    serial_text("[DC390] phase loop exhausted\r\n");
    return -1;
}

static bool dc_rd_blk(block_device_t *bd, u64 lba, u32 count,
                      void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(dc_cmd(cdb, 10, o + n * 512, 512, true, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static bool dc_wr_blk(block_device_t *bd, u64 lba, u32 count,
                      const void *in){
    (void)bd;
    u8 *o = (u8 *)(uptr)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(dc_cmd(cdb, 10, o + n * 512, 512, false, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static u32 dc_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

bool dc390_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv) continue;
        u16 subv = pci_read16(dv->bus, dv->dev, dv->func, 0x2C);
        u16 subd = pci_read16(dv->bus, dv->dev, dv->func, 0x2E);
        bool is_last = true;
        for(u32 j = i + 1; j < pci_count(); j++){
            const pci_device_t *o = pci_device(j);
            if(o && o->vendor == 0x1022 && o->device == 0x2020)
                is_last = false;
        }
        if(!dc390_id_match(dv->vendor, dv->device, subv, subd,
                           is_last))
            continue;
        serial_text("[DC390] candidate subv=");
        serial_hex32(subv);
        serial_text(" subd="); serial_hex32(subd);
        serial_text(" last="); serial_hex32(is_last ? 1 : 0);
        serial_text("\r\n");
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        dc_io = io;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x5));
        { int b; serial_text("[DC390] vendor="); serial_hex32(dv->vendor); serial_text(" device="); serial_hex32(dv->device); serial_text(" bars");
          for(b=0;b<6;b++){ serial_text(" "); serial_hex32(b);
            serial_text("="); serial_hex64(dv->bars[b]);
            serial_text("/"); serial_hex32(dv->bar_is_io[b]); }
          serial_text("\r\n"); }
        serial_text("[DC390] claim io=");
        serial_hex32(io);
        serial_text("\r\n");
        { int i; serial_text("[DC390] io-dump");
          for(i=0;i<0x50;i++){ serial_text(" ");
            serial_hex32(i); serial_text("=");
            serial_hex32(inb((u16)(io+i))); }
          serial_text("\r\n"); }
        /* DMA engine idle: clear stale DMA state (this chip
           may already have been driven by the am53c974
           driver when it is the only ESP device). */
        dc_dma_wr(0x10, 0);
        dc_dma_wr(0x11, 0); /* STC */
        dc_dma_wr(0x12, 0); /* SPA */
        dc_dma_wr(0x13, 0); /* WBC */
        dc_dma_wr(0x14, 0); /* WAC */
        outb((u16)(io + 0x40), 0x20); /* DMA_CMD INTE_P */
        dc_wr(DC390_CMD, DC390_CMD_RESET);
        dc_delay(20000);
        if(dc_rd(DC390_STATUS) & DC390_STAT_INTR)
            (void)dc_rd(DC390_INTR);
        dc_wr(DC390_CFG1, 0x57);      /* own ID 7 + parity */
        dc_wr(DC390_TIMEOUT, 0xF5);   /* selection timeout */
        dc_wr(DC390_SYNCP, 0);
        dc_wr(DC390_SYNCOFF, 0);      /* async */
        dc_wr(DC390_CCF, 5);
        dc_wr(DC390_CFG2, 0x40);      /* features enable */
        dc_wr(DC390_CFG3, 0x18);      /* fast scsi + fast clock */
        dc_wr(DC390_CFG4, 0x44);
        dc_wr(DC390_CMD, DC390_CMD_FLUSH);
        dc_delay(2000);
        serial_text("[DC390] cfg1=");
        serial_hex32(dc_rd(DC390_CFG1));
        serial_text(" st="); serial_hex32(dc_rd(DC390_STATUS));
        serial_text("\r\n");
        u8 st;
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) dc_data[k] = 0;
        if(dc_cmd(inq, 6, dc_data, 36, true, &st) < 0 || st != 0){
            serial_text("[DC390] FAIL inquiry\r\n");
            return false;
        }
        serial_text("[DC390] inquiry type=");
        serial_hex32(dc_data[0] & 0x1F);
        serial_text(" vendor=");
        for(u32 k = 8; k < 16; k++) serial_hex32(dc_data[k]);
        serial_text("\r\n");
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) dc_data[k] = 0;
        if(dc_cmd(cap, 10, dc_data, 8, true, &st) < 0 || st != 0){
            u8 sense[6] = {0x03, 0, 0, 0, 18, 0};
            u8 st2;
            for(u32 k = 0; k < 18; k++) dc_data[k] = 0;
            long sr = dc_cmd(sense, 6, dc_data, 18, true, &st2);
            serial_text("[DC390] sense rc=");
            serial_hex32((u32)sr);
            serial_text(" st="); serial_hex32(st2);
            serial_text(" key="); serial_hex32(dc_data[2] & 0xF);
            serial_text(" asc="); serial_hex32(dc_data[12]);
            serial_text(" ascq="); serial_hex32(dc_data[13]);
            serial_text("\r\n");
            for(u32 k = 0; k < 8; k++) dc_data[k] = 0;
            if(dc_cmd(cap, 10, dc_data, 8, true, &st) < 0 ||
               st != 0){
            serial_text("[DC390] FAIL capacity\r\n");
            return false;
            }
        }
        if(0){
            serial_text("[DC390] FAIL capacity\r\n");
            return false;
        }
        dc_sectors = (u64)dc_be32(dc_data) + 1;
        u32 blksz = dc_be32(dc_data + 4);
        serial_text("[DC390] capacity sectors=");
        serial_hex64(dc_sectors);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        if(blksz != 512 || dc_sectors == 0){
            /* Second-init on a chip already driven once can
               return a zeroed capacity buffer with status 0;
               sense + retry once before giving up. */
            u8 sense[6] = {0x03, 0, 0, 0, 18, 0};
            u8 st2;
            for(u32 k = 0; k < 18; k++) dc_data[k] = 0;
            (void)dc_cmd(sense, 6, dc_data, 18, true, &st2);
            for(u32 k = 0; k < 8; k++) dc_data[k] = 0;
            if(dc_cmd(cap, 10, dc_data, 8, true, &st) < 0 ||
               st != 0){
                serial_text("[DC390] FAIL capacity retry\r\n");
                return false;
            }
            dc_sectors = (u64)dc_be32(dc_data) + 1;
            blksz = dc_be32(dc_data + 4);
            serial_text("[DC390] capacity2 sectors=");
            serial_hex64(dc_sectors);
            serial_text(" blksz="); serial_hex32(blksz);
            serial_text("\r\n");
        }
        if(blksz != 512 || dc_sectors == 0){
            serial_text("[DC390] FAIL geometry\r\n");
            return false;
        }
        static u8 sec0[512];
        for(u32 k = 0; k < 512; k++) sec0[k] = 0;
        bool rdok = dc_rd_blk(0, 0, 1, dc_data);
        for(u32 k = 0; k < 512; k++) sec0[k] = dc_data[k];
        serial_text("[DC390] sec0=");
        for(u32 k = 0; k < 16; k++) serial_hex32(sec0[k]);
        serial_text("\r\n");
        const char *magic = "ALEXS138";
        bool mok = rdok;
        for(u32 k = 0; k < 8; k++)
            if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, dc_sectors, dc_rd_blk,
                             dc_wr_blk, 0, 0};
        if(!block_register(&bd)){
            serial_text("[DC390] FAIL block registry full\r\n");
            return false;
        }
        serial_text("[DC390] PASS sectors=");
        serial_hex64(dc_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0);
        serial_text(" (unverified on real hw)\r\n");
        return mok;
    }
    return false;
}
#endif
