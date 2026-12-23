/* virtio_iommu.c - s139 virtio-iommu, polled.
   Modern transport, request queue 0 (event queue 1
   initialized, no fault buffers posted). Selftest at
   init: config readback, ATTACH a domain to an endpoint
   (candidates tried in order, the accepted one printed),
   MAP/UNMAP one page, PROBE when offered, DETACH; every
   status must be S_OK. No device is silent; a present
   device that fails a step is loud, never fatal.
   Clean implementation from the virtio-iommu request
   layout. */
#include "virtio_iommu.h"
#ifndef VIOMMU_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vi_mod;
static vring_t vi_req_q, vi_evt_q;
static u16 vi_req_ntf, vi_evt_ntf;
static u8 vi_req[128] __attribute__((aligned(16)));
static u8 vi_tail[4] __attribute__((aligned(16)));
static u8 vi_props[512] __attribute__((aligned(16)));
static u8 vi_page[4096] __attribute__((aligned(4096)));

static void vi_desc(vring_t *q, u32 i, void *buf, u32 len,
                    u16 flags, u16 next){
    q->desc[i].addr = (u64)(uptr)buf;
    q->desc[i].len = len;
    q->desc[i].flags = flags;
    q->desc[i].next = next;
}

/* Submit vi_req[0..len) + writable tail; return status
   byte or 0xFF on transport failure. */
static u32 vi_submit(u32 len){
    vi_tail[0] = 0xFF;
    vi_desc(&vi_req_q, 0, vi_req, len, VRING_DESC_F_NEXT, 1);
    vi_desc(&vi_req_q, 1, vi_tail, 4, VRING_DESC_F_WRITE, 0);
    long r = virtio_modern_submit_wait(&vi_mod, vi_req_ntf,
                                       0, &vi_req_q);
    if(r < 0) return 0xFF;
    return vi_tail[0];
}

