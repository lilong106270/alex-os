#ifndef LONGOS_XSAVE_FACE_H
#define LONGOS_XSAVE_FACE_H
#include "types.h"
/* s172 XSAVE claim: CPUID leaf1 ECX XSAVE
   bit26, leaf 0xD sub0 EAX XCR0 valid
   bits, xgetbv(0) XCR0. Claim face
   uncovered. Mechanism correction
   (rig 9/11 diag): kernel CR4.OSXSAVE
   unset (cr4=668) so CPUID OSXSAVE bit27
   reads 0 and xgetbv would #UD; driver
   sets CR4.OSXSAVE, reads XCR0, restores
   CR4. Never writes XCR0. */
static inline bool xsave_face_gate_ok(u32 leaf1_ecx){
    return (leaf1_ecx & (1u << 26)) != 0;
}
static inline bool xsave_face_osxsave_ok(u32 leaf1_ecx){
    return (leaf1_ecx & (1u << 27)) != 0;
}
static inline bool xsave_face_xcr0_ok(u32 valid_lo, u64 xcr0){
    return (valid_lo & 0x3u) == 0x3u &&
           (xcr0 & 1ull) != 0 &&
           (xcr0 & ~(u64)valid_lo) == 0;
}
static inline bool xsave_face_ok(u32 leaf1_ecx, u32 valid_lo, u64 xcr0){
    return xsave_face_gate_ok(leaf1_ecx) &&
           xsave_face_xcr0_ok(valid_lo, xcr0);
}
bool xsave_face_init(void);
#endif
