#ifndef LONGOS_MTRRPHYS4_MSR_H
#define LONGOS_MTRRPHYS4_MSR_H
#include "types.h"
/* s192 IA32_MTRR_PHYSBASE4/PHYSMASK4 claim: MSR 0x208/0x209,
   gated by CPUID leaf1 EDX MTRR bit12 (s186 mtrrphys covered
   PHYSBASE0/PHYSMASK0 0x200/0x201, s189 mtrrphys1 0x202/0x203, s190 mtrrphys2 0x204/0x205, s191 mtrrphys3 0x206/0x207). Read-only rdmsr. */
#define MTRRPHYS4_BASE_MSR_ID 0x208u
#define MTRRPHYS4_MASK_MSR_ID 0x209u
static inline bool mtrrphys4_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrphys4_msr_hi_ok(u64 v){ return (v >> 48) == 0u; }
static inline u32 mtrrphys4_msr_type(u64 base){ return (u32)(base & 0xFFu); }
static inline u32 mtrrphys4_msr_valid(u64 mask){ return (u32)((mask >> 11) & 1u); }
static inline bool mtrrphys4_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 base, u64 mask){
    return max_leaf >= 1u && mtrrphys4_msr_gate(leaf1_edx) &&
           mtrrphys4_msr_type(base) <= 7u &&
           mtrrphys4_msr_hi_ok(base) && mtrrphys4_msr_hi_ok(mask);
}
bool mtrrphys4_msr_init(void);
#endif
