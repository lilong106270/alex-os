#ifndef LONGOS_VIRTIO_VSOCK_H
#define LONGOS_VIRTIO_VSOCK_H
#include "types.h"

/* s127 virtio-vsock (virtio 1.x 5.10). Modern PCI id 0x1053
   (device type 19), no transitional id. Queues: 0 rx, 1 tx,
   2 event. Config: guest_cid u64 at offset 0. */
#define VSOCK_F_STREAM    (1ull << 0)
#define VSOCK_F_SEQPACKET (1ull << 1)
#define VSOCK_RXQ 0
#define VSOCK_TXQ 1
#define VSOCK_EVQ 2
#define VSOCK_CID_HOST 2
#define VSOCK_TYPE_STREAM 1
#define VSOCK_TYPE_SEQPACKET 2
/* seqpacket RW flag: end of record */
#define VSOCK_SEQ_EOR 1
/* s128 selftest ports: host seqpacket listener / guest listener */
#define VSOCK_HOST_SEQ_PORT 12346
#define VSOCK_GUEST_LISTEN_PORT 12347
static inline bool vsock_type_ok(u16 t){
    return t == VSOCK_TYPE_STREAM || t == VSOCK_TYPE_SEQPACKET;
}
#define VSOCK_OP_REQUEST       1
#define VSOCK_OP_RESPONSE      2
#define VSOCK_OP_RST           3
#define VSOCK_OP_SHUTDOWN      4
#define VSOCK_OP_RW            5
#define VSOCK_OP_CREDIT_UPDATE 6
#define VSOCK_OP_CREDIT_REQUEST 7
#define VSOCK_HDR_LEN 44

static inline bool vsock_id_match(u16 vendor, u16 device){
    return vendor == 0x1AF4 && device == 0x1053;
}
/* Packet header field offsets (virtio_vsock_hdr, packed le). */
static inline u32 vsock_hdr_off_src_cid(void){ return 0; }
static inline u32 vsock_hdr_off_dst_cid(void){ return 8; }
static inline u32 vsock_hdr_off_src_port(void){ return 16; }
static inline u32 vsock_hdr_off_dst_port(void){ return 20; }
static inline u32 vsock_hdr_off_len(void){ return 24; }
static inline u32 vsock_hdr_off_type(void){ return 28; }
static inline u32 vsock_hdr_off_op(void){ return 30; }
static inline bool vsock_op_is_data(u16 op){ return op == VSOCK_OP_RW; }
static inline bool vsock_op_is_accept(u16 op){ return op == VSOCK_OP_RESPONSE; }
bool virtio_vsock_init(void);
#endif
