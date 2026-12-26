#ifndef LONGOS_MTRRDEF_MSR_H
#define LONGOS_MTRRDEF_MSR_H
#include "types.h"
/* s185 IA32_MTRR_DEF_TYPE claim: MSR 0x2FF default memory type,
   gated by CPUID leaf1 EDX MTRR bit12 (s169 mtrr_pat covered
   MTRRCAP/PAT only). Read-only rdmsr, never writes MSR. */
#define MTRRDEF_MSR_ID 0x2FFu
static inline bool mtrrdef_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrdef_msr_reserved_ok(u64 v){ return (v >> 12) == 0u; }
static inline u32 mtrrdef_msr_type(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mtrrdef_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    return max_leaf >= 1u && mtrrdef_msr_gate(leaf1_edx) &&
           mtrrdef_msr_reserved_ok(v);
}
bool mtrrdef_msr_init(void);
#endif
