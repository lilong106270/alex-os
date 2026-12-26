/* miscenable_face.c - s179 IA32_MISC_ENABLE claim. */
#include "miscenable_face.h"
#ifndef LONGOS_MISCENABLE_FACE_HOST_TEST
#include "serial.h"
bool miscenable_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 leaf1_edx = edx;
    if(!miscenable_face_gate(leaf1_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MISCENABLE_FACE_MSR));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[MISCENABLE-FACE] v="); serial_hex64(v);
    bool ok = miscenable_face_ok(leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
