#ifndef LONGOS_MTRRFIX_MSR_H
#define LONGOS_MTRRFIX_MSR_H
#include "types.h"
/* s187 IA32_MTRR_FIX64K_00000/FIX16K_80000 claim: MSR 0x250/0x258,
   gated by CPUID leaf1 EDX MTRR bit12 (s169 mtrr_pat covered
   MTRRCAP/PAT, s185 MTRR_DEF_TYPE, s186 PHYSBASE0/PHYSMASK0).
   Read-only rdmsr. */
#define MTRRFIX_FIX64_MSR_ID 0x250u
#define MTRRFIX_FIX16_MSR_ID 0x258u
static inline bool mtrrfix_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrfix_msr_bytes_ok(u64 v){
    for(int i = 0; i < 8; i++) if(((v >> (i * 8)) & 0xFFu) > 7u) return false;
    return true;
}
static inline u32 mtrrfix_msr_type0(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mtrrfix_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 fix64, u64 fix16){
    return max_leaf >= 1u && mtrrfix_msr_gate(leaf1_edx) &&
           mtrrfix_msr_bytes_ok(fix64) && mtrrfix_msr_bytes_ok(fix16);
}
bool mtrrfix_msr_init(void);
#endif
