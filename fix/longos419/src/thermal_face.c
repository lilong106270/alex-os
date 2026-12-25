/* thermal_face.c - s177 thermal/power claim. */
#include "thermal_face.h"
#ifndef LONGOS_THERMAL_FACE_HOST_TEST
#include "serial.h"
bool thermal_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 6u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(6u));
    serial_text("[THERMAL-FACE] eax="); serial_hex32(eax);
    serial_text(" ecx="); serial_hex32(ecx);
    serial_text(" dts="); serial_hex32(thermal_face_dts(eax) ? 1u : 0u);
    serial_text(" arat="); serial_hex32(thermal_face_arat(eax) ? 1u : 0u);
    bool ok = thermal_face_ok(max_leaf, eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
