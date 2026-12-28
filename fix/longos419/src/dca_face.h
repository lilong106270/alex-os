#ifndef LONGOS_DCA_FACE_H
#define LONGOS_DCA_FACE_H
#include "types.h"
/* s214 DCA claim: CPUID leaf9 EAX bit0 (DCA_CAP), gated by
   max leaf >= 9. Read-only cpuid. */
static inline u32 dca_face_cap(u32 leaf9_eax){ return leaf9_eax & 1u; }
static inline bool dca_face_ok(u32 max_leaf, u32 leaf9_eax){
    return max_leaf >= 9u && leaf9_eax <= 1u;
}
bool dca_face_init(void);
#endif
