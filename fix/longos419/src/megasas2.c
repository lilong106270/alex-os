/* megasas2.c - s133 LSI MegaRAID SAS 2108 (gen2 MFI), polled.
   Same selftest shape as s132 gen1: firmware to READY, DCMD
   LD list, INQUIRY/TUR/READ CAPACITY/READ(10) sector 0,
   registers a 512B block device. No device is silent; a
   present device is loud, never fatal. */
#include "megasas2.h"
#ifndef MEGASAS2_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static u8 mg2_frame[256] __attribute__((aligned(256)));
static u8 mg2_data[4096] __attribute__((aligned(16)));
static u8 mg2_ldlist[2048] __attribute__((aligned(16)));
static uptr mg2_mmio;
static u8 mg2_target, mg2_lun;
static u64 mg2_sectors;

static u32 mg2_rd(u32 off){
    return *(volatile u32 *)(mg2_mmio + off);
}
static void mg2_wr(u32 off, u32 v){
    *(volatile u32 *)(mg2_mmio + off) = v;
}

static bool mg2_fire(void){
    __asm__ volatile("mfence" ::: "memory");
    mg2_wr(MEGASAS2_REG_IQP,
           megasas_iqp_value((u32)(uptr)mg2_frame, 1));
    for(u32 t = 0; t < 60000000u; t++){
        if(megasas_frame_done(mg2_frame)){
            if(megasas_frame_ok(mg2_frame)) return true;
            serial_text("[MEGASAS2] frame status=");
            serial_hex32(mg2_frame[2]);
            serial_text(" scsi=");
            serial_hex32(mg2_frame[3]);
            serial_text("\r\n");
            return false;
        }
        __asm__ volatile("pause");
    }
    serial_text("[MEGASAS2] frame timeout\r\n");
    return false;
}

static bool mg2_scsi(const u8 *cdb, u32 cdb_len, u32 data_pa,
                     u32 data_len, bool dir_in){
    megasas_pthru_frame(mg2_frame, mg2_target, mg2_lun, cdb,
                        cdb_len, data_pa, data_len, dir_in,
                        (u32)(uptr)mg2_frame);
    return mg2_fire();
}

static bool mg2_rd_blk(block_device_t *bd, u64 lba, u32 count,
                       void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(!mg2_scsi(cdb, 10, (u32)(uptr)(o + n * 512), 512,
                     true))
            return false;
    }
    return true;
}
static bool mg2_wr_blk(block_device_t *bd, u64 lba, u32 count,
                       const void *in){
    (void)bd;
    const u8 *o = (const u8 *)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2a, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(!mg2_scsi(cdb, 10, (u32)(uptr)(o + n * 512), 512,
                     false))
            return false;
    }
    return true;
}

