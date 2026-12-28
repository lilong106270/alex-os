/* wbinvd_face.c - s215 claim. */
#include "wbinvd_face.h"
#ifndef LONGOS_WBINVD_FACE_HOST_TEST
#include "serial.h"
bool wbinvd_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(!wbinvd_face_gate(max_leaf)) return false;
    __asm__ volatile("wbinvd" ::: "memory");
    serial_text("[WBINVD-FACE] max="); serial_hex32(max_leaf);
    serial_text(" wbinvd="); serial_hex32(1u);
    bool ok = wbinvd_face_ok(max_leaf);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
