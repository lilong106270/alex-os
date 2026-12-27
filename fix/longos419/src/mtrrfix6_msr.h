#ifndef LONGOS_MTRRFIX6_MSR_H
#define LONGOS_MTRRFIX6_MSR_H
#include "types.h"
/* s201 IA32_MTRR_FIX4K_F8000 claim: MSR 0x26F (fixed MTRR last),
   gated by CPUID leaf1 EDX MTRR bit12 (s187/s199/s200 mtrrfix
   series covered 0x250/0x258/0x259/0x268-0x26E).
   Read-only rdmsr. */
#define MTRRFIX6_FIX4K_MSR_ID 0x26Fu
static inline bool mtrrfix6_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrfix6_msr_bytes_ok(u64 v){
    for(int i = 0; i < 8; i++) if(((v >> (i * 8)) & 0xFFu) > 7u) return false;
    return true;
}
static inline u32 mtrrfix6_msr_type0(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mtrrfix6_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 fix4k){
    return max_leaf >= 1u && mtrrfix6_msr_gate(leaf1_edx) &&
           mtrrfix6_msr_bytes_ok(fix4k);
}
bool mtrrfix6_msr_init(void);
#endif