bool megasas2_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !megasas2_id_match(dv->vendor, dv->device))
            continue;
        uptr mmio = 0;
        for(u32 b = 0; b < 6; b++)
            if(!dv->bar_is_io[b] && dv->bars[b]){
                mmio = (uptr)(dv->bars[b] & ~0xfull);
                break;
            }
        if(!mmio) continue;
        mg2_mmio = mmio;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        serial_text("[MEGASAS2] claim mmio=");
        serial_hex64(mmio);
        serial_text("\r\n");
        bool ready = false;
        for(u32 t = 0; t < 200000u; t++){
            u32 st = mg2_rd(MEGASAS2_REG_OMSG0);
            if(megasas_state_ready(st)){ ready = true; break; }
            if(megasas_state_operational(st))
                mg2_wr(MEGASAS2_REG_ODB, 0x07);
            for(u32 d = 0; d < 1000; d++)
                __asm__ volatile("pause");
        }
        serial_text("[MEGASAS2] fw omsg0=");
        serial_hex32(mg2_rd(MEGASAS2_REG_OMSG0));
        serial_text("\r\n");
        if(!ready){
            serial_text("[MEGASAS2] FAIL fw not ready\r\n");
            return false;
        }
        for(u32 k = 0; k < sizeof(mg2_ldlist); k++)
            mg2_ldlist[k] = 0;
        /* s132 lesson: DCMD target_id 0xFF and data_xfer_len
           exactly the LD-list structure length 1032. */
        megasas_dcmd_frame(mg2_frame, MEGASAS_DCMD_LD_LIST,
                           (u32)(uptr)mg2_ldlist, 8 + 64 * 16,
                           (u32)(uptr)mg2_frame);
        if(!mg2_fire()){
            serial_text("[MEGASAS2] FAIL ld list\r\n");
            return false;
        }
        u32 count = megasas_ld_count(mg2_ldlist);
        serial_text("[MEGASAS2] ld count=");
        serial_hex32(count);
        serial_text("\r\n");
        if(count == 0 || count > 64){
            serial_text("[MEGASAS2] FAIL ld count\r\n");
            return false;
        }
        mg2_target = 0; mg2_lun = 0;
        u64 ld_size = 0;
        bool found = false;
        for(u32 n = 0; n < count; n++){
            const u8 *e = megasas_ld_entry(mg2_ldlist, n);
            if(e[4] != 0){
                mg2_target = e[0];
                mg2_lun = e[1];
                ld_size = megasas_get64(e + 8);
                found = true;
                break;
            }
        }
        if(!found){
            serial_text("[MEGASAS2] FAIL no online ld\r\n");
            return false;
        }
        serial_text("[MEGASAS2] ld target=");
        serial_hex32(mg2_target);
        serial_text(" size=");
        serial_hex64(ld_size);
        serial_text("\r\n");
        static const u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 64; k++) mg2_data[k] = 0;
        if(!mg2_scsi(inq, 6, (u32)(uptr)mg2_data, 36, true)){
            serial_text("[MEGASAS2] FAIL inquiry\r\n");
            return false;
        }
        static const u8 tur[6] = {0, 0, 0, 0, 0, 0};
        static const u8 sense[6] = {0x03, 0, 0, 0, 18, 0};
        if(!mg2_scsi(tur, 6, 0, 0, true)){
            mg2_scsi(sense, 6, (u32)(uptr)mg2_data, 18, true);
            if(!mg2_scsi(tur, 6, 0, 0, true) &&
               mg2_frame[2] != 0x2d){
                serial_text("[MEGASAS2] FAIL tur\r\n");
                return false;
            }
        }
        static const u8 cap[10] = {0x25,0,0,0,0,0,0,0,0,0};
        for(u32 k = 0; k < 16; k++) mg2_data[k] = 0;
        if(!mg2_scsi(cap, 10, (u32)(uptr)mg2_data, 8, true)){
            serial_text("[MEGASAS2] FAIL capacity\r\n");
            return false;
        }
        mg2_sectors = (u64)megasas_be32(mg2_data) + 1;
        u32 bs = megasas_be32(mg2_data + 4);
        serial_text("[MEGASAS2] sectors=");
        serial_hex64(mg2_sectors);
        serial_text(" block_size=");
        serial_hex32(bs);
        serial_text("\r\n");
        if(mg2_sectors == 0 || bs != 512){
            serial_text("[MEGASAS2] FAIL geometry\r\n");
            return false;
        }
        static const u8 rd0[10] = {0x28,0,0,0,0,0,0,0,1,0};
        for(u32 k = 0; k < 512; k++) mg2_data[k] = 0;
        if(!mg2_scsi(rd0, 10, (u32)(uptr)mg2_data, 512, true)){
            serial_text("[MEGASAS2] FAIL read0\r\n");
            return false;
        }
        bool magic = mg2_data[0] == 'A' && mg2_data[1] == 'L' &&
                     mg2_data[2] == 'E' && mg2_data[3] == 'X' &&
                     mg2_data[4] == 'S' && mg2_data[5] == '1' &&
                     mg2_data[6] == '3' && mg2_data[7] == '3';
        serial_text("[MEGASAS2] magic=");
        serial_hex32(magic ? 1 : 0);
        serial_text("\r\n");
        if(!magic){
            serial_text("[MEGASAS2] FAIL magic\r\n");
            return false;
        }
        static block_device_t bd;
        bd.block_size = 512;
        bd.block_count = mg2_sectors;
        bd.read = mg2_rd_blk;
        bd.write = mg2_wr_blk;
        bd.ctx = 0;
        bd.flush = 0;
        block_register(&bd);
        serial_text("[MEGASAS2] PASS ld scsi io"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
