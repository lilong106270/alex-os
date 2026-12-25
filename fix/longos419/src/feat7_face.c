/* feat7_face.c - s176 CPUID leaf7 feature claim. */
#include "feat7_face.h"
#ifndef LONGOS_FEAT7_FACE_HOST_TEST
#include "serial.h"
bool feat7_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(!feat7_face_gate_ok(max_leaf)) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 ecx1 = ecx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    serial_text("[FEAT7-FACE] ebx="); serial_hex32(ebx);
    serial_text(" ecx1="); serial_hex32(ecx1);
    serial_text(" smep="); serial_hex32(feat7_face_smep(ebx) ? 1u : 0u);
    serial_text(" smap="); serial_hex32(feat7_face_smap(ebx) ? 1u : 0u);
    bool ok = feat7_face_ok(max_leaf, ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
