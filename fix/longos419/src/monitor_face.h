#ifndef LONGOS_MONITOR_FACE_H
#define LONGOS_MONITOR_FACE_H
#include "types.h"
/* s176 MONITOR/MWAIT claim: CPUID leaf1
   ECX bit3 gate + leaf5 monitor line sizes.
   Read-only cpuid, MONITOR not executed. */
static inline bool monitor_face_gate_ok(u32 ecx1){
    return (ecx1 & (1u << 3)) != 0;
}
static inline u32 monitor_face_min(u32 eax5){ return eax5 & 0xFFFFu; }
static inline u32 monitor_face_max(u32 ebx5){ return ebx5 & 0xFFFFu; }
static inline bool monitor_face_ok(u32 ecx1, u32 eax5, u32 ebx5){
    return monitor_face_gate_ok(ecx1) &&
           monitor_face_min(eax5) > 0 &&
           monitor_face_max(ebx5) >= monitor_face_min(eax5);
}
bool monitor_face_init(void);
#endif
