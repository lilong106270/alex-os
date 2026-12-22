/* virtio_pmem.c - s130 virtio-pmem persistent memory, polled.
   Modern transport; config start/size locate the region (no
   BAR). Selftest at init: write a magic at the region head,
   read it back, then FLUSH via the request queue; the rig
   checks the host-side backend file. No device is silent; a
   present device is loud, never fatal. */
#include "virtio_pmem.h"
#ifndef VPMEM_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vp_mod;
static vring_t vp_q;
static u16 vp_ntf;
static u8 vp_req[16] __attribute__((aligned(16)));
static u8 vp_resp[16] __attribute__((aligned(16)));

bool virtio_pmem_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vpmem_id_match(dv->vendor, dv->device)) continue;
        if(!virtio_modern_caps(dv, &vp_mod)) continue;
        virtio_modern_begin(&vp_mod);
        u64 feats = virtio_modern_host_features(&vp_mod);
        virtio_modern_guest_features(&vp_mod, feats & (1ull << 32));
        if(!virtio_modern_features_ok(&vp_mod)) continue;
        if(!virtio_modern_queue_init(&vp_mod, 0, &vp_q, &vp_ntf))
            continue;
        virtio_modern_driver_ok(&vp_mod);
        u64 start = 0, size = 0;
        virtio_modern_config_read(&vp_mod, 0, &start, 8);
        virtio_modern_config_read(&vp_mod, 8, &size, 8);
        serial_text("[VIRTIO-PMEM] claim start=");
        serial_hex64(start);
        serial_text(" size=");
        serial_hex64(size);
        serial_text("\r\n");
        if(!vpmem_cfg_ok(start, size)){
            serial_text("[VIRTIO-PMEM] FAIL cfg\r\n");
            return false;
        }
        volatile u8 *pm = (volatile u8 *)(uptr)start;
        const char *m = vpmem_magic();
        for(u32 k = 0; k < VPMEM_MAGIC_LEN; k++){
            pm[k] = (u8)m[k];
            pm[4096 + k] = (u8)m[k];
        }
        __asm__ volatile("mfence" ::: "memory");
        if(!vpmem_magic_ok(pm) || !vpmem_magic_ok(pm + 4096)){
            serial_text("[VIRTIO-PMEM] FAIL readback\r\n");
            return false;
        }
        for(u32 k = 0; k < sizeof(vp_resp); k++) vp_resp[k] = 0xFF;
        vpmem_flush_req(vp_req);
        vp_q.desc[0].addr = (u64)(uptr)vp_req;
        vp_q.desc[0].len = 4;
        vp_q.desc[0].flags = VRING_DESC_F_NEXT;
        vp_q.desc[0].next = 1;
        vp_q.desc[1].addr = (u64)(uptr)vp_resp;
        vp_q.desc[1].len = 4;
        vp_q.desc[1].flags = VRING_DESC_F_WRITE;
        vp_q.desc[1].next = 0;
        long r = virtio_modern_submit_wait(&vp_mod, vp_ntf, 0, &vp_q);
        if(r < 0 || !vpmem_flush_ok(vp_resp, (u32)r)){
            serial_text("[VIRTIO-PMEM] FAIL flush\r\n");
            return false;
        }
        serial_text("[VIRTIO-PMEM] PASS flush ret=0"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