bool virtio_iommu_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !viommu_id_match(dv->vendor, dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vi_mod)){
            serial_text("[VIRTIO-IOMMU] FAIL caps\r\n");
            return false;
        }
        virtio_modern_begin(&vi_mod);
        u64 feats = virtio_modern_host_features(&vi_mod);
        u64 want = (1ull << 32) |
                   (1ull << VIOMMU_F_INPUT_RANGE) |
                   (1ull << VIOMMU_F_DOMAIN_RANGE) |
                   (1ull << VIOMMU_F_MAP_UNMAP) |
                   (1ull << VIOMMU_F_PROBE);
        virtio_modern_guest_features(&vi_mod, feats & want);
        if(!virtio_modern_features_ok(&vi_mod)){
            serial_text("[VIRTIO-IOMMU] FAIL features_ok\r\n");
            return false;
        }
        u64 page_mask = 0, in_start = 0, in_end = 0;
        u32 dom_start = 0, dom_end = 0, probe_size = 0;
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_PAGE_MASK,
                                  &page_mask, 8);
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_INPUT_START,
                                  &in_start, 8);
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_INPUT_END,
                                  &in_end, 8);
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_DOMAIN_START,
                                  &dom_start, 4);
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_DOMAIN_END,
                                  &dom_end, 4);
        virtio_modern_config_read(&vi_mod, VIOMMU_CFG_PROBE_SIZE,
                                  &probe_size, 4);
        serial_text("[VIRTIO-IOMMU] claim feats=");
        serial_hex64(feats);
        serial_text(" page_mask="); serial_hex64(page_mask);
        serial_text(" in_end="); serial_hex64(in_end);
        serial_text(" dom_end="); serial_hex32(dom_end);
        serial_text(" probe_size="); serial_hex32(probe_size);
        serial_text("\r\n");
        if(!page_mask || probe_size > sizeof(vi_props)){
            serial_text("[VIRTIO-IOMMU] FAIL cfg\r\n");
            return false;
        }
        if(!virtio_modern_queue_init(&vi_mod, 0, &vi_req_q,
                                     &vi_req_ntf) ||
           !virtio_modern_queue_init(&vi_mod, 1, &vi_evt_q,
                                     &vi_evt_ntf)){
            serial_text("[VIRTIO-IOMMU] FAIL queues\r\n");
            return false;
        }
        virtio_modern_driver_ok(&vi_mod);
        /* Endpoint candidates: synthetic, zero, then the
           edu device requester id when present. */
        u32 cand[3] = {0x139u, 0u, 0xFFFFFFFFu};
        for(u32 k = 0; k < pci_count(); k++){
            const pci_device_t *e = pci_device(k);
            if(e && e->vendor == 0x1234 && e->device == 0x11e8)
                cand[2] = ((u32)e->bus << 8) |
                          ((u32)e->dev << 3) | e->func;
        }
        u32 endpoint = 0xFFFFFFFFu, st = 0xFF;
        for(u32 k = 0; k < 3; k++){
            if(cand[k] == 0xFFFFFFFFu) continue;
            viommu_attach_req(vi_req, 1, cand[k], 0);
            st = vi_submit(VIOMMU_ATTACH_LEN);
            serial_text("[VIRTIO-IOMMU] attach ep=");
            serial_hex32(cand[k]);
            serial_text(" status="); serial_hex32(st);
            serial_text("\r\n");
            if(viommu_status_ok((u8)st)){
                endpoint = cand[k];
                break;
            }
        }
        if(endpoint == 0xFFFFFFFFu){
            serial_text("[VIRTIO-IOMMU] FAIL attach\r\n");
            return false;
        }
        viommu_map_req(vi_req, 1, 0x1000000ull, 0x1000FFFull,
                       (u64)(uptr)vi_page,
                       VIOMMU_MAP_F_READ | VIOMMU_MAP_F_WRITE);
        u32 st_map = vi_submit(VIOMMU_MAP_LEN);
        viommu_unmap_req(vi_req, 1, 0x1000000ull, 0x1000FFFull);
        u32 st_unmap = vi_submit(VIOMMU_UNMAP_LEN);
        u32 st_probe = 0xFE; /* not offered marker */
        if(feats & (1ull << VIOMMU_F_PROBE)){
            for(u32 k = 0; k < sizeof(vi_props); k++)
                vi_props[k] = 0xFF;
            viommu_probe_req(vi_req, endpoint);
            vi_tail[0] = 0xFF;
            vi_desc(&vi_req_q, 0, vi_req, VIOMMU_PROBE_HEAD_LEN,
                    VRING_DESC_F_NEXT, 1);
            vi_desc(&vi_req_q, 1, vi_props,
                    probe_size ? probe_size : 8,
                    VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
            vi_desc(&vi_req_q, 2, vi_tail, 4,
                    VRING_DESC_F_WRITE, 0);
            long r = virtio_modern_submit_wait(&vi_mod,
                                               vi_req_ntf, 0,
                                               &vi_req_q);
            st_probe = r < 0 ? 0xFF : vi_tail[0];
        }
        viommu_detach_req(vi_req, 1, endpoint);
        u32 st_detach = vi_submit(VIOMMU_DETACH_LEN);
        serial_text("[VIRTIO-IOMMU] map=");
        serial_hex32(st_map);
        serial_text(" unmap="); serial_hex32(st_unmap);
        serial_text(" probe="); serial_hex32(st_probe);
        serial_text(" detach="); serial_hex32(st_detach);
        serial_text(" ep="); serial_hex32(endpoint);
        serial_text("\r\n");
        if(!viommu_status_ok((u8)st_map) ||
           !viommu_status_ok((u8)st_unmap) ||
           !(st_probe == 0xFE || viommu_status_ok((u8)st_probe)) ||
           !viommu_status_ok((u8)st_detach)){
            serial_text("[VIRTIO-IOMMU] FAIL sequence\r\n");
            return false;
        }
        serial_text("[VIRTIO-IOMMU] PASS attach+map+unmap+probe"
                    "+detach (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
