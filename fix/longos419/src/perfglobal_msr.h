#ifndef LONGOS_PERFGLOBAL_MSR_H
#define LONGOS_PERFGLOBAL_MSR_H
#include "types.h"
/* s186 IA32_FIXED_CTR_CTRL/GLOBAL_STATUS/GLOBAL_CTRL claim:
   MSR 0x38D/0x38E/0x38F, gated by CPUID leaf0A EAX version>=2
   (s178 perfmon covered the leaf0A face). Read-only rdmsr. */
#define PERFGLOBAL_FIXED_MSR_ID 0x38Du
#define PERFGLOBAL_STATUS_MSR_ID 0x38Eu
#define PERFGLOBAL_CTRL_MSR_ID 0x38Fu
static inline bool perfglobal_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 2u; }
static inline bool perfglobal_msr_reserved_ok(u64 fixed){ return (fixed >> 16) == 0u; }
static inline bool perfglobal_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 fixed){
    return max_leaf >= 0x0Au && perfglobal_msr_gate(leaf0a_eax) &&
           perfglobal_msr_reserved_ok(fixed);
}
bool perfglobal_msr_init(void);
#endif
