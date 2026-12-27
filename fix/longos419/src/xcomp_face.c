/* xcomp_face.c - s210 claim (换面 after mperf #GP). */
#include "xcomp_face.h"
#ifndef LONGOS_XCOMP_FACE_HOST_TEST
#include "serial.h"
bool xcomp_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xDu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!xcomp_face_gate(leaf1_ecx)) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xDu), "c"(0u));
    u32 sub0_eax = eax;
    if(!xcomp_face_valid(sub0_eax)) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xDu), "c"(2u));
    u32 size = eax, offset = ebx;
    serial_text("[XCOMP-FACE] size="); serial_hex32(size);
    serial_text(" offset="); serial_hex32(offset);
    serial_text(" valid="); serial_hex32(sub0_eax);
    bool ok = xcomp_face_ok(max_leaf, leaf1_ecx, sub0_eax, size, offset);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
