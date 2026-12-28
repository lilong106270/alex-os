/* dca_face.c - s214 claim. */
#include "dca_face.h"
#ifndef LONGOS_DCA_FACE_HOST_TEST
#include "serial.h"
bool dca_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 9u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(9u), "c"(0u));
    u32 leaf9_eax = eax;
    serial_text("[DCA-FACE] eax="); serial_hex32(leaf9_eax);
    serial_text(" cap="); serial_hex32(dca_face_cap(leaf9_eax));
    bool ok = dca_face_ok(max_leaf, leaf9_eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
