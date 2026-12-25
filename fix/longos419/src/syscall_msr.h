#ifndef LONGOS_SYSCALL_MSR_H
#define LONGOS_SYSCALL_MSR_H
#include "types.h"
/* s172 syscall-MSR claim: IA32_STAR
   0xC0000081, IA32_LSTAR 0xC0000082,
   IA32_CSTAR 0xC0000083, IA32_SFMASK
   0xC0000084. lx.c writes STAR/LSTAR/
   SFMASK internally; claim face
   uncovered. Read-only rdmsr. */
static inline bool syscall_msr_gate_ok(u32 leaf1_edx, u32 leaf80000001_edx){
    return (leaf1_edx & (1u << 5)) != 0 &&
           (leaf80000001_edx & (1u << 11)) != 0;
}
static inline bool syscall_msr_values_ok(u64 star, u64 lstar){
    return star != 0 && lstar != 0;
}
static inline bool syscall_msr_ok(u32 leaf1_edx, u32 leaf80000001_edx,
                                  u64 star, u64 lstar){
    return syscall_msr_gate_ok(leaf1_edx, leaf80000001_edx) &&
           syscall_msr_values_ok(star, lstar);
}
bool syscall_msr_init(void);
#endif
