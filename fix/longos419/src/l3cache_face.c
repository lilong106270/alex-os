/* l3cache_face.c - s182 L3 cache claim. */
#include "l3cache_face.h"
#ifndef LONGOS_L3CACHE_FACE_HOST_TEST
#include "serial.h"
bool l3cache_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 4u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(4u), "c"(3u));
    serial_text("[L3CACHE-FACE] type="); serial_hex32(l3cache_face_type(eax));
    serial_text(" level="); serial_hex32(l3cache_face_level(eax));
    serial_text(" line="); serial_hex32(l3cache_face_line(ebx));
    serial_text(" ways="); serial_hex32(l3cache_face_ways(ebx));
    serial_text(" sets="); serial_hex32(l3cache_face_sets(ecx));
    bool ok = l3cache_face_ok(max_leaf, eax, ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
