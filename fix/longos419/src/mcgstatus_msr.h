#ifndef LONGOS_MCGSTATUS_MSR_H
#define LONGOS_MCGSTATUS_MSR_H
#include "types.h"
/* s183 IA32_MCG_STATUS claim: MSR 0x17A MCIP/RIPV/EIPV,
   gated by CPUID leaf1 EDX MCA bit14 (s182 covered
   MCG_CAP 0x179). Read-only rdmsr, never writes MSR. */
#define MCGSTATUS_MSR_ID 0x17Au
static inline bool mcgstatus_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline bool mcgstatus_msr_ripv(u64 v){ return (v & 1u) != 0; }
static inline bool mcgstatus_msr_eipv(u64 v){ return (v & 2u) != 0; }
static inline bool mcgstatus_msr_mcip(u64 v){ return (v & 4u) != 0; }
static inline bool mcgstatus_msr_ok(u32 max_leaf, u32 leaf1_edx){
    return max_leaf >= 1u && mcgstatus_msr_gate(leaf1_edx);
}
bool mcgstatus_msr_init(void);
#endif
