#ifndef LONGOS_FIXEDCTR_MSR_H
#define LONGOS_FIXEDCTR_MSR_H
#include "types.h"
/* s188 IA32_FIXED_CTR0/1 claim: MSR 0x309/0x30A, gated by
   CPUID leaf0A EAX version>=2 and EDX fixed counter count>=2
   (s178 perfmon covered leaf0A face, s186 perfglobal covered
   0x38D/0x38E/0x38F, s187 perfctr covered PERFEVTSEL0/PMC0).
   Read-only rdmsr. */
#define FIXEDCTR_CTR0_MSR_ID 0x309u
#define FIXEDCTR_CTR1_MSR_ID 0x30Au
static inline u32 fixedctr_msr_count(u32 leaf0a_edx){ return leaf0a_edx & 0x1Fu; }
static inline bool fixedctr_msr_gate(u32 leaf0a_eax, u32 leaf0a_edx){
    return (leaf0a_eax & 0xFFu) >= 2u && fixedctr_msr_count(leaf0a_edx) >= 2u; }
static inline bool fixedctr_msr_ok(u32 max_leaf, u32 leaf0a_eax, u32 leaf0a_edx, u64 ctr0, u64 ctr1){
    (void)ctr0; (void)ctr1;
    return max_leaf >= 0x0Au && fixedctr_msr_gate(leaf0a_eax, leaf0a_edx);
}
bool fixedctr_msr_init(void);
#endif
