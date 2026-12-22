/* virtio_console.c - s126 virtio-console, s127 MULTIPORT, modern
   transport, polled. With F_MULTIPORT: control queues 2/3,
   DEVICE_READY -> PORT_ADD per port -> PORT_READY reply, then the
   selftest exchange runs on the highest added port (port 1 in the
   rig, port 0 when only a console exists). Without the feature it
   falls back to the s126 single-port path. Selftest: TX
   "ALEXS127\n", expect the host peer's "PING127" reply. No device
   is silent; present-but-unanswered is loud, never fatal. */
#include "virtio_console.h"
#include "virtio.h"
#include "pci.h"
#include "serial.h"

#define VC_MAX_PORTS 2
#define VC_CTRL_BUFS 8

static virtio_modern_t vc_mod;
static vring_t vc_rx[VC_MAX_PORTS], vc_tx[VC_MAX_PORTS];
static vring_t vc_crx, vc_ctx;
static u16 vc_rx_ntf[VC_MAX_PORTS], vc_tx_ntf[VC_MAX_PORTS];
static u16 vc_crx_ntf, vc_ctx_ntf;
static u8 vc_rxbuf[VC_MAX_PORTS][256] __attribute__((aligned(16)));
static u8 vc_txbuf[64] __attribute__((aligned(16)));
static u8 vc_ctrlbuf[VC_CTRL_BUFS][64] __attribute__((aligned(16)));
static u8 vc_ctrl_tx[16] __attribute__((aligned(16)));

static void vc_post(vring_t *q, u16 ntf, u16 qsel, u32 slot,
                    void *buf, u32 len){
    q->desc[slot].addr = (u64)(uptr)buf;
    q->desc[slot].len = len;
    q->desc[slot].flags = VRING_DESC_F_WRITE;
    q->desc[slot].next = 0;
    q->avail_ring[q->avail_pos % q->size] = (u16)slot;
    __asm__ volatile("mfence" ::: "memory");
    q->avail_pos++;
    *q->avail_idx = q->avail_pos;
    __asm__ volatile("mfence" ::: "memory");
    virtio_modern_notify(&vc_mod, ntf, qsel);
}

static bool vc_ctrl_send(u32 id, u16 event, u16 value){
    vc_ctrl_tx[0] = (u8)id; vc_ctrl_tx[1] = (u8)(id >> 8);
    vc_ctrl_tx[2] = (u8)(id >> 16); vc_ctrl_tx[3] = (u8)(id >> 24);
    vc_ctrl_tx[4] = (u8)event; vc_ctrl_tx[5] = (u8)(event >> 8);
    vc_ctrl_tx[6] = (u8)value; vc_ctrl_tx[7] = (u8)(value >> 8);
    vc_ctx.desc[0].addr = (u64)(uptr)vc_ctrl_tx;
    vc_ctx.desc[0].len = 8;
    vc_ctx.desc[0].flags = 0; vc_ctx.desc[0].next = 0;
    return virtio_modern_submit_wait(&vc_mod, vc_ctx_ntf,
                                     VCON_CTRL_TXQ, &vc_ctx) >= 0;
}

static bool vc_exchange(u32 port){
    for(u32 k = 0; k < sizeof(vc_rxbuf[port]); k++) vc_rxbuf[port][k] = 0;
    vc_post(&vc_rx[port], vc_rx_ntf[port], vcon_port_rxq(port), 0,
            vc_rxbuf[port], sizeof(vc_rxbuf[port]));
    const char *msg = "ALEXS127\n";
    u32 n = 0; while(msg[n]){ vc_txbuf[n] = (u8)msg[n]; n++; }
    vc_tx[port].desc[0].addr = (u64)(uptr)vc_txbuf;
    vc_tx[port].desc[0].len = n;
    vc_tx[port].desc[0].flags = 0; vc_tx[port].desc[0].next = 0;
    long tx_used = virtio_modern_submit_wait(&vc_mod, vc_tx_ntf[port],
                                             vcon_port_txq(port),
                                             &vc_tx[port]);
    long rx_used = -1;
    for(u32 t = 0; t < 400000000u; t++){
        if(*vc_rx[port].used_idx != vc_rx[port].used_pos){
            rx_used = (long)vc_rx[port].used_elems[
                2 * (vc_rx[port].used_pos % vc_rx[port].size) + 1];
            vc_rx[port].used_pos++;
            break;
        }
        __asm__ volatile("pause");
    }
    if(tx_used >= 0 && rx_used > 0 &&
       vcon_match(vc_rxbuf[port], (u32)rx_used, "PING127")){
        serial_text("[VIRTIO-CONSOLE] PASS tx=");
        serial_hex32((u32)tx_used);
        serial_text(" rx="); serial_hex32((u32)rx_used);
        return true;
    }
    serial_text("[VIRTIO-CONSOLE] FAIL tx=");
    serial_hex32((u32)tx_used);
    serial_text(" rx="); serial_hex32((u32)rx_used);
    return false;
}

