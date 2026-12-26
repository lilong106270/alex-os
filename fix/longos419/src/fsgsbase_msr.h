#ifndef LONGOS_FSGSBASE_MSR_H
#define LONGOS_FSGSBASE_MSR_H
#include "types.h"
/* s184 IA32_FS_BASE/GS_BASE claim: MSRs 0xC0000100/0xC0000101,
   gated by CPUID 0x80000001 EDX SYSCALL bit11 (s183 covered
   TSC_AUX 0xC0000103). Read-only rdmsr, never writes MSR. */
#define FS_BASE_MSR_ID 0xC0000100u
#define GS_BASE_MSR_ID 0xC0000101u
static inline bool fsgsbase_msr_gate(u32 ext_edx){ return (ext_edx & (1u << 11)) != 0; }
static inline bool fsgsbase_msr_base_ok(u64 v){ return (v >> 48) == 0u; }
static inline bool fsgsbase_msr_ok(u32 max_ext, u32 ext_edx, u64 fs, u64 gs){
    return max_ext >= 0x80000001u && fsgsbase_msr_gate(ext_edx) &&
           fsgsbase_msr_base_ok(fs) && fsgsbase_msr_base_ok(gs);
}
bool fsgsbase_msr_init(void);
#endif
