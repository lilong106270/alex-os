#ifndef LONGOS_WBINVD_FACE_H
#define LONGOS_WBINVD_FACE_H
#include "types.h"
/* s215 WBINVD claim (swap-in for rdpid-face, leaf7 ECX bit22 gate
   absent in guest): execute WBINVD, gated by CPUID max leaf >= 1
   (WBINVD is architectural since 486, privileged). */
static inline bool wbinvd_face_gate(u32 max_leaf){ return max_leaf >= 1u; }
static inline bool wbinvd_face_ok(u32 max_leaf){ return wbinvd_face_gate(max_leaf); }
bool wbinvd_face_init(void);
#endif
