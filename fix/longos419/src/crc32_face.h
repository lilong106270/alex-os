#ifndef LONGOS_CRC32_FACE_H
#define LONGOS_CRC32_FACE_H
#include "types.h"
/* s218 CRC32 claim: CPUID leaf1 ECX SSE4.2 bit20 gate, execute CRC32
   (Castagnoli) byte-wise over "123456789" and verify the standard
   check value. Software IEEE crc32 in img.c/gpt.c is a different poly. */
static inline bool crc32_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 20)) != 0; }
static inline bool crc32_face_ok(u32 max_leaf, u32 leaf1_ecx, u32 crc){
    return max_leaf >= 1u && crc32_face_gate(leaf1_ecx) && crc == 0xE3069283u;
}
bool crc32_face_init(void);
#endif
