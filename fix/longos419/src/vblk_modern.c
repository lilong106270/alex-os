/* vblk_modern.c - s160 virtio-blk 1042 claim,
   modern transport, polled. Silent when no 1042
   device; present but failing is loud, never
   fatal. */
#include "vblk_modern.h"
#ifndef VBLK_MODERN_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vm_mod;
static vring_t vm_q;
static u8 vm_hdr[16] __attribute__((aligned(16)));
static u8 vm_data[VBLK_MODERN_SECTOR]
    __attribute__((aligned(16)));
static u8 vm_status __attribute__((aligned(16)));

bool vblk_modern_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vblk_modern_id_ok(dv->vendor,
                                     dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vm_mod)){
            serial_text("[VBLK-MODERN] FAIL caps "
                        "(unverified on real hw)\r\n");
            return true;
        }
        virtio_modern_begin(&vm_mod);
        u64 feats = virtio_modern_host_features(&vm_mod);
        virtio_modern_guest_features(
            &vm_mod, feats & (1ull << 32));
        u8 capb[8];
        virtio_modern_config_read(&vm_mod, 0, capb, 8);
        u64 cap = 0;
        for(int k = 7; k >= 0; k--)
            cap = (cap << 8) | capb[k];
        long used = -1;
        bool ok = virtio_modern_features_ok(&vm_mod) &&
                  vblk_modern_cap_ok(cap);
        u16 ntf = 0;
        if(ok)
            ok = virtio_modern_queue_init(
                     &vm_mod, 0, &vm_q, &ntf);
        if(ok){
            virtio_modern_driver_ok(&vm_mod);
            for(u32 k = 0; k < 16; k++) vm_hdr[k] = 0;
            /* type=READ(0), reserved=0, sector=0 */
            for(u32 k = 0; k < VBLK_MODERN_SECTOR; k++)
                vm_data[k] = 0;
            vm_status = 0xFF;
            vm_q.desc[0].addr = (u64)(uptr)vm_hdr;
            vm_q.desc[0].len = 16;
            vm_q.desc[0].flags = VRING_DESC_F_NEXT;
            vm_q.desc[0].next = 1;
            vm_q.desc[1].addr = (u64)(uptr)vm_data;
            vm_q.desc[1].len = VBLK_MODERN_SECTOR;
            vm_q.desc[1].flags =
                VRING_DESC_F_NEXT | VRING_DESC_F_WRITE;
            vm_q.desc[1].next = 2;
            vm_q.desc[2].addr = (u64)(uptr)&vm_status;
            vm_q.desc[2].len = 1;
            vm_q.desc[2].flags = VRING_DESC_F_WRITE;
            vm_q.desc[2].next = 0;
            used = virtio_modern_submit_wait(
                       &vm_mod, ntf, 0, &vm_q);
            ok = vblk_modern_used_ok(
                     used, 16 + VBLK_MODERN_SECTOR + 1) &&
                 vblk_modern_status_ok(vm_status);
        }
        serial_text("[VBLK-MODERN] dev=");
        serial_hex32(VBLK_MODERN_DEVICE);
        serial_text(" cap=");
        serial_hex64(cap);
        serial_text(" used=");
        serial_hex32((u32)used);
        serial_text(" st=");
        serial_hex32(vm_status);
        if(ok)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL read (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
