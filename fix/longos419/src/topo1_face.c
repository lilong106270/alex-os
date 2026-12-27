/* topo1_face.c - s210 claim (换面 after aperf untested). */
#include "topo1_face.h"
#ifndef LONGOS_TOPO1_FACE_HOST_TEST
#include "serial.h"
bool topo1_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xBu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xBu), "c"(1u));
    serial_text("[TOPO1-FACE] shift="); serial_hex32(topo1_face_shift(eax));
    serial_text(" logical="); serial_hex32(topo1_face_logical(ebx));
    serial_text(" level="); serial_hex32(topo1_face_level(ecx));
    bool ok = topo1_face_ok(max_leaf, eax, ebx, ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
