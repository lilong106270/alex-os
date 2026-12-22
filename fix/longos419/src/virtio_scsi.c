/* virtio_scsi.c - s125 virtio-scsi host (virtio 1.x 5.6), modern
   transport, polled single-flight on request queue 2. Probes LUN 0
   with INQUIRY / READ CAPACITY(10) / READ(10) and registers it as
   a 512-byte block device (read path; write via WRITE(10)). */
#include "virtio_scsi.h"
#include "virtio.h"
#include "pci.h"
#include "block.h"
#include "serial.h"

static virtio_modern_t vs_mod;
static vring_t vs_q;
static u16 vs_ntf;
static bool vs_ok;
static u64 vs_sectors;
static u64 vs_tag;
static u8 vs_req[VSCSI_REQ_SIZE] __attribute__((aligned(16)));
static u8 vs_resp[VSCSI_RESP_SIZE] __attribute__((aligned(16)));
static u8 vs_buf[65536] __attribute__((aligned(4096)));

static void zero(void *p, u32 n){ u8 *x = (u8*)p; for(u32 i=0;i<n;i++) x[i]=0; }

/* One SCSI command. data!=0: device writes data_bytes into vs_buf
   (read) or reads them from vs_buf (write). Returns response byte. */
static int vscsi_cmd(const u8 *cdb, u32 cdb_len, u32 data_bytes, bool write){
    zero(vs_req, sizeof(vs_req)); zero(vs_resp, sizeof(vs_resp));
    vscsi_lun_encode(vs_req, 0, 0);
    u64 tag = ++vs_tag;
    for(u32 i=0;i<8;i++) vs_req[8+i] = (u8)(tag >> (8*i));
    /* task_attr/prio/crn at 16..18 stay 0 (simple, no CRN) */
    for(u32 i=0;i<cdb_len && i<VSCSI_CDB_SIZE;i++) vs_req[19+i] = cdb[i];
    /* Chain order is req, resp, data (virtio 1.x 5.6.6; rig s125
       first run proved resp-last swaps data/resp in QEMU). */
    u32 d = 0;
    vs_q.desc[d].addr = (u64)(uptr)vs_req; vs_q.desc[d].len = VSCSI_REQ_SIZE;
    vs_q.desc[d].flags = VRING_DESC_F_NEXT; vs_q.desc[d].next = (u16)(d+1); d++;
    vs_q.desc[d].addr = (u64)(uptr)vs_resp; vs_q.desc[d].len = VSCSI_RESP_SIZE;
    vs_q.desc[d].flags = VRING_DESC_F_WRITE | (data_bytes ? VRING_DESC_F_NEXT : 0);
    vs_q.desc[d].next = (u16)(d+1); d++;
    if(data_bytes){
        vs_q.desc[d].addr = (u64)(uptr)vs_buf; vs_q.desc[d].len = data_bytes;
        vs_q.desc[d].flags = write ? 0 : VRING_DESC_F_WRITE;
        vs_q.desc[d].next = 0;
    }
    long used = virtio_modern_submit_wait(&vs_mod, vs_ntf, 2, &vs_q);
    if(used < 0) return -1;
    return vs_resp[11];              /* response field offset */
}

static bool vscsi_rw(u64 lba, u32 count, void *buf, bool write){
    if(!vs_ok || count == 0 || count > 128 || lba + count > vs_sectors) return false;
    u8 cdb[10];
    if(write){
        cdb[0]=0x2a; cdb[1]=0;
        cdb[2]=(u8)(lba>>24); cdb[3]=(u8)(lba>>16); cdb[4]=(u8)(lba>>8); cdb[5]=(u8)lba;
        cdb[6]=0; cdb[7]=(u8)(count>>8); cdb[8]=(u8)count; cdb[9]=0;
        for(u32 i=0;i<count*512;i++) vs_buf[i] = ((const u8*)buf)[i];
    } else {
        vscsi_cdb_read10(cdb, (u32)lba, (u16)count);
    }
    if(vscsi_cmd(cdb, 10, count*512, write) != VSCSI_RESP_OK) return false;
    if(vs_resp[10] != 0) return false;   /* SCSI status GOOD */
    if(!write) for(u32 i=0;i<count*512;i++) ((u8*)buf)[i] = vs_buf[i];
    return true;
}
static bool vs_rd(block_device_t *s, u64 l, u32 n, void *b){
    (void)s; if(!b) return false;
    while(n){ u32 c = n > 128 ? 128 : n;
        if(!vscsi_rw(l, c, b, false)) return false;
        l += c; n -= c; b = (u8*)b + (u64)c*512; }
    return true;
}
static bool vs_wr(block_device_t *s, u64 l, u32 n, const void *b){
    (void)s; if(!b) return false;
    while(n){ u32 c = n > 128 ? 128 : n;
        if(!vscsi_rw(l, c, (void*)b, true)) return false;
        l += c; n -= c; b = (const u8*)b + (u64)c*512; }
    return true;
}

