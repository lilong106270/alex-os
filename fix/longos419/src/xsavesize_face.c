/* xsavesize_face.c - s179 xsave-size claim. */
#include "xsavesize_face.h"
#ifndef LONGOS_XSAVESIZE_FACE_HOST_TEST
#include "serial.h"
bool xsavesize_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xDu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 leaf1_ecx = ecx;
    if(!xsavesize_face_gate(leaf1_ecx)) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xDu), "c"(0u));
    serial_text("[XSAVESIZE-FACE] valid="); serial_hex32(xsavesize_face_valid(eax));
    serial_text(" enabled="); serial_hex32(xsavesize_face_enabled(ebx));
    serial_text(" max="); serial_hex32(xsavesize_face_max(ecx));
    bool ok = xsavesize_face_ok(max_leaf, leaf1_ecx, ebx, ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
