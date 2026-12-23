/* mptsas.c - s137 LSI SAS1068 Fusion-MPT HBA, polled.
   Doorbell handshake IOCInit, prime reply-free FIFO, then
   SCSI IO frames via request queue, completions via reply
   queue. INQUIRY/CAPACITY/READ(10) selftest, registers
   512B block device. No device silent; present device
   loud, never fatal. */
#include "mptsas.h"
#ifndef MPTSAS_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static uptr mpt_mmio;
static u16 mpt_io;
static u64 mpt_sectors;
static u32 mpt_ctx;
static u8 mpt_req[128] __attribute__((aligned(16)));
static u8 mpt_reply[4][128] __attribute__((aligned(16)));
static u8 mpt_sense[64] __attribute__((aligned(16)));
static u8 mpt_data[4096] __attribute__((aligned(16)));

static u32 mpt_rd(u32 r){
    if(mpt_io){ u32 v; __asm__ volatile("inl %1,%0"
        : "=a"(v) : "Nd"((u16)(mpt_io + r))); return v; }
    return *(volatile u32 *)(mpt_mmio + r);
}
static void mpt_wr(u32 r, u32 v){
    if(mpt_io){ __asm__ volatile("outl %0,%1" ::
        "a"(v), "Nd"((u16)(mpt_io + r))); return; }
    *(volatile u32 *)(mpt_mmio + r) = v;
}
static void mpt_delay(u32 n){
    for(u32 i = 0; i < n; i++) __asm__ volatile("pause");
}
static void mpt_diag(const char *tag){
    serial_text("[MPTSAS] "); serial_text(tag);
    serial_text(" db="); serial_hex32(mpt_rd(MPT_DOORBELL));
    serial_text(" ist="); serial_hex32(mpt_rd(MPT_ISTATUS));
    serial_text("\r\n");
}
/* Wait doorbell interrupt, clear it. */
static bool mpt_wait_db(void){
    for(u32 t = 0; t < 4000000u; t++){
        if(mpt_rd(MPT_ISTATUS) & MPT_IST_DOORBELL){
            mpt_wr(MPT_ISTATUS, 0);
            return true;
        }
        __asm__ volatile("pause");
    }
    return false;
}
static bool mpt_wait_ack(void){
    for(u32 t = 0; t < 4000000u; t++){
        if(!(mpt_rd(MPT_ISTATUS) & MPT_IST_DOORBELL))
            return true;
        __asm__ volatile("pause");
    }
    return false;
}
/* Doorbell handshake: send req dwords, read reply words. */
static bool mpt_handshake(const u8 *req, u32 req_bytes,
                          u8 *reply, u32 reply_cap,
                          u32 *reply_bytes){
    u32 dwords = (req_bytes + 3) / 4;
    mpt_wr(MPT_IMASK, MPT_IST_DOORBELL | MPT_IST_REPLY);
    mpt_wr(MPT_ISTATUS, 0);
    mpt_wr(MPT_DOORBELL, MPT_DB_HANDSHAKE | (dwords << 16));
    for(u32 k = 0; k < dwords; k++)
        mpt_wr(MPT_DOORBELL, mpt_get32(req + k * 4));
    u32 got = 0, want = 0;
    for(u32 t = 0; t < 64; t++){
        u32 v = mpt_rd(MPT_DOORBELL);
        u16 w = (u16)(v & 0xFFFF);
        if(got + 2 <= reply_cap){
            reply[got] = (u8)w;
            reply[got + 1] = (u8)(w >> 8);
        }
        got += 2;
        if(got == 4){
            want = (u32)reply[2] * 4;
            if(want == 0) want = got;
        }
        if(want && got >= want) break;
    }
    mpt_wr(MPT_ISTATUS, 0);
    *reply_bytes = got;
    mpt_diag("hs-done");
    return got >= 4;
}

/* One SCSI command via request queue. Context reply means
   success; address reply carries IOC/SCSI status. */
static long mpt_cmd(const u8 *cdb, u32 cdb_len, u8 *data,
                    u32 data_len, bool dir_in, u8 *scsi_status){
    *scsi_status = 0xFF;
    u32 ctx = 0x13700000u | (++mpt_ctx);
    u32 control = data_len == 0 ? MPT_CTL_NONE :
                  dir_in ? MPT_CTL_READ : MPT_CTL_WRITE;
    for(u32 k = 0; k < sizeof(mpt_sense); k++) mpt_sense[k] = 0;
    mpt_scsiio_req(mpt_req, ctx, cdb, cdb_len, control,
                   data_len, (u32)(uptr)data,
                   (u32)(uptr)mpt_sense);
    __asm__ volatile("mfence" ::: "memory");
    mpt_wr(MPT_REQ_Q, (u32)(uptr)mpt_req);
    for(u32 t = 0; t < 8000000u; t++){
        u32 v = mpt_rd(MPT_REP_Q);
        if(v == 0xFFFFFFFFu){
            __asm__ volatile("pause");
            continue;
        }
        serial_text("[MPTSAS] replyq=");
        serial_hex32(v);
        serial_text("\r\n");
        if(v == ctx){
            *scsi_status = 0;
            return (long)data_len;
        }
        if(v & 0x80000000u){
            u32 addr = (v & 0x7FFFFFFFu) << 1;
            u8 *rp = (u8 *)(uptr)addr;
            u16 ioc = mpt_get16(rp + 12);
            u8 scsi = rp[11];
            u32 xfer = mpt_get32(rp + 16);
            serial_text("[MPTSAS] addr-reply ioc=");
            serial_hex32(ioc);
            serial_text(" scsi="); serial_hex32(scsi);
            serial_text(" xfer="); serial_hex32(xfer);
            serial_text("\r\n");
            /* Return the reply frame to the free FIFO. */
            mpt_wr(MPT_REP_Q, addr);
            *scsi_status = scsi;
            if(ioc == 0 && scsi == 0) return (long)xfer;
            return -1;
        }
        serial_text("[MPTSAS] stray reply context\r\n");
        return -1;
    }
    mpt_diag("cmd-timeout");
    return -1;
}

