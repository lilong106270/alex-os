/* virtio_sound.c - s136 virtio-sound PCM output, polled.
   Modern transport; PCM_INFO on stream 0, SET_PARAMS
   48kHz S16, PREPARE/START, one period over the tx queue,
   STOP/RELEASE. No device is silent; a present device is
   loud, never fatal. */
#include "virtio_sound.h"
#ifndef VSND_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vs_mod;
static vring_t vs_ctrlq, vs_eventq, vs_txq, vs_rxq;
static u16 vs_ctrl_ntf, vs_event_ntf, vs_tx_ntf, vs_rx_ntf;
static u8 vs_req[64] __attribute__((aligned(16)));
static u8 vs_resp[128] __attribute__((aligned(16)));
static u8 vs_txbuf[4 + VSND_PERIOD_BYTES]
    __attribute__((aligned(16)));
static u8 vs_status[8] __attribute__((aligned(16)));
static u8 vs_hdrs[4][4] __attribute__((aligned(16)));
static u8 vs_stats[4][8] __attribute__((aligned(16)));

static void vs_desc(vring_t *q, u32 i, void *buf, u32 len,
                    u16 flags, u16 next){
    q->desc[i].addr = (u64)(uptr)buf;
    q->desc[i].len = len;
    q->desc[i].flags = flags;
    q->desc[i].next = next;
}

/* One control request; returns response code or -1. */
static long vs_ctrl(u32 req_len, u32 resp_len){
    for(u32 k = 0; k < sizeof(vs_resp); k++) vs_resp[k] = 0xFF;
    vs_desc(&vs_ctrlq, 0, vs_req, req_len, VRING_DESC_F_NEXT, 1);
    vs_desc(&vs_ctrlq, 1, vs_resp, resp_len,
            VRING_DESC_F_WRITE, 0);
    long r = virtio_modern_submit_wait(&vs_mod, vs_ctrl_ntf,
                                       VSND_Q_CONTROL, &vs_ctrlq);
    if(r < 0) return -1;
    return (long)vsnd_get32(vs_resp);
}

