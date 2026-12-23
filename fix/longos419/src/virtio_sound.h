#ifndef LONGOS_VIRTIO_SOUND_H
#define LONGOS_VIRTIO_SOUND_H
#include "types.h"

/* s136 virtio-sound (PCI 1af4:1059, device id 25). Modern
   transport; queues: control 0, event 1, tx 2, rx 3.
   Config: jacks u32 @0, streams u32 @4, chmaps u32 @8.
   Control requests carry a le32 code header; PCM_INFO
   (0x0100) takes start_id/count/size and returns that many
   32-byte pcm_info records; SET_PARAMS (0x0101) fixes
   buffer/period bytes, channels, format, rate; PREPARE
   (0x0102) and START (0x0103) arm the stream; the tx queue
   carries a le32 stream_id header plus PCM frames and
   completes with a status record (S_OK = 0x8000).
   Clean implementation from the virtio-sound layout. */
static inline bool vsnd_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1059;
}
#define VSND_CFG_JACKS   0u
#define VSND_CFG_STREAMS 4u
#define VSND_CFG_CHMAPS  8u
#define VSND_Q_CONTROL 0u
#define VSND_Q_EVENT   1u
#define VSND_Q_TX      2u
#define VSND_Q_RX      3u
#define VSND_R_PCM_INFO       0x0100u
#define VSND_R_PCM_SET_PARAMS 0x0101u
#define VSND_R_PCM_PREPARE    0x0102u
#define VSND_R_PCM_START      0x0103u
#define VSND_R_PCM_STOP       0x0104u
#define VSND_R_PCM_RELEASE    0x0105u
#define VSND_S_OK 0x8000u
#define VSND_PCM_INFO_SIZE 32u
#define VSND_DIR_OUTPUT 0u
#define VSND_DIR_INPUT  1u
#define VSND_FMT_S16 5u
#define VSND_RATE_48000 7u
#define VSND_BUFFER_BYTES 16384u
#define VSND_PERIOD_BYTES 4096u
static inline void vsnd_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline u32 vsnd_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 vsnd_get64(const u8 *p){
    return (u64)vsnd_get32(p) | ((u64)vsnd_get32(p + 4) << 32);
}
/* PCM_INFO request: code, start_id, count, size (16B). */
static inline void vsnd_pcm_info_req(u8 *p, u32 start, u32 count){
    vsnd_put32(p, VSND_R_PCM_INFO);
    vsnd_put32(p + 4, start);
    vsnd_put32(p + 8, count);
    vsnd_put32(p + 12, VSND_PCM_INFO_SIZE);
}
/* pcm_info record field offsets. */
#define VSND_INFO_FORMATS 8u
#define VSND_INFO_RATES   16u
#define VSND_INFO_DIR     24u
#define VSND_INFO_CH_MIN  25u
#define VSND_INFO_CH_MAX  26u
static inline bool vsnd_info_ok(const u8 *info){
    if(info[VSND_INFO_DIR] != VSND_DIR_OUTPUT) return false;
    if(info[VSND_INFO_CH_MAX] < 1) return false;
    u64 formats = vsnd_get64(info + VSND_INFO_FORMATS);
    u64 rates = vsnd_get64(info + VSND_INFO_RATES);
    return (formats & (1ull << VSND_FMT_S16)) &&
           (rates & (1ull << VSND_RATE_48000));
}
/* SET_PARAMS request (24B): code, stream_id, buffer_bytes,
   period_bytes, features, channels/format/rate/padding. */
#define VSND_SET_PARAMS_LEN 24u
static inline void vsnd_set_params_req(u8 *p, u32 stream,
                                       u8 channels){
    vsnd_put32(p, VSND_R_PCM_SET_PARAMS);
    vsnd_put32(p + 4, stream);
    vsnd_put32(p + 8, VSND_BUFFER_BYTES);
    vsnd_put32(p + 12, VSND_PERIOD_BYTES);
    vsnd_put32(p + 16, 0);
    p[20] = channels;
    p[21] = (u8)VSND_FMT_S16;
    p[22] = (u8)VSND_RATE_48000;
    p[23] = 0;
}
/* PREPARE/START/STOP/RELEASE request (8B). */
static inline void vsnd_stream_req(u8 *p, u32 code, u32 stream){
    vsnd_put32(p, code);
    vsnd_put32(p + 4, stream);
}
bool virtio_sound_init(void);
#endif
