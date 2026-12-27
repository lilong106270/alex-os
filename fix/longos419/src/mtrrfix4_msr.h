#ifndef LONGOS_MTRRFIX4_MSR_H
#define LONGOS_MTRRFIX4_MSR_H
#include "types.h"
/* s200 IA32_MTRR_FIX4K_D8000/FIX4K_E0000 claim: MSR 0x26B/0x26C,
   gated by CPUID leaf1 EDX MTRR bit12 (s187 mtrrfix covered
   FIX64K_00000/FIX16K_80000 0x250/0x258, s199 mtrrfix2 covered
   FIX16K_A0000/FIX4K_C0000 0x259/0x268).
   Read-only rdmsr. */
#define MTRRFIX4_FIX4KA_MSR_ID 0x26Bu
#define MTRRFIX4_FIX4KB_MSR_ID 0x26Cu
static inline bool mtrrfix4_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 12)) != 0; }
static inline bool mtrrfix4_msr_bytes_ok(u64 v){
    for(int i = 0; i < 8; i++) if(((v >> (i * 8)) & 0xFFu) > 7u) return false;
    return true;
}
static inline u32 mtrrfix4_msr_type0(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mtrrfix4_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 fix4ka, u64 fix4kb){
    return max_leaf >= 1u && mtrrfix4_msr_gate(leaf1_edx) &&
           mtrrfix4_msr_bytes_ok(fix4ka) && mtrrfix4_msr_bytes_ok(fix4kb);
}
bool mtrrfix4_msr_init(void);
#endif
