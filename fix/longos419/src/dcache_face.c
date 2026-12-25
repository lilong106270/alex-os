/* dcache_face.c - s177 deterministic-cache claim. */
#include "dcache_face.h"
#ifndef LONGOS_DCACHE_FACE_HOST_TEST
#include "serial.h"
bool dcache_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 4u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(4u), "c"(0u));
    serial_text("[DCACHE-FACE] type="); serial_hex32(dcache_face_type(eax));
    serial_text(" level="); serial_hex32(dcache_face_level(eax));
    serial_text(" line="); serial_hex32(dcache_face_line(ebx));
    serial_text(" ways="); serial_hex32(dcache_face_ways(ebx));
    serial_text(" sets="); serial_hex32(ecx + 1u);
    bool ok = dcache_face_ok(max_leaf, eax, ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
