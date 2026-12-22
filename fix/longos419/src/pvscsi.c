/* pvscsi.c - s131 VMware PVSCSI HBA, polled single-flight.
   SETUP_RINGS with 1-page req/cmp rings, then INQUIRY, TUR,
   READ CAPACITY and READ(10) of sector 0 as the selftest;
   registers a 512B block device. No device is silent; a
   present device is loud, never fatal. */
#include "pvscsi.h"
#ifndef PVSCSI_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "block.h"

static u8 pv_state[4096] __attribute__((aligned(4096)));
static u8 pv_req[4096] __attribute__((aligned(4096)));
static u8 pv_cmp[4096] __attribute__((aligned(4096)));
static u8 pv_data[4096] __attribute__((aligned(16)));
static u8 pv_sense[64] __attribute__((aligned(16)));
static uptr pv_mmio;
static u64 pv_sectors;
static u32 pv_ctx;

static u32 pv_rd32(u32 off){
    return *(volatile u32 *)(pv_mmio + off);
}
static void pv_wr32(u32 off, u32 v){
    *(volatile u32 *)(pv_mmio + off) = v;
}
static volatile u32 *pv_st(u32 off){
    return (volatile u32 *)(pv_state + off);
}

/* One SCSI command, target 0 LUN 0. Returns completion dataLen
   or -1. data buffer is pv_data unless data_pa given. */
static long pv_cmd(const u8 *cdb, u32 cdb_len, u32 flags,
                   u64 data_pa, u32 data_len, bool rw){
    u32 prod = *pv_st(0);
    u8 *desc = pv_req + (prod & 31) * 128;
    u64 ctx = ++pv_ctx;
    for(u32 k = 0; k < sizeof(pv_sense); k++) pv_sense[k] = 0;
    pvscsi_req_desc(desc, ctx, data_pa, data_len,
                    (u64)(uptr)pv_sense, flags, cdb, cdb_len, 0);
    __asm__ volatile("mfence" ::: "memory");
    *pv_st(0) = prod + 1;
    pv_wr32(rw ? 0x4018 : 0x3014, 0);
    for(u32 t = 0; t < 20000000u; t++){
        if(*pv_st(12) != *pv_st(16)){
            u8 *cmp = pv_cmp + (*pv_st(16) & 127) * 32;
            long len = (long)pvscsi_get64(cmp + 8);
            bool ok = pvscsi_cmp_ok(cmp, ctx);
            u32 host = (u32)(cmp[20] | (cmp[21] << 8));
            u32 scsi = (u32)(cmp[22] | (cmp[23] << 8));
            *pv_st(16) = *pv_st(16) + 1;
            if(!ok){
                serial_text("[PVSCSI] cmp host=");
                serial_hex32(host);
                serial_text(" scsi="); serial_hex32(scsi);
                serial_text("\r\n");
                return -1;
            }
            return len;
        }
        __asm__ volatile("pause");
    }
    serial_text("[PVSCSI] cmp timeout\r\n");
    return -1;
}

static bool pv_rd(block_device_t *bd, u64 lba, u32 count, void *out){
    (void)bd;
    u8 *o = (u8 *)out;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(pv_cmd(cdb, 10, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)(o + n * 512), 512, true) < 0)
            return false;
    }
    return true;
}
static bool pv_wr(block_device_t *bd, u64 lba, u32 count,
                  const void *in){
    (void)bd;
    const u8 *o = (const u8 *)in;
    for(u32 n = 0; n < count; n++){
        u8 cdb[10] = {0x2a, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        u32 l = (u32)(lba + n);
        cdb[2] = (u8)(l >> 24); cdb[3] = (u8)(l >> 16);
        cdb[4] = (u8)(l >> 8); cdb[5] = (u8)l;
        if(pv_cmd(cdb, 10, PVSCSI_FLAG_DIR_TODEVICE,
                  (u64)(uptr)(o + n * 512), 512, true) < 0)
            return false;
    }
    return true;
}

bool pvscsi_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pvscsi_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || dv->bars[0] == 0) continue;
        pv_mmio = (uptr)(dv->bars[0] & ~0xfull);
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        pv_ctx = 0;
        for(u32 k = 0; k < 4096; k++){
            pv_state[k] = 0; pv_req[k] = 0; pv_cmp[k] = 0;
        }
        serial_text("[PVSCSI] claim mmio=");
        serial_hex64(pv_mmio);
        serial_text("\r\n");
        static u8 setup[PVSCSI_SETUP_DWORDS * 4];
        pvscsi_setup_rings_desc(setup, (u64)(uptr)pv_state,
                                (u64)(uptr)pv_req,
                                (u64)(uptr)pv_cmp);
        pv_wr32(0x0, PVSCSI_CMD_SETUP_RINGS);
        u32 want = pv_rd32(0x8);
        serial_text("[PVSCSI] setup status=");
        serial_hex32(want);
        serial_text("\r\n");
        for(u32 k = 0; k < PVSCSI_SETUP_DWORDS; k++)
            pv_wr32(0x4, pvscsi_get32(setup + k * 4));
        __asm__ volatile("mfence" ::: "memory");
        /* INQUIRY */
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) pv_data[k] = 0;
        if(pv_cmd(inq, 6, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)pv_data, 36, false) < 0){
            serial_text("[PVSCSI] FAIL inquiry\r\n");
            return false;
        }
        serial_text("[PVSCSI] inquiry type=");
        serial_hex32(pv_data[0] & 0x1f);
        serial_text("\r\n");
        u8 tur[6] = {0, 0, 0, 0, 0, 0};
        if(pv_cmd(tur, 6, PVSCSI_FLAG_DIR_NONE, 0, 0, false) < 0){
            /* Unit attention once: REQUEST SENSE then TUR again. */
            u8 rs[6] = {0x03, 0, 0, 0, 18, 0};
            pv_cmd(rs, 6, PVSCSI_FLAG_DIR_TOHOST,
                   (u64)(uptr)pv_data, 18, false);
            if(pv_cmd(tur, 6, PVSCSI_FLAG_DIR_NONE, 0, 0,
                      false) < 0){
                serial_text("[PVSCSI] FAIL tur\r\n");
                return false;
            }
        }
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) pv_data[k] = 0;
        if(pv_cmd(cap, 10, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)pv_data, 8, false) < 0){
            serial_text("[PVSCSI] FAIL capacity\r\n");
            return false;
        }
        u32 last = pvscsi_be32(pv_data);
        u32 blksz = pvscsi_be32(pv_data + 4);
        pv_sectors = (u64)last + 1;
        serial_text("[PVSCSI] capacity sectors=");
        serial_hex64(pv_sectors);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        if(blksz != 512 || pv_sectors == 0){
            serial_text("[PVSCSI] FAIL geometry\r\n");
            return false;
        }
        static u8 sec0[512];
        for(u32 k = 0; k < 512; k++) sec0[k] = 0;
        bool rdok = pv_rd(0, 0, 1, sec0);
        const char *magic = "ALEXS131";
        bool mok = rdok;
        for(u32 k = 0; k < 8; k++)
            if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, pv_sectors, pv_rd, pv_wr, 0, 0};
        if(!block_register(&bd)){
            serial_text("[PVSCSI] FAIL block registry full\r\n");
            return false;
        }
        serial_text("[PVSCSI] PASS sectors=");
        serial_hex64(pv_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0);
        serial_text(" (unverified on real hw)\r\n");
        return mok;
    }
    return false;
}
#endif
