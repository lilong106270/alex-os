/* feat1d_face.c - s182 leaf1-EDX claim. */
#include "feat1d_face.h"
#ifndef LONGOS_FEAT1D_FACE_HOST_TEST
#include "serial.h"
bool feat1d_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    serial_text("[FEAT1D-FACE] edx="); serial_hex32(edx);
    serial_text(" fpu="); serial_hex32(feat1d_face_fpu(edx) ? 1u : 0u);
    serial_text(" tsc="); serial_hex32(feat1d_face_tsc(edx) ? 1u : 0u);
    serial_text(" msr="); serial_hex32(feat1d_face_msr(edx) ? 1u : 0u);
    serial_text(" apic="); serial_hex32(feat1d_face_apic(edx) ? 1u : 0u);
    serial_text(" sse="); serial_hex32(feat1d_face_sse(edx) ? 1u : 0u);
    serial_text(" sse2="); serial_hex32(feat1d_face_sse2(edx) ? 1u : 0u);
    bool ok = feat1d_face_ok(max_leaf, edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
