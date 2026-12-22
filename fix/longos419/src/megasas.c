/* megasas.c - s132 LSI MegaRAID SAS 8708EM2 (gen1 MFI), polled.
   Transition firmware to READY, DCMD LD list, then INQUIRY,
   TUR, READ CAPACITY and READ(10) of LD sector 0 as the
   selftest; registers a 512B block device. No device is
   silent; a present device is loud, never fatal. gen2
   (1000:0079) is not claimed by this driver. */
#include "megasas.h"
#ifndef MEGASAS_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static u8 mg_frame[256] __attribute__((aligned(256)));
static u8 mg_data[4096] __attribute__((aligned(16)));
static u8 mg_ldlist[2048] __attribute__((aligned(16)));
static u16 mg_io;
static u8 mg_target, mg_lun;
static u64 mg_sectors;

static void outl(u16 p, u32 v){
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static u32 inl(u16 p){
    u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

/* Fire the frame in mg_frame and poll cmd_status. */
static bool mg_fire(void){
    __asm__ volatile("mfence" ::: "memory");
    outl((u16)(mg_io + MEGASAS_REG_IQP),
         megasas_iqp_value((u32)(uptr)mg_frame, 1));
    for(u32 t = 0; t < 60000000u; t++){
        if(megasas_frame_done(mg_frame)){
            if(megasas_frame_ok(mg_frame)) return true;
            serial_text("[MEGASAS] frame status=");
            serial_hex32(mg_frame[2]);
            serial_text(" scsi=");
            serial_hex32(mg_frame[3]);
            serial_text("\r\n");
            return false;
        }
        __asm__ volatile("pause");
    }
    serial_text("[MEGASAS] frame timeout\r\n");
    return false;
}

static bool mg_scsi(const u8 *cdb, u32 cdb_len, u32 data_pa,
                    u32 data_len, bool dir_in){
    megasas_pthru_frame(mg_frame, mg_target, mg_lun, cdb, cdb_len,
                        data_pa, data_len, dir_in,
                        (u32)(uptr)mg_frame);
    return mg_fire();
}

static bool mg_rd(block_device_t *bd, u64 lba, u32 count,
                  void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(!mg_scsi(cdb, 10, (u32)(uptr)(o + n * 512), 512, true))
            return false;
    }
    return true;
}
static bool mg_wr(block_device_t *bd, u64 lba, u32 count,
                  const void *in){
    (void)bd;
    const u8 *o = (const u8 *)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2a, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(!mg_scsi(cdb, 10, (u32)(uptr)(o + n * 512), 512, false))
            return false;
    }
    return true;
}

