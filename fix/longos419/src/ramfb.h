#ifndef LONGOS_RAMFB_H
#define LONGOS_RAMFB_H
#include "types.h"

/* s141 ramfb: fw_cfg etc/ramfb standalone framebuffer.
   Config is 24 bytes, all big-endian: u64 addr, u32
   fourcc, u32 width, u32 height, u32 stride. Writing it
   via the fw_cfg data port programs the display; reading
   it back returns the active config. Clean implementation
   from the ramfb fw_cfg layout. */
#define RAMFB_FILE "etc/ramfb"
#define RAMFB_CFG_LEN 24u
#define RAMFB_FOURCC_XR24 0x34325258u /* 'XR24' XRGB8888 */
#define RAMFB_WIDTH 640u
#define RAMFB_HEIGHT 480u
#define RAMFB_STRIDE (RAMFB_WIDTH * 4u)
#define RAMFB_FB_BYTES (RAMFB_STRIDE * RAMFB_HEIGHT)
#define RAMFB_PIXEL_FIRST 0xFF1410A1u
#define RAMFB_PIXEL_LAST 0xFFA11014u

static inline void ramfb_put_be64(u8 *p, u64 v){
    for(int i = 7; i >= 0; i--){ p[i] = (u8)v; v >>= 8; }
}
static inline void ramfb_put_be32(u8 *p, u32 v){
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);  p[3] = (u8)v;
}
static inline u64 ramfb_get_be64(const u8 *p){
    u64 v = 0;
    for(int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}
static inline u32 ramfb_get_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}
static inline void ramfb_cfg_encode(u8 cfg[RAMFB_CFG_LEN],
                                    u64 addr){
    ramfb_put_be64(cfg, addr);
    ramfb_put_be32(cfg + 8, RAMFB_FOURCC_XR24);
    ramfb_put_be32(cfg + 12, RAMFB_WIDTH);
    ramfb_put_be32(cfg + 16, RAMFB_HEIGHT);
    ramfb_put_be32(cfg + 20, RAMFB_STRIDE);
}
static inline bool ramfb_cfg_matches(const u8 cfg[RAMFB_CFG_LEN],
                                     u64 addr){
    return ramfb_get_be64(cfg) == addr &&
           ramfb_get_be32(cfg + 8) == RAMFB_FOURCC_XR24 &&
           ramfb_get_be32(cfg + 12) == RAMFB_WIDTH &&
           ramfb_get_be32(cfg + 16) == RAMFB_HEIGHT &&
           ramfb_get_be32(cfg + 20) == RAMFB_STRIDE;
}
static inline u32 ramfb_pixel(u32 x, u32 y){
    if(x == 0 && y == 0) return RAMFB_PIXEL_FIRST;
    if(x == RAMFB_WIDTH - 1 && y == RAMFB_HEIGHT - 1)
        return RAMFB_PIXEL_LAST;
    return 0xFF000000u | ((x & 0xFFu) << 16) |
           ((y & 0xFFu) << 8) | ((x ^ y) & 0xFFu);
}
bool ramfb_init(void);
#endif
