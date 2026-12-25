/* perfmon_face.c - s178 arch-perfmon claim. */
#include "perfmon_face.h"
#ifndef LONGOS_PERFMON_FACE_HOST_TEST
#include "serial.h"
bool perfmon_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xAu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xAu));
    serial_text("[PERFMON-FACE] ver="); serial_hex32(perfmon_face_version(eax));
    serial_text(" counters="); serial_hex32(perfmon_face_counters(eax));
    serial_text(" width="); serial_hex32(perfmon_face_width(eax));
    serial_text(" fixed="); serial_hex32(perfmon_face_fixed(edx));
    bool ok = perfmon_face_ok(max_leaf, eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
