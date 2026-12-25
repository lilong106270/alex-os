/* cache_face.c - s175 cache-geometry claim. */
#include "cache_face.h"
#ifndef LONGOS_CACHE_FACE_HOST_TEST
#include "serial.h"
bool cache_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000006u) return false;
    u32 l1_ecx, l1_edx, l2_ecx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(l1_ecx), "=d"(l1_edx) : "a"(0x80000005u));
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(l2_ecx), "=d"(edx) : "a"(0x80000006u));
    serial_text("[CACHE-FACE] l1d="); serial_hex32(cache_face_l1d_kb(l1_ecx));
    serial_text(" l1i="); serial_hex32(cache_face_l1i_kb(l1_edx));
    serial_text(" l2="); serial_hex32(cache_face_l2_kb(l2_ecx));
    bool ok = cache_face_ok(max_ext, l1_ecx, l1_edx, l2_ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
