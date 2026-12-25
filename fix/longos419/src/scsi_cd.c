/* scsi_cd.c - s161 SCSI CD-ROM on the second
   PVSCSI controller, polled single-flight.
   SETUP_RINGS with 1-page req/cmp rings (own
   pages, pvscsi.h helpers), then INQUIRY (type 5),
   TUR, READ CAPACITY (2048) and READ(10) of LBA0
   as the selftest. Silent when no second PVSCSI
   controller exists; a present one is loud,
   never fatal. */
#include "scsi_cd.h"
#ifndef SCSI_CD_HOST_TEST
#include "pci.h"
#include "pvscsi.h"
#include "serial.h"

static u8 sc_state[4096] __attribute__((aligned(4096)));
static u8 sc_req[4096] __attribute__((aligned(4096)));
static u8 sc_cmp[4096] __attribute__((aligned(4096)));
static u8 sc_data[4096] __attribute__((aligned(16)));
static u8 sc_sense[64] __attribute__((aligned(16)));
static uptr sc_mmio;
static u32 sc_ctx;

static u32 sc_rd32(u32 off){
    return *(volatile u32 *)(sc_mmio + off);
}
static void sc_wr32(u32 off, u32 v){
    *(volatile u32 *)(sc_mmio + off) = v;
}
static volatile u32 *sc_st(u32 off){
    return (volatile u32 *)(sc_state + off);
}

/* One SCSI command, target 0 LUN 0. Returns
   completion dataLen or -1. */
static long sc_cmd(const u8 *cdb, u32 cdb_len, u32 flags,
                   u64 data_pa, u32 data_len, bool rw){
    u32 prod = *sc_st(0);
    u8 *desc = sc_req + (prod & 31) * 128;
    u64 ctx = ++sc_ctx;
    for(u32 k = 0; k < sizeof(sc_sense); k++) sc_sense[k] = 0;
    pvscsi_req_desc(desc, ctx, data_pa, data_len,
                    (u64)(uptr)sc_sense, flags, cdb, cdb_len, 0);
    __asm__ volatile("mfence" ::: "memory");
    *sc_st(0) = prod + 1;
    sc_wr32(rw ? 0x4018 : 0x3014, 0);
    for(u32 t = 0; t < 20000000u; t++){
        if(*sc_st(12) != *sc_st(16)){
            u8 *cmp = sc_cmp + (*sc_st(16) & 127) * 32;
            long len = (long)pvscsi_get64(cmp + 8);
            bool ok = pvscsi_cmp_ok(cmp, ctx);
            u32 host = (u32)(cmp[20] | (cmp[21] << 8));
            u32 scsi = (u32)(cmp[22] | (cmp[23] << 8));
            *sc_st(16) = *sc_st(16) + 1;
            if(!ok){
                serial_text("[SCSI-CD] cmp host=");
                serial_hex32(host);
                serial_text(" scsi="); serial_hex32(scsi);
                serial_text("\r\n");
                return -1;
            }
            return len;
        }
        __asm__ volatile("pause");
    }
    serial_text("[SCSI-CD] cmp timeout\r\n");
    return -1;
}

bool scsi_cd_init(void){
    u32 seen = 0;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pvscsi_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || dv->bars[0] == 0) continue;
        if(++seen < 2) continue;   /* first is pvscsi.c's */
        sc_mmio = (uptr)(dv->bars[0] & ~0xfull);
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        sc_ctx = 0;
        for(u32 k = 0; k < 4096; k++){
            sc_state[k] = 0; sc_req[k] = 0; sc_cmp[k] = 0;
        }
        serial_text("[SCSI-CD] claim mmio=");
        serial_hex64(sc_mmio);
        serial_text("\r\n");
        static u8 setup[PVSCSI_SETUP_DWORDS * 4];
        pvscsi_setup_rings_desc(setup, (u64)(uptr)sc_state,
                                (u64)(uptr)sc_req,
                                (u64)(uptr)sc_cmp);
        sc_wr32(0x0, PVSCSI_CMD_SETUP_RINGS);
        u32 want = sc_rd32(0x8);
        serial_text("[SCSI-CD] setup status=");
        serial_hex32(want);
        serial_text("\r\n");
        for(u32 k = 0; k < PVSCSI_SETUP_DWORDS; k++)
            sc_wr32(0x4, pvscsi_get32(setup + k * 4));
        __asm__ volatile("mfence" ::: "memory");
        /* INQUIRY */
        u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
        for(u32 k = 0; k < 36; k++) sc_data[k] = 0;
        if(sc_cmd(inq, 6, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)sc_data, 36, false) < 0){
            serial_text("[SCSI-CD] FAIL inquiry\r\n");
            return false;
        }
        u8 inq0 = sc_data[0];
        serial_text("[SCSI-CD] inquiry type=");
        serial_hex32(inq0 & 0x1f);
        serial_text("\r\n");
        u8 tur[6] = {0, 0, 0, 0, 0, 0};
        if(sc_cmd(tur, 6, PVSCSI_FLAG_DIR_NONE, 0, 0, false) < 0){
            /* Unit attention once: REQUEST SENSE then
               TUR again. */
            u8 rs[6] = {0x03, 0, 0, 0, 18, 0};
            sc_cmd(rs, 6, PVSCSI_FLAG_DIR_TOHOST,
                   (u64)(uptr)sc_data, 18, false);
            if(sc_cmd(tur, 6, PVSCSI_FLAG_DIR_NONE, 0, 0,
                      false) < 0){
                serial_text("[SCSI-CD] FAIL tur\r\n");
                return false;
            }
        }
        u8 cap[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for(u32 k = 0; k < 8; k++) sc_data[k] = 0;
        if(sc_cmd(cap, 10, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)sc_data, 8, false) < 0){
            serial_text("[SCSI-CD] FAIL capacity\r\n");
            return false;
        }
        u32 last = pvscsi_be32(sc_data);
        u32 blksz = pvscsi_be32(sc_data + 4);
        serial_text("[SCSI-CD] capacity blocks=");
        serial_hex64((u64)last + 1);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text("\r\n");
        /* READ(10) LBA0, one 2048B block. */
        u8 rd[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0};
        for(u32 k = 0; k < SCSI_CD_BLKSZ; k++) sc_data[k] = 0;
        if(sc_cmd(rd, 10, PVSCSI_FLAG_DIR_TOHOST,
                  (u64)(uptr)sc_data, SCSI_CD_BLKSZ, true) < 0){
            serial_text("[SCSI-CD] FAIL read\r\n");
            return false;
        }
        bool ok = scsi_cd_face_ok(inq0, blksz, sc_data);
        serial_text("[SCSI-CD] type=");
        serial_hex32(inq0 & 0x1f);
        serial_text(" blksz="); serial_hex32(blksz);
        serial_text(ok ? " PASS (unverified on real hw)\r\n"
                       : " FAIL face (unverified on real hw)\r\n");
        return ok;
    }
    return false;   /* no second controller: silent */
}
#endif
