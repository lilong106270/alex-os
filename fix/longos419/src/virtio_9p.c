/* virtio_9p.c - s130 virtio-9p host file sharing, polled.
   Modern transport, request queue 0. Selftest at init:
   Tversion/Tattach/Twalk(hello.txt)/Topen/Tread and compare
   the payload with the rig-injected file content. No device
   is silent; a present device with no answer is loud on
   serial, never fatal. */
#include "virtio_9p.h"
#ifndef V9P_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t v9_mod;
static vring_t v9_q;
static u16 v9_ntf;
static u8 v9_req[512] __attribute__((aligned(16)));
static u8 v9_resp[512] __attribute__((aligned(16)));

/* Submit one 9P message (already sealed in v9_req, len bytes)
   and wait for the response in v9_resp. Returns response
   length or -1. */
static long v9_rpc(u32 len){
    for(u32 i = 0; i < sizeof(v9_resp); i++) v9_resp[i] = 0;
    v9_q.desc[0].addr = (u64)(uptr)v9_req;
    v9_q.desc[0].len = len;
    v9_q.desc[0].flags = VRING_DESC_F_NEXT;
    v9_q.desc[0].next = 1;
    v9_q.desc[1].addr = (u64)(uptr)v9_resp;
    v9_q.desc[1].len = sizeof(v9_resp);
    v9_q.desc[1].flags = VRING_DESC_F_WRITE;
    v9_q.desc[1].next = 0;
    return virtio_modern_submit_wait(&v9_mod, v9_ntf, 0, &v9_q);
}

static u32 v9_stage;
static bool v9_selftest(void){
    u8 *b = v9_req + V9P_HDR_LEN;
    u32 n;
    long r;
    /* Tversion: msize[4] version[s] */
    v9p_put32(b, V9P_MSIZE);
    n = 4 + v9p_put_str(b + 4, "9P2000.u");
    v9_stage = 1;
    r = v9_rpc(v9p_seal(v9_req, V9P_TVERSION, V9P_NOTAG, n));
    if(r < 0 || !v9p_resp_ok(v9_resp, (u32)r, V9P_RVERSION, V9P_NOTAG))
        return false;
    /* Tattach: fid[4] afid[4] aname[s] uname[s] n_uname[4]
       (9P2000.u numeric uid extension) */
    v9p_put32(b, 0);
    v9p_put32(b + 4, V9P_NOFID);
    n = 8 + v9p_put_str(b + 8, "");
    n += v9p_put_str(b + n, "root");
    v9p_put32(b + n, 0);
    n += 4;
    v9_stage = 2;
    r = v9_rpc(v9p_seal(v9_req, V9P_TATTACH, 1, n));
    if(r < 0 || !v9p_resp_ok(v9_resp, (u32)r, V9P_RATTACH, 1))
        return false;
    /* Twalk: fid[4] newfid[4] nwname[2] wname[s]... */
    v9p_put32(b, 0);
    v9p_put32(b + 4, 1);
    v9p_put16(b + 8, 1);
    n = 10 + v9p_put_str(b + 10, "hello.txt");
    v9_stage = 3;
    r = v9_rpc(v9p_seal(v9_req, V9P_TWALK, 2, n));
    if(r < 0 || !v9p_resp_ok(v9_resp, (u32)r, V9P_RWALK, 2) ||
       !v9p_rwalk_ok(v9_resp, (u32)r, 1))
        return false;
    /* Topen: fid[4] mode[1] */
    v9p_put32(b, 1);
    b[4] = 0;
    v9_stage = 4;
    r = v9_rpc(v9p_seal(v9_req, V9P_TOPEN, 3, 5));
    if(r < 0 || !v9p_resp_ok(v9_resp, (u32)r, V9P_ROPEN, 3))
        return false;
    /* Tread: fid[4] offset[8] count[4] */
    v9p_put32(b, 1);
    v9p_put32(b + 4, 0);
    v9p_put32(b + 8, 0);
    v9p_put32(b + 12, 64);
    v9_stage = 5;
    r = v9_rpc(v9p_seal(v9_req, V9P_TREAD, 4, 16));
    if(r < 0 || !v9p_resp_ok(v9_resp, (u32)r, V9P_RREAD, 4))
        return false;
    u32 cnt = v9p_rread_count(v9_resp, (u32)r);
    const char *want = "ALEXS130-9P";
    if(cnt < 11) return false;
    for(u32 i = 0; i < 11; i++)
        if(v9_resp[11 + i] != (u8)want[i]) return false;
    /* Tclunk fid1 (best effort) */
    v9p_put32(b, 1);
    v9_rpc(v9p_seal(v9_req, V9P_TCLUNK, 5, 4));
    return true;
}

bool virtio_9p_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !v9p_id_match(dv->vendor, dv->device)) continue;
        if(!virtio_modern_caps(dv, &v9_mod)) continue;
        virtio_modern_begin(&v9_mod);
        u64 feats = virtio_modern_host_features(&v9_mod);
        virtio_modern_guest_features(&v9_mod,
            (feats & (1ull << 32)) | (feats & V9P_F_MOUNT_TAG));
        if(!virtio_modern_features_ok(&v9_mod)) continue;
        if(!virtio_modern_queue_init(&v9_mod, 0, &v9_q, &v9_ntf))
            continue;
        virtio_modern_driver_ok(&v9_mod);
        char tag[32];
        u32 tl = 0;
        if(feats & V9P_F_MOUNT_TAG){
            u16 tlen = 0;
            virtio_modern_config_read(&v9_mod, 0, &tlen, 2);
            if(tlen > 31) tlen = 31;
            virtio_modern_config_read(&v9_mod, 2, tag, tlen);
            tl = tlen;
        }
        tag[tl] = 0;
        if(v9_selftest()){
            serial_text("[VIRTIO-9P] PASS tag=");
            serial_text(tag);
            serial_text(" file=hello.txt (unverified on real hw)\r\n");
            return true;
        }
        serial_text("[VIRTIO-9P] FAIL tag=");
        serial_text(tag);
        serial_text(" stage=");
        serial_hex32(v9_stage);
        serial_text(" rtype=");
        serial_hex32(v9_resp[4]);
        serial_text("\r\n");
        return false;
    }
    return false;
}
#endif
