#ifndef LONGOS_ADDR_FACE_H
#define LONGOS_ADDR_FACE_H
#include "types.h"
/* s176 address-size claim: CPUID leaf
   0x80000008 EAX physical/virtual address
   widths. Read-only cpuid. */
static inline u32 addr_face_phys(u32 eax){ return eax & 0xFFu; }
static inline u32 addr_face_virt(u32 eax){ return (eax >> 8) & 0xFFu; }
static inline bool addr_face_ok(u32 max_ext, u32 eax){
    return max_ext >= 0x80000008u &&
           addr_face_phys(eax) >= 32u &&
           addr_face_virt(eax) >= addr_face_phys(eax);
}
bool addr_face_init(void);
#endif