bool megasas_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !megasas_id_match(dv->vendor, dv->device))
            continue;
        u16 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(dv->bar_is_io[b] && dv->bars[b]){
                io = (u16)(dv->bars[b] & ~3ull);
                break;
            }
        if(!io) continue;
        mg_io = io;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        serial_text("[MEGASAS] claim io=");
        serial_hex32(io);
        serial_text("\r\n");
        /* Transition firmware to READY. */
        bool ready = false;
        for(u32 t = 0; t < 2000000u; t++){
            u32 st = inl((u16)(io + MEGASAS_REG_OMSG0));
            if(megasas_state_ready(st)){ ready = true; break; }
            if(megasas_state_operational(st))
                outl((u16)(io + MEGASAS_REG_ODB), 0x07);
            for(u32 d = 0; d < 1000; d++)
                __asm__ volatile("pause");
        }
        serial_text("[MEGASAS] fw omsg0=");
        serial_hex32(inl((u16)(io + MEGASAS_REG_OMSG0)));
        serial_text("\r\n");
        if(!ready){
            serial_text("[MEGASAS] FAIL fw not ready\r\n");
            return false;
        }
        /* DCMD LD list query. */
        for(u32 k = 0; k < sizeof(mg_ldlist); k++) mg_ldlist[k] = 0;
        megasas_dcmd_frame(mg_frame, MEGASAS_DCMD_LD_LIST,
                           (u32)(uptr)mg_ldlist,
                           8 + 64 * 16,
                           (u32)(uptr)mg_frame);
        if(!mg_fire()){
            serial_text("[MEGASAS] FAIL ld list\r\n");
            return false;
        }
        u32 count = megasas_ld_count(mg_ldlist);
        serial_text("[MEGASAS] ld count=");
        serial_hex32(count);
        serial_text("\r\n");
        if(count == 0 || count > 64){
            serial_text("[MEGASAS] FAIL ld count\r\n");
            return false;
        }
        mg_target = 0; mg_lun = 0;
        u64 ld_size = 0;
        bool found = false;
        for(u32 n = 0; n < count; n++){
            const u8 *e = megasas_ld_entry(mg_ldlist, n);
            if(e[4] != 0){           /* state != offline */
                mg_target = e[0];
                mg_lun = e[1];
                ld_size = megasas_get64(e + 8);
                found = true;
                break;
            }
        }
        if(!found){
            serial_text("[MEGASAS] FAIL no online ld\r\n");
            return false;
        }
        serial_text("[MEGASAS] ld target=");
        serial_hex32(mg_target);
        serial_text(" size=");
        serial_hex64(ld_size);
        serial_text("\r\n");
        /* INQUIRY */
        static const u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 64; k++) mg_data[k] = 0;
        if(!mg_scsi(inq, 6, (u32)(uptr)mg_data, 36, true)){
            serial_text("[MEGASAS] FAIL inquiry\r\n");
            return false;
        }
        /* TUR; on unit attention (status 0x2d) clear it with
           REQUEST SENSE and retry. */
        static const u8 tur[6] = {0, 0, 0, 0, 0, 0};
        static const u8 sense[6] = {0x03, 0, 0, 0, 18, 0};
        if(!mg_scsi(tur, 6, 0, 0, true)){
            mg_scsi(sense, 6, (u32)(uptr)mg_data, 18, true);
            /* QEMU firmware keeps answering TUR with status
               0x2d / CHECK CONDITION even after REQUEST SENSE
               (SeaBIOS accepts 0x2d as done); capacity+read
               below are the real readiness proof. */
            if(!mg_scsi(tur, 6, 0, 0, true) && mg_frame[2] != 0x2d){
                serial_text("[MEGASAS] FAIL tur\r\n");
                return false;
            }
        }
        /* READ CAPACITY(10) */
        static const u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 16; k++) mg_data[k] = 0;
        if(!mg_scsi(cap, 10, (u32)(uptr)mg_data, 8, true)){
            serial_text("[MEGASAS] FAIL capacity\r\n");
            return false;
        }
        mg_sectors = (u64)megasas_be32(mg_data) + 1;
        u32 bs = megasas_be32(mg_data + 4);
        serial_text("[MEGASAS] sectors=");
        serial_hex64(mg_sectors);
        serial_text(" block_size=");
        serial_hex32(bs);
        serial_text("\r\n");
        if(mg_sectors == 0 || bs != 512){
            serial_text("[MEGASAS] FAIL geometry\r\n");
            return false;
        }
        /* READ(10) sector 0 */
        static const u8 rd0[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        for(u32 k = 0; k < 512; k++) mg_data[k] = 0;
        if(!mg_scsi(rd0, 10, (u32)(uptr)mg_data, 512, true)){
            serial_text("[MEGASAS] FAIL read0\r\n");
            return false;
        }
        bool magic = mg_data[0] == 'A' && mg_data[1] == 'L' &&
                     mg_data[2] == 'E' && mg_data[3] == 'X' &&
                     mg_data[4] == 'S' && mg_data[5] == '1' &&
                     mg_data[6] == '3' && mg_data[7] == '2';
        serial_text("[MEGASAS] magic=");
        serial_hex32(magic ? 1 : 0);
        serial_text("\r\n");
        if(!magic){
            serial_text("[MEGASAS] FAIL magic\r\n");
            return false;
        }
        static block_device_t bd;
        bd.block_size = 512;
        bd.block_count = mg_sectors;
        bd.read = mg_rd;
        bd.write = mg_wr;
        bd.ctx = 0;
        bd.flush = 0;
        block_register(&bd);
        serial_text("[MEGASAS] PASS ld scsi io"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
