#ifndef LONGOS_RDPID_FACE_H
#define LONGOS_RDPID_FACE_H
#include "types.h"
/* s215 RDPID claim: CPUID leaf7 sub0 ECX bit22 gate, execute RDPID
   (reads IA32_TSC_AUX, the per-CPU index cached by sched). Read-only. */
static inline bool rdpid_face_gate(u32 leaf7_ecx){ return (leaf7_ecx & (1u << 22)) != 0; }
static inline bool rdpid_face_ok(u32 max_leaf, u32 leaf7_ecx, u64 val){
    return max_leaf >= 7u && rdpid_face_gate(leaf7_ecx) && val < 8u;
}
bool rdpid_face_init(void);
#endif
