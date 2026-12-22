/* virtio_console.c - s126 virtio-console, modern transport, polled.
   Single port (no F_MULTIPORT): queue 0 receive, queue 1 transmit.
   Selftest at init: post an RX buffer, TX "ALEXS126\n", then poll
   the RX used ring for the host's "PING126" reply (rig chardev
   socket). No device / no reply is loud on serial, never fatal. */
#include "virtio_console.h"
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vc_mod;
static vring_t vc_rx, vc_tx;
static u16 vc_rx_ntf, vc_tx_ntf;
static u8 vc_rxbuf[256] __attribute__((aligned(16)));
static u8 vc_txbuf[64] __attribute__((aligned(16)));

bool virtio_console_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vcon_id_match(dv->vendor, dv->device)) continue;
        if(!virtio_modern_caps(dv, &vc_mod)) continue;
        virtio_modern_begin(&vc_mod);
        u64 feats = virtio_modern_host_features(&vc_mod);
        /* VERSION_1 only: single-port layout, no control queues. */
        virtio_modern_guest_features(&vc_mod, feats & (1ull << 32));
        if(!virtio_modern_features_ok(&vc_mod)) continue;
        if(!virtio_modern_queue_init(&vc_mod, VCON_RXQ, &vc_rx, &vc_rx_ntf)) continue;
        if(!virtio_modern_queue_init(&vc_mod, VCON_TXQ, &vc_tx, &vc_tx_ntf)) continue;
        virtio_modern_driver_ok(&vc_mod);
        /* Post one RX buffer before TX so the reply cannot be lost. */
        for(u32 k = 0; k < sizeof(vc_rxbuf); k++) vc_rxbuf[k] = 0;
        vc_rx.desc[0].addr = (u64)(uptr)vc_rxbuf;
        vc_rx.desc[0].len = sizeof(vc_rxbuf);
        vc_rx.desc[0].flags = VRING_DESC_F_WRITE; vc_rx.desc[0].next = 0;
        vc_rx.avail_ring[vc_rx.avail_pos % vc_rx.size] = 0;
        __asm__ volatile("mfence" ::: "memory");
        vc_rx.avail_pos++;
        *vc_rx.avail_idx = vc_rx.avail_pos;
        __asm__ volatile("mfence" ::: "memory");
        virtio_modern_notify(&vc_mod, vc_rx_ntf, VCON_RXQ);
        const char *msg = "ALEXS126\n";
        u32 n = 0; while(msg[n]){ vc_txbuf[n] = (u8)msg[n]; n++; }
        vc_tx.desc[0].addr = (u64)(uptr)vc_txbuf;
        vc_tx.desc[0].len = n; vc_tx.desc[0].flags = 0; vc_tx.desc[0].next = 0;
        long tx_used = virtio_modern_submit_wait(&vc_mod, vc_tx_ntf, VCON_TXQ, &vc_tx);
        long rx_used = -1;
        for(u32 t = 0; t < 400000000u; t++){
            if(*vc_rx.used_idx != vc_rx.used_pos){
                rx_used = (long)vc_rx.used_elems[2*(vc_rx.used_pos % vc_rx.size)+1];
                vc_rx.used_pos++;
                break;
            }
            __asm__ volatile("pause");
        }
        if(tx_used >= 0 && rx_used > 0 &&
           vcon_match(vc_rxbuf, (u32)rx_used, "PING126")){
            serial_text("[VIRTIO-CONSOLE] PASS tx=");
            serial_hex32((u32)tx_used);
            serial_text(" rx="); serial_hex32((u32)rx_used);
            serial_text("\r\n");
            return true;
        }
        serial_text("[VIRTIO-CONSOLE] FAIL tx=");
        serial_hex32((u32)tx_used);
        serial_text(" rx="); serial_hex32((u32)rx_used);
        serial_text("\r\n");
        return false;
    }
    return false;
}
