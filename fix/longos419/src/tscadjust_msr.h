#ifndef LONGOS_TSCADJUST_MSR_H
#define LONGOS_TSCADJUST_MSR_H
#include "types.h"
/* s188 IA32_TSC_ADJUST claim: MSR 0x3B, gated by CPUID leaf7
   sub0 EBX TSC_ADJUST bit1 (s170 tsc_face only rdtsc, s183
   TSC_AUX 0xC0000103, s185 TSC MSR 0x10). Read-only rdmsr. */
#define TSCADJUST_MSR_ID 0x3Bu
static inline bool tscadjust_msr_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 1)) != 0; }
static inline u32 tscadjust_msr_sign(u64 v){ return (u32)(v >> 63); }
static inline bool tscadjust_msr_ok(u32 max_leaf, u32 leaf7_ebx, u64 v){
    (void)v;
    return max_leaf >= 7u && tscadjust_msr_gate(leaf7_ebx);
}
bool tscadjust_msr_init(void);
#endif
