/* extecx_face.c - s180 extended-ECX claim. */
#include "extecx_face.h"
#ifndef LONGOS_EXTECX_FACE_HOST_TEST
#include "serial.h"
bool extecx_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u));
    serial_text("[EXTECX-FACE] ecx="); serial_hex32(ecx);
    serial_text(" lahf="); serial_hex32(extecx_face_lahf(ecx) ? 1u : 0u);
    serial_text(" lzcnt="); serial_hex32(extecx_face_lzcnt(ecx) ? 1u : 0u);
    serial_text(" prefetchw="); serial_hex32(extecx_face_prefetchw(ecx) ? 1u : 0u);
    bool ok = extecx_face_ok(max_ext, ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
