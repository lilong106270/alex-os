#ifndef LONGOS_THERMAL_FACE_H
#define LONGOS_THERMAL_FACE_H
#include "types.h"
/* s177 thermal/power claim: CPUID leaf6
   EAX DTS(bit0)/ARAT(bit2). Read-only
   cpuid, no MSR write. */
static inline bool thermal_face_dts(u32 eax){ return (eax & (1u << 0)) != 0; }
static inline bool thermal_face_arat(u32 eax){ return (eax & (1u << 2)) != 0; }
static inline bool thermal_face_ok(u32 max_leaf, u32 eax){
    return max_leaf >= 6u &&
           (thermal_face_dts(eax) || thermal_face_arat(eax));
}
bool thermal_face_init(void);
#endif
