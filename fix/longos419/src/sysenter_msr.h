#ifndef LONGOS_SYSENTER_MSR_H
#define LONGOS_SYSENTER_MSR_H
#include "types.h"
/* s184 IA32_SYSENTER_CS/ESP/EIP claim: MSRs 0x174/0x175/0x176,
   gated by CPUID leaf1 EDX SEP bit11. Read-only rdmsr. */
#define SYSENTER_CS_MSR_ID 0x174u
#define SYSENTER_ESP_MSR_ID 0x175u
#define SYSENTER_EIP_MSR_ID 0x176u
static inline bool sysenter_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 11)) != 0; }
static inline bool sysenter_msr_cs_ok(u64 cs){ return cs < 0x10000u; }
static inline bool sysenter_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 cs){
    return max_leaf >= 1u && sysenter_msr_gate(leaf1_edx) && sysenter_msr_cs_ok(cs);
}
bool sysenter_msr_init(void);
#endif
