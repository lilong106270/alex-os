#ifndef LONGOS_ADOX_FACE_H
#define LONGOS_ADOX_FACE_H
#include "types.h"
/* s221 ADOX claim: CPUID leaf7 sub0 EBX ADX bit19 gate, execute
   ADOX with OF clear on all-ones plus one, verify val/ovf. */
static inline bool adox_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 19)) != 0; }
static inline bool adox_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val, u64 ovf){
    return max_leaf >= 7u && adox_face_gate(leaf7_ebx) && val == 0u && ovf == 1u;
}
bool adox_face_init(void);
#endif