bool virtio_console_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vcon_id_match(dv->vendor, dv->device)) continue;
        if(!virtio_modern_caps(dv, &vc_mod)) continue;
        virtio_modern_begin(&vc_mod);
        u64 feats = virtio_modern_host_features(&vc_mod);
        bool multi = (feats & VCON_F_MULTIPORT) != 0;
        u64 want = (feats & (1ull << 32)) |
                   (multi ? VCON_F_MULTIPORT : 0);
        virtio_modern_guest_features(&vc_mod, want);
        if(!virtio_modern_features_ok(&vc_mod)) continue;
        if(!virtio_modern_queue_init(&vc_mod, VCON_RXQ, &vc_rx[0],
                                     &vc_rx_ntf[0])) continue;
        if(!virtio_modern_queue_init(&vc_mod, VCON_TXQ, &vc_tx[0],
                                     &vc_tx_ntf[0])) continue;
        bool have_port1 = false;
        if(multi){
            if(!virtio_modern_queue_init(&vc_mod, VCON_CTRL_RXQ, &vc_crx,
                                         &vc_crx_ntf)) multi = false;
            else if(!virtio_modern_queue_init(&vc_mod, VCON_CTRL_TXQ,
                                              &vc_ctx, &vc_ctx_ntf))
                multi = false;
            else {
                have_port1 =
                    virtio_modern_queue_init(&vc_mod, vcon_port_rxq(1),
                                             &vc_rx[1], &vc_rx_ntf[1]) &&
                    virtio_modern_queue_init(&vc_mod, vcon_port_txq(1),
                                             &vc_tx[1], &vc_tx_ntf[1]);
            }
        }
        virtio_modern_driver_ok(&vc_mod);
        if(!multi){
            bool ok = vc_exchange(0);
            serial_text(" ports=00000001\r\n");
            return ok;
        }
        for(u32 s = 0; s < VC_CTRL_BUFS; s++)
            vc_post(&vc_crx, vc_crx_ntf, VCON_CTRL_RXQ, s,
                    vc_ctrlbuf[s], sizeof(vc_ctrlbuf[s]));
        vc_ctrl_send(0xFFFFFFFFu, VCON_EV_DEVICE_READY, 1);
        u32 ports = 0;
        bool open1 = false, open0 = false;
        /* Collect PORT_ADD/PORT_OPEN until port 1 is open (or the
           control stream goes quiet and only port 0 exists). */
        for(u32 t = 0, quiet = 0; t < 400000000u; t++){
            if(*vc_crx.used_idx != vc_crx.used_pos){
                u32 slot = vc_crx.used_elems[
                    2 * (vc_crx.used_pos % vc_crx.size)];
                u32 ulen = vc_crx.used_elems[
                    2 * (vc_crx.used_pos % vc_crx.size) + 1];
                vc_crx.used_pos++;
                quiet = 0;
                if(ulen >= 8 && slot < VC_CTRL_BUFS){
                    const u8 *b = vc_ctrlbuf[slot];
                    u32 id = b[0] | ((u32)b[1] << 8) |
                             ((u32)b[2] << 16) | ((u32)b[3] << 24);
                    u16 ev = (u16)(b[4] | ((u16)b[5] << 8));
                    u16 val = (u16)(b[6] | ((u16)b[7] << 8));
                    if(vcon_ev_is_add(ev)){
                        if(id + 1 > ports) ports = id + 1;
                        vc_ctrl_send(id, VCON_EV_PORT_READY, 1);
                    } else if(vcon_ev_is_open(ev) && val){
                        if(id == 0) open0 = true;
                        if(id == 1) open1 = true;
                    }
                }
                if(slot < VC_CTRL_BUFS)
                    vc_post(&vc_crx, vc_crx_ntf, VCON_CTRL_RXQ, slot,
                            vc_ctrlbuf[slot], sizeof(vc_ctrlbuf[slot]));
                if(have_port1 && ports >= 2 && open1) break;
                if(!have_port1 && ports >= 1 && open0) break;
                continue;
            }
            if(++quiet > 60000000u && ports >= 1) break;
            __asm__ volatile("pause");
        }
        u32 target = (have_port1 && ports >= 2) ? 1 : 0;
        /* Host->guest data is gated on the guest opening the port. */
        vc_ctrl_send(target, VCON_EV_PORT_OPEN, 1);
        bool ok = vc_exchange(target);
        serial_text(" ports=");
        serial_hex32(ports ? ports : 1);
        serial_text("\r\n");
        return ok;
    }
    return false;
}
