#ifndef LONGOS_VIRTIO_CRYPTO_H
#define LONGOS_VIRTIO_CRYPTO_H
#include "types.h"

/* s131 virtio-crypto (PCI 1af4:1054, device id 20). Modern
   transport; config: status u32 @0 (bit0 HW_READY),
   max_dataqueues u32 @4, crypto_services u32 @8 (bit0 CIPHER),
   cipher_algo_l u32 @12 (mask bit = algo enum; QEMU builtin
   offers AES-CBC only, mask 0x08; its HASH service answers
   NOTSUPP for both SHA-256 and SHA-1 despite services bit1,
   measured s131 rig). Data queues 0..max-1, control queue at
   index max_dataqueues. CIPHER service: control opcode 0x002
   create session, data opcode 0x000 encrypt. Clean
   implementation from the virtio-crypto layout. */
#define VCRYPTO_CIPHER_AES_CBC 3u
#define VCRYPTO_OP_CIPHER_CREATE 0x002u
#define VCRYPTO_OP_CIPHER_ENCRYPT 0x000u
#define VCRYPTO_CTRL_REQ_LEN 72u
#define VCRYPTO_DATA_REQ_LEN 72u

static inline bool vcrypto_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1054;
}
static inline void vcrypto_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline void vcrypto_put64(u8 *p, u64 v){
    vcrypto_put32(p, (u32)v); vcrypto_put32(p + 4, (u32)(v >> 32));
}
static inline u32 vcrypto_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 vcrypto_get64(const u8 *p){
    return (u64)vcrypto_get32(p) | ((u64)vcrypto_get32(p + 4) << 32);
}
/* Control request: ctrl_header{opcode,algo,flag,queue_id} then
   sym_create_session{cipher para{algo,keylen,op,pad} @16,
   padding[32], op_type @64}. Key travels as its own desc. */
static inline void vcrypto_cipher_create_req(u8 *p, u32 queue_id){
    for(u32 i = 0; i < VCRYPTO_CTRL_REQ_LEN; i++) p[i] = 0;
    vcrypto_put32(p + 0, VCRYPTO_OP_CIPHER_CREATE);
    vcrypto_put32(p + 4, VCRYPTO_CIPHER_AES_CBC);
    vcrypto_put32(p + 12, queue_id);
    vcrypto_put32(p + 16, VCRYPTO_CIPHER_AES_CBC);
    vcrypto_put32(p + 20, 16);   /* keylen */
    vcrypto_put32(p + 24, 1);    /* op = encrypt */
    vcrypto_put32(p + 64, 1);    /* op_type = cipher */
}
/* Data request: op_header{opcode,algo,session_id u64,flag,pad}
   (24B) then sym_req{cipher para{iv_len,src_len,dst_len,pad}
   @24, padding[24], op_type @64}. IV/src/dst are own descs. */
static inline void vcrypto_cipher_data_req(u8 *p, u64 session,
                                           u32 src_len){
    for(u32 i = 0; i < VCRYPTO_DATA_REQ_LEN; i++) p[i] = 0;
    vcrypto_put32(p + 0, VCRYPTO_OP_CIPHER_ENCRYPT);
    vcrypto_put32(p + 4, VCRYPTO_CIPHER_AES_CBC);
    vcrypto_put64(p + 8, session);
    vcrypto_put32(p + 24, 16);       /* iv_len */
    vcrypto_put32(p + 28, src_len);
    vcrypto_put32(p + 32, src_len);
    vcrypto_put32(p + 64, 1);        /* op_type = cipher */
}
/* AES-128-CBC(key 00..0f, iv 0, "ALEXS131ALEXS131"). */
static inline bool vcrypto_cipher_ok(const u8 *d){
    static const u8 want[16] = {
        0x6f,0xd5,0x65,0xe4,0x43,0x72,0xdc,0x1f,
        0xc2,0x81,0xe4,0xca,0xf6,0xac,0x9c,0xaf
    };
    for(u32 i = 0; i < 16; i++)
        if(d[i] != want[i]) return false;
    return true;
}
bool virtio_crypto_init(void);
#endif