static bool mpt_rd_blk(block_device_t *bd, u64 lba, u32 count,
                       void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(mpt_cmd(cdb, 10, o + n * 512, 512, true, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static bool mpt_wr_blk(block_device_t *bd, u64 lba, u32 count,
                       const void *in){
    (void)bd;
    u8 *o = (u8 *)(uptr)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        u8 st;
        if(mpt_cmd(cdb, 10, o + n * 512, 512, false, &st) < 0 ||
           st != 0)
            return false;
    }
    return true;
}
static u32 mpt_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

bool mptsas_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !mptsas_id_match(dv->vendor, dv->device))
            continue;
        serial_text("[MPTSAS] matched bar0=");
        serial_hex64(dv->bars[0]);
        serial_text(" io="); serial_hex32(dv->bar_is_io[0]);
        serial_text(" bar1="); serial_hex64(dv->bars[1]);
        serial_text(" io1="); serial_hex32(dv->bar_is_io[1]);
        serial_text("\r\n");
        mpt_mmio = 0; mpt_io = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] && dv->bars[b] && !mpt_io)
                mpt_io = (u16)(dv->bars[b] & ~3ull);
            if(!dv->bar_is_io[b] && dv->bars[b] && !mpt_mmio)
                mpt_mmio = (uptr)(dv->bars[b] & ~0xfull);
        }
        if(!mpt_io && !mpt_mmio) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        serial_text("[MPTSAS] claim mmio=");
        serial_hex64(mpt_mmio);
        serial_text("\r\n");
        mpt_diag("pre-reset");
        mpt_wr(MPT_IMASK, 0);
        mpt_wr(MPT_DOORBELL, MPT_DB_RESET);
        /* Wait IOC ready: doorbell state nibble 0x1. */
        bool ready = false;
        for(u32 t = 0; t < 4000000u; t++){
            u32 db = mpt_rd(MPT_DOORBELL);
            if((db >> 28) == 0x1){ ready = true; break; }
            __asm__ volatile("pause");
        }
        mpt_diag(ready ? "ready" : "not-ready");
        mpt_wr(MPT_ISTATUS, 0);
        static u8 iocreq[24];
        static u8 iocrep[128];
        mpt_iocinit_req(iocreq, 0x13700000u, 128);
        u32 rep_bytes = 0;
        if(!mpt_handshake(iocreq, 24, iocrep, sizeof(iocrep),
                          &rep_bytes)){
            serial_text("[MPTSAS] FAIL iocinit handshake\r\n");
            return false;
        }
        serial_text("[MPTSAS] iocinit reply bytes=");
        serial_hex32(rep_bytes);
        serial_text(" who="); serial_hex32(iocrep[0]);
        serial_text(" len="); serial_hex32(iocrep[2]);
        serial_text(" func="); serial_hex32(iocrep[3]);
        serial_text(" ioc="); serial_hex32(mpt_get16(iocrep + 12));
        serial_text("\r\n");
        mpt_diag("post-iocinit");
        /* Prime reply-free FIFO with 4 frames. */
        for(u32 k = 0; k < 4; k++){
            for(u32 j = 0; j < 128; j++) mpt_reply[k][j] = 0;
            mpt_wr(MPT_REP_Q, (u32)(uptr)mpt_reply[k]);
        }
        mpt_ctx = 0;
        u8 st;
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) mpt_data[k] = 0;
        if(mpt_cmd(inq, 6, mpt_data, 36, true, &st) < 0 || st != 0){
            serial_text("[MPTSAS] FAIL inquiry\r\n");
            return false;
        }
        serial_text("[MPTSAS] inquiry type=");
        serial_hex32(mpt_data[0] & 0x1F);
        serial_text("\r\n");
        { u8 sense[6] = {0x03, 0, 0, 0, 18, 0}; u8 st2;
           (void)mpt_cmd(sense, 6, mpt_data, 18, true, &st2); }
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) mpt_data[k] = 0;
        if(mpt_cmd(cap, 10, mpt_data, 8, true, &st) < 0 || st != 0){
            serial_text("[MPTSAS] FAIL capacity\r\n");
            return false;
        }
        mpt_sectors = (u64)mpt_be32(mpt_data) + 1;
        u32 blksz = mpt_be32(mpt_data + 4);
        serial_text("[MPTSAS] capacity sectors=");
        serial_hex64(mpt_sectors);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        if(blksz != 512 || mpt_sectors == 0){
            serial_text("[MPTSAS] FAIL geometry\r\n");
            return false;
        }
        static u8 sec0[512];
        for(u32 k = 0; k < 512; k++) sec0[k] = 0;
        bool rdok = mpt_rd_blk(0, 0, 1, sec0);
        const char *magic = "ALEXS137";
        bool mok = rdok;
        for(u32 k = 0; k < 8; k++)
            if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, mpt_sectors, mpt_rd_blk,
                             mpt_wr_blk, 0, 0};
        if(!block_register(&bd)){
            serial_text("[MPTSAS] FAIL block registry full\r\n");
            return false;
        }
        serial_text("[MPTSAS] PASS sectors=");
        serial_hex64(mpt_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0);
        serial_text(" (unverified on real hw)\r\n");
        return mok;
    }
    return false;
}
#endif
