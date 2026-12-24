#ifndef LONGOS_VMCOREINFO_H
#define LONGOS_VMCOREINFO_H
#include "types.h"

/* s146 vmcoreinfo: QEMU exposes a writable fw_cfg
   file etc/vmcoreinfo; the guest writes its vmcoreinfo
   ELF note there so the host crash dump can recover
   kernel layout. Note header is the ELF note shape:
   namesz u32 LE, descsz u32 LE, type u32 LE, then the
   name padded to 4 bytes. Clean implementation. */
#define VMCOREINFO_FILE "etc/vmcoreinfo"
#define VMCOREINFO_MIN_SIZE 16u
#define VMCOREINFO_NOTE_LEN 32u
#define VMCOREINFO_NAME "VMCOREINFO"
#define VMCOREINFO_NAMESZ 11u   /* strlen + NUL */

static inline void vmcoreinfo_put32le(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline u32 vmcoreinfo_get32le(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
/* Build a 32-byte probe note: header + name + marker
   descriptor ("ALEXS146" + zeros). */
static inline void vmcoreinfo_build_note(u8 *out){
    for(u32 i = 0; i < VMCOREINFO_NOTE_LEN; i++) out[i] = 0;
    vmcoreinfo_put32le(out + 0, VMCOREINFO_NAMESZ);
    vmcoreinfo_put32le(out + 4, 8u);          /* descsz */
    vmcoreinfo_put32le(out + 8, 0u);          /* type */
    const char *n = VMCOREINFO_NAME;
    for(u32 i = 0; i < VMCOREINFO_NAMESZ - 1; i++)
        out[12 + i] = (u8)n[i];
    const char *d = "ALEXS146";
    for(u32 i = 0; i < 8; i++) out[24 + i] = (u8)d[i];
}
static inline bool vmcoreinfo_note_ok(const u8 *p, u32 len){
    if(!p || len < VMCOREINFO_NOTE_LEN) return false;
    if(vmcoreinfo_get32le(p + 0) != VMCOREINFO_NAMESZ) return false;
    if(vmcoreinfo_get32le(p + 4) != 8u) return false;
    const char *n = VMCOREINFO_NAME;
    for(u32 i = 0; i < VMCOREINFO_NAMESZ - 1; i++)
        if(p[12 + i] != (u8)n[i]) return false;
    const char *d = "ALEXS146";
    for(u32 i = 0; i < 8; i++)
        if(p[24 + i] != (u8)d[i]) return false;
    return true;
}
static inline bool vmcoreinfo_prefix_ok(const u8 *p, const u8 *note,
                                        u32 len){
    if(!p || !note || len == 0 || len > VMCOREINFO_NOTE_LEN)
        return false;
    for(u32 i = 0; i < len; i++)
        if(p[i] != note[i]) return false;
    return true;
}
bool vmcoreinfo_init(void);
#endif
