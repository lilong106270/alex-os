#ifndef LONGOS_XSS_MSR_H
#define LONGOS_XSS_MSR_H
#include "types.h"
/* s209 IA32_XSS claim (supervisor XSS bitmap): MSR 0xDA0, gated by CPUID leaf0D sub1 EAX XSAVES bit3.
   Read-only rdmsr. */
#define XSS_MSR_ID 0xDA0u
static inline bool xss_msr_gate(u32 leaf0d1_eax){ return (leaf0d1_eax & (1u << 3)) != 0; }
static inline u32 xss_msr_bits(u64 v){ return (u32)v; }
static inline bool xss_msr_ok(u32 max_leaf, u32 leaf0d1_eax, u64 v){
    (void)v;
    return max_leaf >= 0xDu && xss_msr_gate(leaf0d1_eax);
}
bool xss_msr_init(void);
#endif
