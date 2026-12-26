/* feat7d_face.c - s179 leaf7-EDX claim. */
#include "feat7d_face.h"
#ifndef LONGOS_FEAT7D_FACE_HOST_TEST
#include "serial.h"
bool feat7d_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    serial_text("[FEAT7D-FACE] edx="); serial_hex32(edx);
    serial_text(" spec="); serial_hex32(feat7d_face_spec_ctrl(edx) ? 1u : 0u);
    serial_text(" archcap="); serial_hex32(feat7d_face_arch_cap(edx) ? 1u : 0u);
    bool ok = feat7d_face_ok(max_leaf, edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
