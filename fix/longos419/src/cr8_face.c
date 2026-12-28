/* cr8_face.c - s213 claim. */
#include "cr8_face.h"
#ifndef LONGOS_CR8_FACE_HOST_TEST
#include "serial.h"
bool cr8_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    u64 cr8;
    __asm__ volatile("mov %%cr8,%0" : "=r"(cr8));
    serial_text("[CR8-FACE] cr8="); serial_hex64(cr8);
    serial_text(" tpr="); serial_hex32(cr8_face_tpr(cr8));
    bool ok = cr8_face_ok(max_leaf, cr8);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
