#ifndef LONGOS_BNDCFGS_MSR_H
#define LONGOS_BNDCFGS_MSR_H
#include "types.h"
/* s210 IA32_BNDCFGS claim (MPX bound config): MSR 0xD90, gated by CPUID leaf7 sub0 EBX MPX bit14.
   Read-only rdmsr. */
#define BNDCFGS_MSR_ID 0xD90u
static inline bool bndcfgs_msr_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 14)) != 0; }
static inline u32 bndcfgs_msr_cfg(u64 v){ return (u32)v; }
static inline u32 bndcfgs_msr_en(u64 v){ return (u32)(v & 1u); }
static inline bool bndcfgs_msr_ok(u32 max_leaf, u32 leaf7_ebx, u64 v){
    (void)v;
    return max_leaf >= 7u && bndcfgs_msr_gate(leaf7_ebx);
}
bool bndcfgs_msr_init(void);
#endif
