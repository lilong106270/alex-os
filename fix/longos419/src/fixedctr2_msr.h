#ifndef LONGOS_FIXEDCTR2_MSR_H
#define LONGOS_FIXEDCTR2_MSR_H
#include "types.h"
/* s189 IA32_FIXED_CTR2 claim: MSR 0x30B, gated by CPUID leaf0A
   EAX version>=2 and EDX fixed counter count>=3 (s188 fixedctr
   covered FIXED_CTR0/1 0x309/0x30A, s186 perfglobal covered
   0x38D/0x38E/0x38F). Read-only rdmsr. */
#define FIXEDCTR2_CTR2_MSR_ID 0x30Bu
static inline u32 fixedctr2_msr_count(u32 leaf0a_edx){ return leaf0a_edx & 0x1Fu; }
static inline bool fixedctr2_msr_gate(u32 leaf0a_eax, u32 leaf0a_edx){
    return (leaf0a_eax & 0xFFu) >= 2u && fixedctr2_msr_count(leaf0a_edx) >= 3u; }
static inline bool fixedctr2_msr_ok(u32 max_leaf, u32 leaf0a_eax, u32 leaf0a_edx, u64 ctr2){
    (void)ctr2;
    return max_leaf >= 0x0Au && fixedctr2_msr_gate(leaf0a_eax, leaf0a_edx);
}
bool fixedctr2_msr_init(void);
#endif
