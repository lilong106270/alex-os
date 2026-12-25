/* cachedesc_face.c - s178 cache-descriptor claim. */
#include "cachedesc_face.h"
#ifndef LONGOS_CACHEDESC_FACE_HOST_TEST
#include "serial.h"
bool cachedesc_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 2u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(2u));
    serial_text("[CACHEDESC-FACE] iters="); serial_hex32(cachedesc_face_iters(eax));
    serial_text(" eax="); serial_hex32(eax);
    serial_text(" ebx="); serial_hex32(ebx);
    serial_text(" ecx="); serial_hex32(ecx);
    serial_text(" edx="); serial_hex32(edx);
    bool ok = cachedesc_face_ok(max_leaf, eax, ebx, ecx, edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
