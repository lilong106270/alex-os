/* prefetchw_face.c - s220 claim. */
#include "prefetchw_face.h"
#ifndef LONGOS_PREFETCHW_FACE_HOST_TEST
#include "serial.h"
bool prefetchw_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
    u32 ext_ecx = ecx;
    if(!prefetchw_face_gate(ext_ecx)) return false;
    static volatile u8 line[64];
    __asm__ volatile("prefetchw (%0)" :: "r"(line));
    serial_text("[PREFETCHW-FACE] ecx="); serial_hex32(ext_ecx);
    serial_text(" prefetchw="); serial_hex32(1u);
    bool ok = prefetchw_face_ok(max_ext, ext_ecx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
