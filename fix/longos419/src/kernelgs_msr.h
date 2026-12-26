#ifndef LONGOS_KERNELGS_MSR_H
#define LONGOS_KERNELGS_MSR_H
#include "types.h"
/* s185 IA32_KERNEL_GS_BASE claim: MSR 0xC0000102, gated by
   CPUID 0x80000001 EDX SYSCALL bit11 (s184 covered FS/GS_BASE
   0xC0000100/101, s183 TSC_AUX 0xC0000103). Read-only rdmsr. */
#define KERNEL_GS_BASE_MSR_ID 0xC0000102u
static inline bool kernelgs_msr_gate(u32 ext_edx){ return (ext_edx & (1u << 11)) != 0; }
static inline bool kernelgs_msr_base_ok(u64 v){ return (v >> 48) == 0u; }
static inline bool kernelgs_msr_ok(u32 max_ext, u32 ext_edx, u64 v){
    return max_ext >= 0x80000001u && kernelgs_msr_gate(ext_edx) &&
           kernelgs_msr_base_ok(v);
}
bool kernelgs_msr_init(void);
#endif
