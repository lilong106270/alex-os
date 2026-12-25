/* rdseed_face.c - s175 RDSEED claim. */
#include "rdseed_face.h"
#ifndef LONGOS_RDSEED_FACE_HOST_TEST
#include "serial.h"
bool rdseed_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    if(!rdseed_face_gate_ok(max_leaf, ebx)) return false;
    u64 val = 0;
    bool cf = false;
    for(int i = 0; i < 10 && !cf; i++){
        unsigned char c;
        __asm__ volatile("rdseed %0; setc %1" : "=r"(val), "=qm"(c));
        cf = c != 0;
    }
    serial_text("[RDSEED-FACE] val="); serial_hex64(val);
    serial_text(" cf="); serial_hex32(cf ? 1u : 0u);
    bool ok = rdseed_face_ok(max_leaf, ebx, cf);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