bool virtio_scsi_init(void){
    for(u32 i=0;i<pci_count();i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != 0x1AF4) continue;
        if(dv->device != 0x1004 && dv->device != 0x1048) continue;
        if(!virtio_modern_caps(dv, &vs_mod)) continue;
        virtio_modern_begin(&vs_mod);
        u64 feats = virtio_modern_host_features(&vs_mod);
        virtio_modern_guest_features(&vs_mod, feats & (1ull << 32));
        if(!virtio_modern_features_ok(&vs_mod)) continue;
        if(!virtio_modern_queue_init(&vs_mod, 2, &vs_q, &vs_ntf)) continue;
        virtio_modern_driver_ok(&vs_mod);
        vs_ok = true;
        /* INQUIRY */
        u8 cdb[10]; zero(cdb, sizeof(cdb));
        cdb[0]=0x12; cdb[4]=36;
        if(vscsi_cmd(cdb, 6, 36, false) != VSCSI_RESP_OK || vs_resp[10] != 0){
            serial_text("[VIRTIO-SCSI] FAIL inquiry resp="); serial_hex32((u32)vs_resp[11]);
            serial_text(" status="); serial_hex32(vs_resp[10]);
            serial_text(" buf="); for(u32 k=0;k<16;k++) serial_hex32(vs_buf[k]);
            serial_text(" rsp="); for(u32 k=0;k<16;k++) serial_hex32(vs_resp[k]);
            serial_text("\r\n");
            vs_ok = false; return false;
        }
        /* TEST UNIT READY, clearing unit attention once (s122 OHCI
           lesson: first TUR can report sense 6/29). */
        zero(cdb, sizeof(cdb)); cdb[0]=0x00;
        if(vscsi_cmd(cdb, 6, 0, false) != VSCSI_RESP_OK || vs_resp[10] != 0){
            zero(cdb, sizeof(cdb)); cdb[0]=0x03; cdb[4]=18;   /* REQUEST SENSE */
            vscsi_cmd(cdb, 6, 18, false);
            zero(cdb, sizeof(cdb)); cdb[0]=0x00;
            vscsi_cmd(cdb, 6, 0, false);
        }
        /* READ CAPACITY(10) */
        zero(cdb, sizeof(cdb)); cdb[0]=0x25;
        if(vscsi_cmd(cdb, 10, 8, false) != VSCSI_RESP_OK || vs_resp[10] != 0){
            serial_text("[VIRTIO-SCSI] FAIL capacity resp="); serial_hex32((u32)vs_resp[11]);
            serial_text(" status="); serial_hex32(vs_resp[10]);
            serial_text(" buf="); for(u32 k=0;k<8;k++) serial_hex32(vs_buf[k]);
            serial_text("\r\n"); vs_ok = false; return false;
        }
        vs_sectors = vscsi_capacity_sectors(vs_buf);
        if(!vs_sectors){
            serial_text("[VIRTIO-SCSI] FAIL capacity parse\r\n"); vs_ok = false; return false;
        }
        /* READ(10) sector 0 + magic check (rig writes ALEXS125) */
        static u8 sec0[512];
        bool rdok = vs_rd(0, 0, 1, sec0);
        const char *magic = "ALEXS125"; bool mok = rdok;
        for(u32 k=0;k<8;k++) if(sec0[k] != (u8)magic[k]) mok = false;
        block_device_t bd = {0, 512, vs_sectors, vs_rd, vs_wr, 0, 0};
        if(!block_register(&bd)){
            serial_text("[VIRTIO-SCSI] FAIL block registry full\r\n"); return false;
        }
        serial_text("[VIRTIO-SCSI] PASS sectors="); serial_hex64(vs_sectors);
        serial_text(" magic="); serial_hex32(mok ? 1 : 0); serial_text("\r\n");
        return true;
    }
    return false;
}
