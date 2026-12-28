/* cache4_face.c - s212 claim. */
#include "cache4_face.h"
#ifndef LONGOS_CACHE4_FACE_HOST_TEST
#include "serial.h"
bool cache4_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 4u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(4u), "c"(4u));
    serial_text("[CACHE4-FACE] type="); serial_hex32(cache4_face_type(eax));
    serial_text(" level="); serial_hex32(cache4_face_level(eax));
    bool ok = cache4_face_ok(max_leaf, eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
