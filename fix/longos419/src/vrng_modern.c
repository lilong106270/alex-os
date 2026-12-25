/* vrng_modern.c - s159 virtio-rng 1044 claim,
   modern transport, polled. Silent when no
   1044 device; present but failing is loud,
   never fatal. */
#include "vrng_modern.h"
#ifndef VRNG_MODERN_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vm_mod;
static vring_t vm_q;
static u8 vm_buf[VRNG_MODERN_BYTES]
    __attribute__((aligned(16)));

bool vrng_modern_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vrng_modern_id_ok(dv->vendor,
                                     dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vm_mod)){
            serial_text("[VRNG-MODERN] FAIL caps "
                        "(unverified on real hw)\r\n");
            return true;
        }
        virtio_modern_begin(&vm_mod);
        u64 feats = virtio_modern_host_features(&vm_mod);
        virtio_modern_guest_features(
            &vm_mod, feats & (1ull << 32));
        long used = -1;
        bool ok = virtio_modern_features_ok(&vm_mod);
        u16 ntf = 0;
        if(ok)
            ok = virtio_modern_queue_init(
                     &vm_mod, 0, &vm_q, &ntf);
        if(ok){
            virtio_modern_driver_ok(&vm_mod);
            for(u32 k = 0; k < VRNG_MODERN_BYTES; k++)
                vm_buf[k] = 0;
            vm_q.desc[0].addr = (u64)(uptr)vm_buf;
            vm_q.desc[0].len = VRNG_MODERN_BYTES;
            vm_q.desc[0].flags = VRING_DESC_F_WRITE;
            vm_q.desc[0].next = 0;
            used = virtio_modern_submit_wait(
                       &vm_mod, ntf, 0, &vm_q);
            ok = vrng_modern_used_ok(
                     used, VRNG_MODERN_BYTES) &&
                 vrng_modern_entropy_ok(
                     vm_buf,
                     used > 0 ? (u32)used : 0);
        }
        serial_text("[VRNG-MODERN] dev=");
        serial_hex32(VRNG_MODERN_DEVICE);
        serial_text(" feats=");
        serial_hex32((u32)(feats >> 32));
        serial_text(" used=");
        serial_hex32((u32)used);
        serial_text(" b0=");
        serial_hex32(vm_buf[0]);
        if(ok)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL entropy (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
