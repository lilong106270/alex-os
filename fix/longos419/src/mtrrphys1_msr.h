#ifndef LONGOS_MTRRPHYS1_MSR_H
#define LONGOS_MTRRPHYS1_MSR_H
#include "types.h"
/* s189 IA32_MTRR_PHYSBASE1/PHYSMASK1 claim: MSR 0x202/0x203,
   gated by CPUID leaf1 EDX MTRR bit12 (s186 mtrrphys covered
   PHYSBASE0/PHYSMASK0 0x200/0x201). Read-only rdmsr. */
#define MTRRPHYS1_BASE_MSR_ID 0x202u
#define MTRRPHYS1_MASK_MSR_ID 0x203u
static inline bool mtrrphys1_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrphys1_msr_hi_ok(u64 v){ return (v >> 48) == 0u; }
static inline u32 mtrrphys1_msr_type(u64 base){ return (u32)(base & 0xFFu); }
static inline u32 mtrrphys1_msr_valid(u64 mask){ return (u32)((mask >> 11) & 1u); }
static inline bool mtrrphys1_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 base, u64 mask){
    return max_leaf >= 1u && mtrrphys1_msr_gate(leaf1_edx) &&
           mtrrphys1_msr_type(base) <= 7u &&
           mtrrphys1_msr_hi_ok(base) && mtrrphys1_msr_hi_ok(mask);
}
bool mtrrphys1_msr_init(void);
#endif
