#ifndef LONGOS_VIRTIO_9P_H
#define LONGOS_VIRTIO_9P_H
#include "types.h"

/* s130 virtio-9p (PCI 1af4:1049 non-transitional, device id 9).
   Modern transport, single request queue (0). 9P2000.u messages:
   size[4] type[1] tag[2] body..., all little-endian; strings are
   len[2]+bytes. Config: tag_len u16 @0, tag bytes @2 (feature
   VIRTIO_9P_MOUNT_TAG bit0). Clean implementation from the 9P
   protocol layout. */
#define V9P_F_MOUNT_TAG 0x1ull
#define V9P_TVERSION 100
#define V9P_RVERSION 101
#define V9P_TATTACH  104
#define V9P_RATTACH  105
#define V9P_TWALK    110
#define V9P_RWALK    111
#define V9P_TOPEN    112
#define V9P_ROPEN    113
#define V9P_TREAD    116
#define V9P_RREAD    117
#define V9P_TCLUNK   120
#define V9P_RCLUNK   121
#define V9P_RERROR   107
#define V9P_NOFID    0xFFFFFFFFu
#define V9P_NOTAG    0xFFFFu
#define V9P_MSIZE    8192u
#define V9P_HDR_LEN  7u

static inline bool v9p_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1049;
}
static inline void v9p_put16(u8 *p, u16 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
}
static inline void v9p_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline u16 v9p_get16(const u8 *p){
    return (u16)(p[0] | ((u16)p[1] << 8));
}
static inline u32 v9p_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
/* Write a 9P string (len[2]+bytes); returns bytes written. */
static inline u32 v9p_put_str(u8 *p, const char *s){
    u32 n = 0;
    while(s[n]) n++;
    v9p_put16(p, (u16)n);
    for(u32 i = 0; i < n; i++) p[2 + i] = (u8)s[i];
    return 2 + n;
}
/* Seal a message: size field covers the whole message. */
static inline u32 v9p_seal(u8 *p, u8 type, u16 tag, u32 body_len){
    u32 total = V9P_HDR_LEN + body_len;
    v9p_put32(p, total);
    p[4] = type;
    v9p_put16(p + 5, tag);
    return total;
}
/* Response check: size sane, type and tag as expected. */
static inline bool v9p_resp_ok(const u8 *p, u32 got, u8 want_type,
                               u16 want_tag){
    if(got < V9P_HDR_LEN) return false;
    u32 size = v9p_get32(p);
    if(size < V9P_HDR_LEN || size > got) return false;
    return p[4] == want_type && v9p_get16(p + 5) == want_tag;
}
/* Rread payload: count[4] @7, data @11. 0 when malformed. */
static inline u32 v9p_rread_count(const u8 *p, u32 got){
    if(got < 11) return 0;
    u32 n = v9p_get32(p + 7);
    if(n > got - 11) return 0;
    return n;
}
/* Rwalk nwqid[2] @7; walk of one name succeeds iff nwqid == 1. */
static inline bool v9p_rwalk_ok(const u8 *p, u32 got, u16 want){
    if(got < 9) return false;
    return v9p_get16(p + 7) == want;
}
bool virtio_9p_init(void);
#endif
