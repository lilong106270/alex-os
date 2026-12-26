#ifndef LONGOS_MTRRPHYS2_MSR_H
#define LONGOS_MTRRPHYS2_MSR_H
#include "types.h"
/* s190 IA32_MTRR_PHYSBASE2/PHYSMASK2 claim: MSR 0x204/0x205,
   gated by CPUID leaf1 EDX MTRR bit12 (s186 mtrrphys covered
   PHYSBASE0/PHYSMASK0 0x200/0x201, s189 mtrrphys1 0x202/0x203). Read-only rdmsr. */
#define MTRRPHYS2_BASE_MSR_ID 0x204u
#define MTRRPHYS2_MASK_MSR_ID 0x205u
static inline bool mtrrphys2_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrphys2_msr_hi_ok(u64 v){ return (v >> 48) == 0u; }
static inline u32 mtrrphys2_msr_type(u64 base){ return (u32)(base & 0xFFu); }
static inline u32 mtrrphys2_msr_valid(u64 mask){ return (u32)((mask >> 11) & 1u); }
static inline bool mtrrphys2_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 base, u64 mask){
    return max_leaf >= 1u && mtrrphys2_msr_gate(leaf1_edx) &&
           mtrrphys2_msr_type(base) <= 7u &&
           mtrrphys2_msr_hi_ok(base) && mtrrphys2_msr_hi_ok(mask);
}
bool mtrrphys2_msr_init(void);
#endif
