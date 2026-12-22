/* virtio_vsock.c - s127 virtio-vsock stream client, s128 adds
   SEQPACKET client + guest listening side. Modern transport,
   polled. Selftests at init: stream connect to host CID 2:12345
   ("ALEXS127"/"PING127"), seqpacket connect to host CID 2:12346
   ("ALEXS128"/"PING128"), then listen on guest port 12347 for a
   host connection ("ALEXS128"/"PING128"). No device is silent; a
   present device with no answer is loud on serial, never fatal.
   Each selftest is time-bounded so boots without host peers
   (demo/gate) cannot stall. */
#include "virtio_vsock.h"
#include "virtio.h"
#include "pci.h"
#include "serial.h"

#define VS_HOST_PORT 12345
#define VS_GUEST_PORT 49152
#define VS_GUEST_SEQ_PORT 49153
#define VS_BUF_ALLOC 65536
#define VS_RX_BUFS 4
#define VS_RX_SIZE 1024

static virtio_modern_t vs_mod;
static vring_t vs_rx, vs_tx, vs_ev;
static u16 vs_rx_ntf, vs_tx_ntf, vs_ev_ntf;
static u64 vs_guest_cid;
static u32 vs_fwd_cnt;
static u8 vs_rxbuf[VS_RX_BUFS][VS_RX_SIZE] __attribute__((aligned(16)));
static u8 vs_evbuf[64] __attribute__((aligned(16)));
static u8 vs_txbuf[VSOCK_HDR_LEN + 64] __attribute__((aligned(16)));

