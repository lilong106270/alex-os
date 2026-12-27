#ifndef LONGOS_MTRRFIX2_MSR_H
#define LONGOS_MTRRFIX2_MSR_H
#include "types.h"
/* s199 IA32_MTRR_FIX16K_A0000/FIX4K_C0000 claim: MSR 0x259/0x268,
   gated by CPUID leaf1 EDX MTRR bit12 (s187 mtrrfix covered
   FIX64K_00000/FIX16K_80000 0x250/0x258).
   Read-only rdmsr. */
#define MTRRFIX2_FIX16A_MSR_ID 0x259u
#define MTRRFIX2_FIX4K_MSR_ID 0x268u
static inline bool mtrrfix2_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrfix2_msr_bytes_ok(u64 v){
    for(int i = 0; i < 8; i++) if(((v >> (i * 8)) & 0xFFu) > 7u) return false;
    return true;
}
static inline u32 mtrrfix2_msr_type0(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mtrrfix2_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 fix16a, u64 fix4k){
    return max_leaf >= 1u && mtrrfix2_msr_gate(leaf1_edx) &&
           mtrrfix2_msr_bytes_ok(fix16a) && mtrrfix2_msr_bytes_ok(fix4k);
}
bool mtrrfix2_msr_init(void);
#endif
