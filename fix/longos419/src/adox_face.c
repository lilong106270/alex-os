/* adox_face.c - s221 claim. */
#include "adox_face.h"
#ifndef LONGOS_ADOX_FACE_HOST_TEST
#include "serial.h"
bool adox_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!adox_face_gate(leaf7_ebx)) return false;
    u64 val = 0xFFFFFFFFFFFFFFFFull, ovf;
    __asm__ volatile("xor %%eax, %%eax; adox %2, %0; seto %b1; movzbq %b1, %1"
                     : "+r"(val), "=&r"(ovf) : "r"(1ull) : "cc", "rax");
    serial_text("[ADOX-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" val="); serial_hex64(val);
    serial_text(" ovf="); serial_hex64(ovf);
    bool ok = adox_face_ok(max_leaf, leaf7_ebx, val, ovf);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