static void put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void put64(u8 *p, u64 v){ put32(p, (u32)v); put32(p + 4, (u32)(v >> 32)); }
static void put16(u8 *p, u16 v){ p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static u32 get32(const u8 *p){
    return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u16 get16(const u8 *p){ return (u16)(p[0] | ((u16)p[1] << 8)); }

static void vs_post_rx(u32 slot){
    vs_rx.desc[slot].addr = (u64)(uptr)vs_rxbuf[slot];
    vs_rx.desc[slot].len = VS_RX_SIZE;
    vs_rx.desc[slot].flags = VRING_DESC_F_WRITE;
    vs_rx.desc[slot].next = 0;
    vs_rx.avail_ring[vs_rx.avail_pos % vs_rx.size] = (u16)slot;
    __asm__ volatile("mfence" ::: "memory");
    vs_rx.avail_pos++;
    *vs_rx.avail_idx = vs_rx.avail_pos;
    __asm__ volatile("mfence" ::: "memory");
    virtio_modern_notify(&vs_mod, vs_rx_ntf, VSOCK_RXQ);
}

static bool vs_send_to(u16 op, u16 type, u32 src_port, u32 dst_port,
                       const u8 *data, u32 len, u32 flags){
    for(u32 i = 0; i < VSOCK_HDR_LEN; i++) vs_txbuf[i] = 0;
    put64(vs_txbuf + vsock_hdr_off_src_cid(), vs_guest_cid);
    put64(vs_txbuf + vsock_hdr_off_dst_cid(), VSOCK_CID_HOST);
    put32(vs_txbuf + vsock_hdr_off_src_port(), src_port);
    put32(vs_txbuf + vsock_hdr_off_dst_port(), dst_port);
    put32(vs_txbuf + vsock_hdr_off_len(), len);
    put16(vs_txbuf + vsock_hdr_off_type(), type);
    put16(vs_txbuf + vsock_hdr_off_op(), op);
    put32(vs_txbuf + 32, flags);
    put32(vs_txbuf + 36, VS_BUF_ALLOC);
    put32(vs_txbuf + 40, vs_fwd_cnt);
    for(u32 i = 0; i < len; i++) vs_txbuf[VSOCK_HDR_LEN + i] = data[i];
    vs_tx.desc[0].addr = (u64)(uptr)vs_txbuf;
    vs_tx.desc[0].len = VSOCK_HDR_LEN + len;
    vs_tx.desc[0].flags = 0; vs_tx.desc[0].next = 0;
    return virtio_modern_submit_wait(&vs_mod, vs_tx_ntf, VSOCK_TXQ, &vs_tx) >= 0;
}

static bool vs_send(u16 op, const u8 *data, u32 len, u32 flags){
    return vs_send_to(op, VSOCK_TYPE_STREAM, VS_GUEST_PORT,
                      VS_HOST_PORT, data, len, flags);
}

typedef struct {
    u32 src_port, dst_port;
    u16 type;
} vs_pkt_info_t;

/* s128: listen REQUESTs arriving during earlier selftests are
   stashed, not discarded (host connector retries from boot). */
static u32 vs_pending_req[8];
static u32 vs_pending_head, vs_pending_tail;
static void vs_stash_request(u32 src_port){
    u32 next = (vs_pending_tail + 1) & 7;
    if(next == vs_pending_head) return;   /* full: drop oldest slot */
    vs_pending_req[vs_pending_tail] = src_port;
    vs_pending_tail = next;
}
static bool vs_pop_request(u32 *src_port){
    if(vs_pending_head == vs_pending_tail) return false;
    vs_pending_tail = (vs_pending_tail + 7) & 7;   /* newest first */
    *src_port = vs_pending_req[vs_pending_tail];
    return true;
}

/* Poll RX for a packet with the wanted op on the connection
   identified by (local guest port, type); returns payload length
   copied to out, or -1 on timeout / RST for that connection.
   Packets for other connections are consumed and ignored (stray
   RSTs from dead host listen-retries must not kill this wait);
   listen REQUESTs are stashed for vs_listen_selftest.
   When info is non-NULL it receives the matched packet's ports. */
static long vs_wait_op(u16 want_op, u32 local_port, u16 type,
                       u8 *out, u32 out_cap, u32 spins,
                       vs_pkt_info_t *info){
    for(u32 t = 0; t < spins; t++){
        if(*vs_rx.used_idx != vs_rx.used_pos){
            u32 slot = vs_rx.used_elems[2 * (vs_rx.used_pos % vs_rx.size)];
            u32 ulen = vs_rx.used_elems[2 * (vs_rx.used_pos % vs_rx.size) + 1];
            vs_rx.used_pos++;
            long ret = -2;
            if(ulen >= VSOCK_HDR_LEN && slot < VS_RX_BUFS){
                u16 op = get16(vs_rxbuf[slot] + vsock_hdr_off_op());
                u16 ptype = get16(vs_rxbuf[slot] + vsock_hdr_off_type());
                u32 pdst = get32(vs_rxbuf[slot] + vsock_hdr_off_dst_port());
                u32 psrc = get32(vs_rxbuf[slot] + vsock_hdr_off_src_port());
                u32 plen = get32(vs_rxbuf[slot] + vsock_hdr_off_len());
                if(plen > ulen - VSOCK_HDR_LEN) plen = ulen - VSOCK_HDR_LEN;
                vs_fwd_cnt += plen;
                bool mine = (pdst == local_port && ptype == type);
                if(op == VSOCK_OP_REQUEST &&
                   pdst == VSOCK_GUEST_LISTEN_PORT &&
                   !(want_op == VSOCK_OP_REQUEST && mine)){
                    vs_stash_request(psrc);
                } else if(mine && op == want_op){
                    u32 n = plen < out_cap ? plen : out_cap;
                    for(u32 i = 0; i < n; i++)
                        out[i] = vs_rxbuf[slot][VSOCK_HDR_LEN + i];
                    if(info){
                        info->src_port = get32(vs_rxbuf[slot] +
                                               vsock_hdr_off_src_port());
                        info->dst_port = get32(vs_rxbuf[slot] +
                                               vsock_hdr_off_dst_port());
                        info->type = get16(vs_rxbuf[slot] +
                                           vsock_hdr_off_type());
                    }
                    ret = (long)plen;
                } else if(mine && op == VSOCK_OP_RST){
                    ret = -1;
                } else if(mine && op == VSOCK_OP_CREDIT_REQUEST){
                    vs_send(VSOCK_OP_CREDIT_UPDATE, 0, 0, 0);
                }
            }
            if(slot < VS_RX_BUFS) vs_post_rx(slot);
            if(ret != -2) return ret;
            continue;
        }
        __asm__ volatile("pause");
    }
    return -1;
}

static bool vs_match(const u8 *p, long n, const char *want){
    long i = 0;
    while(want[i]) i++;
    if(n != i) return false;
    for(i = 0; want[i]; i++)
        if(p[i] != (u8)want[i]) return false;
    return true;
}

/* s128: seqpacket client to host listener VSOCK_HOST_SEQ_PORT. */
static bool vs_seqpacket_selftest(void){
    u8 payload[64];
    vs_fwd_cnt = 0;   /* fwd_cnt is per-connection: carrying the
                         stream connection's count into a fresh
                         connection makes host credit go negative
                         and host->guest RW never sends (s128 rig) */
    for(u32 attempt = 0; attempt < 3; attempt++){
        if(!vs_send_to(VSOCK_OP_REQUEST, VSOCK_TYPE_SEQPACKET,
                       VS_GUEST_SEQ_PORT, VSOCK_HOST_SEQ_PORT, 0, 0, 0))
            return false;
        long r = vs_wait_op(VSOCK_OP_RESPONSE, VS_GUEST_SEQ_PORT,
                            VSOCK_TYPE_SEQPACKET, payload,
                            sizeof(payload), 200000000u, 0);
        if(r < 0) continue;
        vs_send_to(VSOCK_OP_CREDIT_UPDATE, VSOCK_TYPE_SEQPACKET,
                   VS_GUEST_SEQ_PORT, VSOCK_HOST_SEQ_PORT, 0, 0, 0);
        const char *msg = "ALEXS128";
        if(!vs_send_to(VSOCK_OP_RW, VSOCK_TYPE_SEQPACKET,
                       VS_GUEST_SEQ_PORT, VSOCK_HOST_SEQ_PORT,
                       (const u8*)msg, 8, VSOCK_SEQ_EOR))
            return false;
        r = vs_wait_op(VSOCK_OP_RW, VS_GUEST_SEQ_PORT,
                       VSOCK_TYPE_SEQPACKET, payload, sizeof(payload),
                       400000000u, 0);
        if(vs_match(payload, r, "PING128")){
            vs_send_to(VSOCK_OP_SHUTDOWN, VSOCK_TYPE_SEQPACKET,
                       VS_GUEST_SEQ_PORT, VSOCK_HOST_SEQ_PORT, 0, 0, 3);
            return true;
        }
    }
    return false;
}

/* s128: guest listening side on VSOCK_GUEST_LISTEN_PORT. The host
   connector retries, so stale REQUESTs from dead attempts may be
   queued first; loop until one completes the exchange. */
static bool vs_listen_selftest(void){
    u8 payload[64];
    vs_fwd_cnt = 0;   /* per-connection, see seqpacket note */
    for(u32 attempt = 0; attempt < 8; attempt++){
        vs_pkt_info_t info;
        u32 peer;
        if(!vs_pop_request(&peer)){
            long r = vs_wait_op(VSOCK_OP_REQUEST,
                                VSOCK_GUEST_LISTEN_PORT,
                                VSOCK_TYPE_STREAM, payload,
                                sizeof(payload), 400000000u, &info);
            if(r < 0) continue;
            peer = info.src_port;
        }
        if(!vs_send_to(VSOCK_OP_RESPONSE, VSOCK_TYPE_STREAM,
                       VSOCK_GUEST_LISTEN_PORT, peer, 0, 0, 0))
            return false;
        vs_send_to(VSOCK_OP_CREDIT_UPDATE, VSOCK_TYPE_STREAM,
                   VSOCK_GUEST_LISTEN_PORT, peer, 0, 0, 0);
        long r = vs_wait_op(VSOCK_OP_RW, VSOCK_GUEST_LISTEN_PORT,
                            VSOCK_TYPE_STREAM, payload, sizeof(payload),
                            400000000u, &info);
        if(r < 0) continue;
        if(!vs_match(payload, r, "ALEXS128")) continue;
        const char *msg = "PING128";
        if(!vs_send_to(VSOCK_OP_RW, VSOCK_TYPE_STREAM,
                       VSOCK_GUEST_LISTEN_PORT, peer,
                       (const u8*)msg, 7, 0))
            return false;
        vs_send_to(VSOCK_OP_SHUTDOWN, VSOCK_TYPE_STREAM,
                   VSOCK_GUEST_LISTEN_PORT, peer, 0, 0, 3);
        return true;
    }
    return false;
}

bool virtio_vsock_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vsock_id_match(dv->vendor, dv->device)) continue;
        if(!virtio_modern_caps(dv, &vs_mod)) continue;
        virtio_modern_begin(&vs_mod);
        u64 feats = virtio_modern_host_features(&vs_mod);
        virtio_modern_guest_features(&vs_mod,
            (feats & (1ull << 32)) |
            (feats & (VSOCK_F_STREAM | VSOCK_F_SEQPACKET)));
        if(!virtio_modern_features_ok(&vs_mod)) continue;
        if(!virtio_modern_queue_init(&vs_mod, VSOCK_RXQ, &vs_rx, &vs_rx_ntf)) continue;
        if(!virtio_modern_queue_init(&vs_mod, VSOCK_TXQ, &vs_tx, &vs_tx_ntf)) continue;
        if(!virtio_modern_queue_init(&vs_mod, VSOCK_EVQ, &vs_ev, &vs_ev_ntf)) continue;
        virtio_modern_driver_ok(&vs_mod);
        vs_guest_cid = 0;
        virtio_modern_config_read(&vs_mod, 0, &vs_guest_cid, 8);
        for(u32 s = 0; s < VS_RX_BUFS; s++) vs_post_rx(s);
        vs_ev.desc[0].addr = (u64)(uptr)vs_evbuf;
        vs_ev.desc[0].len = sizeof(vs_evbuf);
        vs_ev.desc[0].flags = VRING_DESC_F_WRITE; vs_ev.desc[0].next = 0;
        vs_ev.avail_ring[vs_ev.avail_pos % vs_ev.size] = 0;
        __asm__ volatile("mfence" ::: "memory");
        vs_ev.avail_pos++; *vs_ev.avail_idx = vs_ev.avail_pos;
        __asm__ volatile("mfence" ::: "memory");
        virtio_modern_notify(&vs_mod, vs_ev_ntf, VSOCK_EVQ);
        u8 payload[64];
        bool ok = false;
        for(u32 attempt = 0; attempt < 5 && !ok; attempt++){
            if(!vs_send(VSOCK_OP_REQUEST, 0, 0, 0)) break;
            long r = vs_wait_op(VSOCK_OP_RESPONSE, VS_GUEST_PORT,
                                VSOCK_TYPE_STREAM, payload,
                                sizeof(payload), 200000000u, 0);
            if(r < 0) continue;
            const char *msg = "ALEXS127";
            if(!vs_send(VSOCK_OP_RW, (const u8*)msg, 8, 0)) break;
            r = vs_wait_op(VSOCK_OP_RW, VS_GUEST_PORT,
                           VSOCK_TYPE_STREAM, payload, sizeof(payload),
                           400000000u, 0);
            if(vs_match(payload, r, "PING127")) ok = true;
        }
        if(!ok){
            serial_text("[VIRTIO-VSOCK] FAIL cid=");
            serial_hex32((u32)vs_guest_cid);
            serial_text("\r\n");
            return false;
        }
        vs_send(VSOCK_OP_SHUTDOWN, 0, 0, 3);
        serial_text("[VIRTIO-VSOCK] PASS cid=");
        serial_hex32((u32)vs_guest_cid);
        serial_text("\r\n");
        if(feats & VSOCK_F_SEQPACKET){
            if(vs_seqpacket_selftest())
                serial_text("[VIRTIO-VSOCK] SEQPACKET PASS\r\n");
            else
                serial_text("[VIRTIO-VSOCK] SEQPACKET FAIL\r\n");
        } else {
            serial_text("[VIRTIO-VSOCK] SEQPACKET FAIL no-feature\r\n");
        }
        if(vs_listen_selftest())
            serial_text("[VIRTIO-VSOCK] LISTEN PASS\r\n");
        else
            serial_text("[VIRTIO-VSOCK] LISTEN FAIL\r\n");
        return true;
    }
    return false;
}
