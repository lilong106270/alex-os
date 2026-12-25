#ifndef LONGOS_CPUID_FACE_H
#define LONGOS_CPUID_FACE_H
#include "types.h"
/* s173 CPUID claim: leaf0 max + vendor
   string (EBX,EDX,ECX), leaf1 family/
   model, leaf 0x80000000 max ext.
   s166 covered hypervisor leaf only.
   Read-only cpuid. */
static inline bool cpuid_face_vendor_ok(u32 ebx, u32 edx, u32 ecx){
    u32 w[3] = { ebx, edx, ecx };
    for(int i = 0; i < 3; i++)
        for(int j = 0; j < 4; j++){
            u32 ch = (w[i] >> (8 * j)) & 0xFFu;
            if(ch < 0x20u || ch > 0x7Eu) return false;
        }
    return true;
}
static inline bool cpuid_face_ok(u32 max_leaf, u32 ebx, u32 edx, u32 ecx,
                                 u32 max_ext){
    return max_leaf >= 1u &&
           cpuid_face_vendor_ok(ebx, edx, ecx) &&
           max_ext >= 0x80000001u;
}
bool cpuid_face_init(void);
#endif