bool virtio_sound_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vsnd_id_match(dv->vendor, dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vs_mod)){
            serial_text("[VIRTIO-SOUND] FAIL caps\r\n");
            return false;
        }
        virtio_modern_begin(&vs_mod);
        u64 feats = virtio_modern_host_features(&vs_mod);
        virtio_modern_guest_features(&vs_mod,
                                     feats & (1ull << 32));
        if(!virtio_modern_features_ok(&vs_mod)){
            serial_text("[VIRTIO-SOUND] FAIL features_ok\r\n");
            return false;
        }
        u32 jacks = 0, streams = 0, chmaps = 0;
        virtio_modern_config_read(&vs_mod, VSND_CFG_JACKS,
                                  &jacks, 4);
        virtio_modern_config_read(&vs_mod, VSND_CFG_STREAMS,
                                  &streams, 4);
        virtio_modern_config_read(&vs_mod, VSND_CFG_CHMAPS,
                                  &chmaps, 4);
        serial_text("[VIRTIO-SOUND] claim jacks=");
        serial_hex32(jacks);
        serial_text(" streams="); serial_hex32(streams);
        serial_text(" chmaps="); serial_hex32(chmaps);
        serial_text(" feats="); serial_hex64(feats);
        serial_text("\r\n");
        if(streams == 0 || streams > 64){
            serial_text("[VIRTIO-SOUND] FAIL cfg\r\n");
            return false;
        }
        if(!virtio_modern_queue_init(&vs_mod, VSND_Q_CONTROL,
                                     &vs_ctrlq, &vs_ctrl_ntf) ||
           !virtio_modern_queue_init(&vs_mod, VSND_Q_EVENT,
                                     &vs_eventq, &vs_event_ntf) ||
           !virtio_modern_queue_init(&vs_mod, VSND_Q_TX,
                                     &vs_txq, &vs_tx_ntf) ||
           !virtio_modern_queue_init(&vs_mod, VSND_Q_RX,
                                     &vs_rxq, &vs_rx_ntf)){
            serial_text("[VIRTIO-SOUND] FAIL queues\r\n");
            return false;
        }
        virtio_modern_driver_ok(&vs_mod);
        vsnd_pcm_info_req(vs_req, 0, 1);
        long code = vs_ctrl(16, 4 + VSND_PCM_INFO_SIZE);
        const u8 *info = vs_resp + 4;
        serial_text("[VIRTIO-SOUND] pcm_info code=");
        serial_hex32((u32)code);
        serial_text(" dir=");
        serial_hex32(info[VSND_INFO_DIR]);
        serial_text(" ch=");
        serial_hex32(info[VSND_INFO_CH_MIN]);
        serial_text("-");
        serial_hex32(info[VSND_INFO_CH_MAX]);
        serial_text(" formats=");
        serial_hex64(vsnd_get64(info + VSND_INFO_FORMATS));
        serial_text(" rates=");
        serial_hex64(vsnd_get64(info + VSND_INFO_RATES));
        serial_text("\r\n");
        if(code != (long)VSND_S_OK || !vsnd_info_ok(info)){
            serial_text("[VIRTIO-SOUND] FAIL pcm_info\r\n");
            return false;
        }
        u8 channels = info[VSND_INFO_CH_MAX] >= 2 ? 2 : 1;
        vsnd_set_params_req(vs_req, 0, channels);
        code = vs_ctrl(VSND_SET_PARAMS_LEN, 4);
        serial_text("[VIRTIO-SOUND] set_params code=");
        serial_hex32((u32)code);
        serial_text(" txq_size="); serial_hex32(vs_txq.size);
        serial_text(" tx_ntf="); serial_hex32(vs_tx_ntf);
        serial_text("\r\n");
        if(code != (long)VSND_S_OK){
            serial_text("[VIRTIO-SOUND] FAIL set_params code=");
            serial_hex32((u32)code);
            serial_text("\r\n");
            return false;
        }
        vsnd_stream_req(vs_req, VSND_R_PCM_PREPARE, 0);
        code = vs_ctrl(8, 4);
        if(code != (long)VSND_S_OK){
            serial_text("[VIRTIO-SOUND] FAIL prepare code=");
            serial_hex32((u32)code);
            serial_text("\r\n");
            return false;
        }
        /* Four periods of square wave on the tx queue,
           posted together; poll for completions. */
        for(u32 k = 0; k < VSND_PERIOD_BYTES / 2; k++){
            u16 v = ((k / 54) & 1) ? (u16)-8000 : 8000;
            vs_txbuf[4 + 2 * k] = (u8)v;
            vs_txbuf[4 + 2 * k + 1] = (u8)(v >> 8);
        }
        for(u32 n = 0; n < 4; n++){
            vsnd_put32(vs_hdrs[n], 0);
            for(u32 k = 0; k < 8; k++) vs_stats[n][k] = 0xFF;
            vs_desc(&vs_txq, 3 * n, vs_hdrs[n], 4,
                    VRING_DESC_F_NEXT, (u16)(3 * n + 1));
            vs_desc(&vs_txq, 3 * n + 1, vs_txbuf + 4,
                    VSND_PERIOD_BYTES, VRING_DESC_F_NEXT,
                    (u16)(3 * n + 2));
            vs_desc(&vs_txq, 3 * n + 2, vs_stats[n], 8,
                    VRING_DESC_F_WRITE, 0);
            vs_txq.avail_ring[vs_txq.avail_pos % vs_txq.size] =
                (u16)(3 * n);
            vs_txq.avail_pos++;
        }
        __asm__ volatile("mfence" ::: "memory");
        *vs_txq.avail_idx = vs_txq.avail_pos;
        __asm__ volatile("mfence" ::: "memory");
        virtio_modern_notify(&vs_mod, vs_tx_ntf, VSND_Q_TX);
        vsnd_stream_req(vs_req, VSND_R_PCM_START, 0);
        code = vs_ctrl(8, 4);
        serial_text("[VIRTIO-SOUND] start code=");
        serial_hex32((u32)code);
        serial_text("\r\n");
        if(code != (long)VSND_S_OK){
            serial_text("[VIRTIO-SOUND] FAIL start\r\n");
            return false;
        }
        u32 done = 0;
        for(u32 t = 0; t < 400000000u && done < 4; t++){
            if(*vs_txq.used_idx != vs_txq.used_pos){
                __asm__ volatile("mfence" ::: "memory");
                vs_txq.used_pos++;
                done++;
            }
        }
        long r = (long)done;
        u32 tstatus = vsnd_get32(vs_stats[0]);
        u32 latency = vsnd_get32(vs_stats[0] + 4);
        serial_text("[VIRTIO-SOUND] tx done=");
        serial_hex32(done);
        serial_text(" status="); serial_hex32(tstatus);
        serial_text(" latency="); serial_hex32(latency);
        serial_text("\r\n");
        vsnd_stream_req(vs_req, VSND_R_PCM_STOP, 0);
        (void)vs_ctrl(8, 4);
        vsnd_stream_req(vs_req, VSND_R_PCM_RELEASE, 0);
        (void)vs_ctrl(8, 4);
        if(r < 1 || tstatus != VSND_S_OK){
            serial_text("[VIRTIO-SOUND] FAIL tx\r\n");
            return false;
        }
        serial_text("[VIRTIO-SOUND] PASS pcm 48k s16 tx"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
