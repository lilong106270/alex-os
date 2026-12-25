/* monitor_face.c - s176 MONITOR/MWAIT claim. */
#include "monitor_face.h"
#ifndef LONGOS_MONITOR_FACE_HOST_TEST
#include "serial.h"
bool monitor_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 ecx1 = ecx;
    if(!monitor_face_gate_ok(ecx1)) return false;
    u32 eax5, ebx5, ecx5, edx5;
    __asm__ volatile("cpuid" : "=a"(eax5), "=b"(ebx5), "=c"(ecx5), "=d"(edx5) : "a"(5u));
    serial_text("[MONITOR-FACE] min="); serial_hex32(monitor_face_min(eax5));
    serial_text(" max="); serial_hex32(monitor_face_max(ebx5));
    serial_text(" ecx="); serial_hex32(ecx5);
    serial_text(" edx="); serial_hex32(edx5);
    bool ok = monitor_face_ok(ecx1, eax5, ebx5);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
