/* lfence_face.c - s215 claim. */
#include "lfence_face.h"
#ifndef LONGOS_LFENCE_FACE_HOST_TEST
#include "serial.h"
bool lfence_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!lfence_face_gate(leaf1_edx)) return false;
    __asm__ volatile("lfence" ::: "memory");
    serial_text("[LFENCE-FACE] edx="); serial_hex32(leaf1_edx);
    serial_text(" lfence="); serial_hex32(lfence_face_gate(leaf1_edx) ? 1u : 0u);
    bool ok = lfence_face_ok(max_leaf, leaf1_edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
