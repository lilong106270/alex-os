/* feat1c_face.c - s181 leaf1-ECX claim. */
#include "feat1c_face.h"
#ifndef LONGOS_FEAT1C_FACE_HOST_TEST
#include "serial.h"
bool feat1c_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    serial_text("[FEAT1C-FACE] ecx="); serial_hex32(ecx);
    serial_text(" sse3="); serial_hex32(feat1c_face_sse3(ecx) ? 1u : 0u);
    serial_text(" ssse3="); serial_hex32(feat1c_face_ssse3(ecx) ? 1u : 0u);
    serial_text(" sse41="); serial_hex32(feat1c_face_sse41(ecx) ? 1u : 0u);
    serial_text(" sse42="); serial_hex32(feat1c_face_sse42(ecx) ? 1u : 0u);
    serial_text(" popcnt="); serial_hex32(feat1c_face_popcnt(ecx) ? 1u : 0u);
    bool ok = feat1c_face_ok(max_leaf, ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
