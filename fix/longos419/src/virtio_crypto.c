/* virtio_crypto.c - s131 virtio-crypto CIPHER service, polled.
   Modern transport; control queue creates an AES-CBC encrypt
   session, data queue 0 encrypts a known vector and the
   ciphertext is checked against the known value. (The QEMU
   builtin HASH service answers NOTSUPP; measured in rig.)
   No device is silent; a present device is loud, never fatal. */
#include "virtio_crypto.h"
#ifndef VCRYPTO_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vc_mod;
static vring_t vc_dataq, vc_ctrlq;
static u16 vc_data_ntf, vc_ctrl_ntf;
static u8 vc_req[128] __attribute__((aligned(16)));
static u8 vc_in[64] __attribute__((aligned(16)));
static u8 vc_key[16] __attribute__((aligned(16)));
static u8 vc_iv[16] __attribute__((aligned(16)));
static u8 vc_src[16] __attribute__((aligned(16)));
static u8 vc_dst[64] __attribute__((aligned(16)));

static void vc_desc(vring_t *q, u32 i, void *buf, u32 len,
                    u16 flags, u16 next){
    q->desc[i].addr = (u64)(uptr)buf;
    q->desc[i].len = len;
    q->desc[i].flags = flags;
    q->desc[i].next = next;
}

bool virtio_crypto_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vcrypto_id_match(dv->vendor, dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vc_mod)) continue;
        virtio_modern_begin(&vc_mod);
        u64 feats = virtio_modern_host_features(&vc_mod);
        virtio_modern_guest_features(&vc_mod, feats & (1ull << 32));
        if(!virtio_modern_features_ok(&vc_mod)) continue;
        u32 status = 0, maxdq = 0, services = 0, cipher_algo = 0;
        virtio_modern_config_read(&vc_mod, 0, &status, 4);
        virtio_modern_config_read(&vc_mod, 4, &maxdq, 4);
        virtio_modern_config_read(&vc_mod, 8, &services, 4);
        virtio_modern_config_read(&vc_mod, 12, &cipher_algo, 4);
        serial_text("[VIRTIO-CRYPTO] claim status=");
        serial_hex32(status);
        serial_text(" maxdq="); serial_hex32(maxdq);
        serial_text(" services="); serial_hex32(services);
        serial_text(" cipher_algo="); serial_hex32(cipher_algo);
        serial_text(" feats="); serial_hex64(feats);
        serial_text("\r\n");
        if(!(status & 1) || maxdq == 0 || maxdq > 64 ||
           !(services & 1)){
            serial_text("[VIRTIO-CRYPTO] FAIL cfg\r\n");
            return false;
        }
        if(!virtio_modern_queue_init(&vc_mod, 0, &vc_dataq,
                                     &vc_data_ntf))
            continue;
        if(!virtio_modern_queue_init(&vc_mod, (u16)maxdq,
                                     &vc_ctrlq, &vc_ctrl_ntf))
            continue;
        virtio_modern_driver_ok(&vc_mod);
        /* Create AES-CBC encrypt session on control queue. */
        for(u32 k = 0; k < sizeof(vc_in); k++) vc_in[k] = 0xFF;
        for(u32 k = 0; k < 16; k++) vc_key[k] = (u8)k;
        vcrypto_cipher_create_req(vc_req, 0);
        vc_desc(&vc_ctrlq, 0, vc_req, VCRYPTO_CTRL_REQ_LEN,
                VRING_DESC_F_NEXT, 1);
        vc_desc(&vc_ctrlq, 1, vc_key, 16, VRING_DESC_F_NEXT, 2);
        vc_desc(&vc_ctrlq, 2, vc_in, 16, VRING_DESC_F_WRITE, 0);
        long r = virtio_modern_submit_wait(&vc_mod, vc_ctrl_ntf,
                                           (u16)maxdq, &vc_ctrlq);
        u64 session = vcrypto_get64(vc_in);
        u32 sstatus = vcrypto_get32(vc_in + 8);
        serial_text("[VIRTIO-CRYPTO] session=");
        serial_hex64(session);
        serial_text(" status="); serial_hex32(sstatus);
        serial_text(" used="); serial_hex32((u32)r);
        serial_text("\r\n");
        if(r < 0 || sstatus != 0){
            serial_text("[VIRTIO-CRYPTO] FAIL create-session\r\n");
            return false;
        }
        /* Encrypt "ALEXS131ALEXS131" on data queue 0. */
        const char *msg = "ALEXS131ALEXS131";
        for(u32 k = 0; k < 16; k++){
            vc_src[k] = (u8)msg[k];
            vc_iv[k] = 0;
        }
        for(u32 k = 0; k < sizeof(vc_dst); k++) vc_dst[k] = 0xFF;
        vc_in[0] = 0xFF;
        vcrypto_cipher_data_req(vc_req, session, 16);
        vc_desc(&vc_dataq, 0, vc_req, VCRYPTO_DATA_REQ_LEN,
                VRING_DESC_F_NEXT, 1);
        vc_desc(&vc_dataq, 1, vc_iv, 16, VRING_DESC_F_NEXT, 2);
        vc_desc(&vc_dataq, 2, vc_src, 16, VRING_DESC_F_NEXT, 3);
        vc_desc(&vc_dataq, 3, vc_dst, 16,
                VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 4);
        vc_desc(&vc_dataq, 4, vc_in, 1, VRING_DESC_F_WRITE, 0);
        r = virtio_modern_submit_wait(&vc_mod, vc_data_ntf, 0,
                                      &vc_dataq);
        serial_text("[VIRTIO-CRYPTO] encrypt used=");
        serial_hex32((u32)r);
        serial_text(" inhdr="); serial_hex32(vc_in[0]);
        serial_text(" ct0="); serial_hex32(vcrypto_get32(vc_dst));
        serial_text("\r\n");
        if(r < 0 || vc_in[0] != 0 || !vcrypto_cipher_ok(vc_dst)){
            serial_text("[VIRTIO-CRYPTO] FAIL encrypt\r\n");
            return false;
        }
        serial_text("[VIRTIO-CRYPTO] PASS aes-cbc session+encrypt"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
