#ifndef LONGOS_FWCFG_H
#define LONGOS_FWCFG_H
#include "types.h"

/* s128 QEMU fw_cfg, PIO interface: selector port 0x510 (16-bit
   write), data port 0x511 (8-bit read, auto-incrementing offset
   reset by each selector write). Directory entries are big-endian. */
#define FWCFG_SEL_PORT   0x510
#define FWCFG_DATA_PORT  0x511
#define FWCFG_SEL_SIGNATURE 0x0000
#define FWCFG_SEL_ID        0x0001
#define FWCFG_SEL_FILE_DIR  0x0019
#define FWCFG_DIR_ENTRY_LEN 64
#define FWCFG_NAME_LEN      56

static inline u32 fwcfg_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}
static inline u16 fwcfg_be16(const u8 *p){
    return (u16)(((u16)p[0] << 8) | (u16)p[1]);
}
static inline bool fwcfg_sig_ok(const u8 *p){
    return p[0] == 'Q' && p[1] == 'E' && p[2] == 'M' && p[3] == 'U';
}
/* Directory entry layout: size BE32 @0, select BE16 @4,
   reserved BE16 @6, name[56] @8. */
static inline u32 fwcfg_entry_size(const u8 *e){ return fwcfg_be32(e); }
static inline u16 fwcfg_entry_select(const u8 *e){ return fwcfg_be16(e + 4); }
static inline bool fwcfg_entry_name_is(const u8 *e, const char *want){
    u32 i = 0;
    while(want[i]){
        if(i >= FWCFG_NAME_LEN || e[8 + i] != (u8)want[i]) return false;
        i++;
    }
    return i < FWCFG_NAME_LEN && e[8 + i] == 0;
}
bool fwcfg_init(void);
/* s129: true when the fw_cfg directory lists name. Absent
   signature (real hardware) is false. */
bool fwcfg_has_file(const char *name);
#endif
