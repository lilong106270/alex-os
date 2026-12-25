#ifndef LONGOS_BRAND_FACE_H
#define LONGOS_BRAND_FACE_H
#include "types.h"
/* s174 brand-string claim: CPUID leaves
   0x80000002..4, 48 bytes. s173 covered
   leaf0 vendor/family/model only.
   Read-only cpuid. */
static inline bool brand_face_str_ok(const char *s, u32 n){
    u32 end = n;
    while(end > 0 && (s[end - 1] == ' ' || s[end - 1] == 0)) end--;
    if(end == 0) return false;
    for(u32 i = 0; i < end; i++){
        u32 ch = (u8)s[i];
        if(ch < 0x20u || ch > 0x7Eu) return false;
    }
    return true;
}
static inline bool brand_face_ok(u32 max_ext, const char *s, u32 n){
    return max_ext >= 0x80000004u && brand_face_str_ok(s, n);
}
bool brand_face_init(void);
#endif
