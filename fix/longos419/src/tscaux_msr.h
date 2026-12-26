#ifndef LONGOS_TSCAUX_MSR_H
#define LONGOS_TSCAUX_MSR_H
#include "types.h"
/* s183 IA32_TSC_AUX claim: MSR 0xC0000103 per-CPU index,
   gated by CPUID leaf 0x80000001 EDX RDTSCP bit27.
   sched writes the index internally; claim face uncovered
   (s170 tsc_face precedent). Read-only rdmsr. */
#define TSCAUX_MSR_ID 0xC0000103u
static inline bool tscaux_msr_gate(u32 ext_edx){ return (ext_edx & (1u << 27)) != 0; }
static inline bool tscaux_msr_index_ok(u64 v){ return v < 64u; }
static inline bool tscaux_msr_ok(u32 max_ext, u32 ext_edx, u64 v){
    return max_ext >= 0x80000001u && tscaux_msr_gate(ext_edx) &&
           tscaux_msr_index_ok(v);
}
bool tscaux_msr_init(void);
#endif
