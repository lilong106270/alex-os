/* virtio_balloon.c - s125 virtio-balloon (virtio 1.x 5.5), modern
   transport, polled. Selftest: inflate VBALLOON_PAGES pages,
   publish actual, deflate them back, actual=0, then one stats
   queue request. Pages are a static identity-mapped arena; the
   driver owns them for the whole round trip. */
#include "virtio_balloon.h"
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vb_mod;
static vring_t vb_inflate, vb_deflate, vb_stats;
static u16 vb_in_ntf, vb_de_ntf, vb_st_ntf;
static u8 vb_pages[VBALLOON_PAGES][4096] __attribute__((aligned(4096)));
static u32 vb_pfns[VBALLOON_PAGES] __attribute__((aligned(16)));
static u8 vb_statbuf[256] __attribute__((aligned(16)));

static void zero(void *p, u32 n){ u8 *x = (u8*)p; for(u32 i=0;i<n;i++) x[i]=0; }
static u32 cfg32(u32 off){ u32 v = 0; virtio_modern_config_read(&vb_mod, off, &v, 4); return v; }
static void cfg32_wr(u32 off, u32 v){ virtio_modern_config_write(&vb_mod, off, &v, 4); }

static bool vb_submit(vring_t *q, u16 ntf, u16 qsel, void *buf, u32 len, bool dev_write){
    q->desc[0].addr = (u64)(uptr)buf; q->desc[0].len = len;
    q->desc[0].flags = dev_write ? VRING_DESC_F_WRITE : 0; q->desc[0].next = 0;
    return virtio_modern_submit_wait(&vb_mod, ntf, qsel, q) >= 0;
}

bool virtio_balloon_init(void){
    for(u32 i=0;i<pci_count();i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != 0x1AF4) continue;
        if(dv->device != 0x1002 && dv->device != 0x1045) continue;
        if(!virtio_modern_caps(dv, &vb_mod)) continue;
        virtio_modern_begin(&vb_mod);
        u64 feats = virtio_modern_host_features(&vb_mod);
        u64 want = (feats & (1ull << 32)) | (feats & VBALLOON_F_STATS_VQ);
        virtio_modern_guest_features(&vb_mod, want);
        if(!virtio_modern_features_ok(&vb_mod)) continue;
        if(!virtio_modern_queue_init(&vb_mod, 0, &vb_inflate, &vb_in_ntf)) continue;
        if(!virtio_modern_queue_init(&vb_mod, 1, &vb_deflate, &vb_de_ntf)) continue;
        bool has_stats = (want & VBALLOON_F_STATS_VQ) != 0;
        if(has_stats && !virtio_modern_queue_init(&vb_mod, 2, &vb_stats, &vb_st_ntf))
            has_stats = false;
        virtio_modern_driver_ok(&vb_mod);
        u32 num_pages = cfg32(0);
        for(u32 k=0;k<VBALLOON_PAGES;k++)
            vb_pfns[k] = vballoon_pfn((u64)(uptr)vb_pages[k]);
        bool ok = vb_submit(&vb_inflate, vb_in_ntf, 0, vb_pfns,
                            VBALLOON_PAGES*4, false);
        if(ok) cfg32_wr(4, VBALLOON_PAGES);
        u32 actual_in = cfg32(4);
        bool ok2 = vb_submit(&vb_deflate, vb_de_ntf, 1, vb_pfns,
                             VBALLOON_PAGES*4, false);
        if(ok2) cfg32_wr(4, 0);
        u32 actual_out = cfg32(4);
        long stat_used = -1;
        if(has_stats){
            /* Stats buffers are filled BY THE GUEST (tag u16 +
               value u64 per entry, spec 5.5.5) and consumed by the
               device when the host asks (guest-stats-polling-
               interval); posting an empty buffer completes with
               len 0 (s126 rig evidence). Values are arena-scoped:
               no PMM total API exists yet. */
            zero(vb_statbuf, sizeof(vb_statbuf));
            {
                const u16 tags[3] = {4, 5, 6}; /* free/total/avail */
                for(u32 e = 0; e < 3; e++){
                    u8 *p = vb_statbuf + e * 10;
                    u64 v = (u64)VBALLOON_PAGES * 4096;
                    p[0] = (u8)tags[e]; p[1] = (u8)(tags[e] >> 8);
                    for(u32 b = 0; b < 8; b++) p[2 + b] = (u8)(v >> (8 * b));
                }
            }
            vb_stats.desc[0].addr = (u64)(uptr)vb_statbuf;
            vb_stats.desc[0].len = 30;
            vb_stats.desc[0].flags = 0; vb_stats.desc[0].next = 0;
            vb_stats.avail_ring[vb_stats.avail_pos % vb_stats.size] = 0;
            __asm__ volatile("mfence" ::: "memory");
            vb_stats.avail_pos++;
            *vb_stats.avail_idx = vb_stats.avail_pos;
            __asm__ volatile("mfence" ::: "memory");
            virtio_modern_notify(&vb_mod, vb_st_ntf, 2);
            serial_text("[VIRTIO-BALLOON] stats posted\r\n");
            for(u32 t=0;t<400000000u;t++){
                if(*vb_stats.used_idx != vb_stats.used_pos){
                    stat_used = (long)vb_stats.used_elems[2*(vb_stats.used_pos % vb_stats.size)+1];
                    vb_stats.used_pos++;
                    break;
                }
                __asm__ volatile("pause");
            }
        }
        if(ok && ok2 && actual_in == VBALLOON_PAGES && actual_out == 0){
            serial_text("[VIRTIO-BALLOON] PASS pages="); serial_hex32(VBALLOON_PAGES);
            serial_text(" num_pages="); serial_hex32(num_pages);
            serial_text(" stats_used="); serial_hex32((u32)stat_used);
            serial_text(" stat0_tag="); serial_hex32((u32)(vb_statbuf[0] | (vb_statbuf[1]<<8)));
            serial_text("\r\n");
            return true;
        }
        serial_text("[VIRTIO-BALLOON] FAIL ok="); serial_hex32(ok?1:0);
        serial_text(" ok2="); serial_hex32(ok2?1:0);
        serial_text(" actual_in="); serial_hex32(actual_in);
        serial_text(" actual_out="); serial_hex32(actual_out); serial_text("\r\n");
        return false;
    }
    return false;
}
