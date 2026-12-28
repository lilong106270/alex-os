/* lzcnt_face.c - s218 claim. */
#include "lzcnt_face.h"
#ifndef LONGOS_LZCNT_FACE_HOST_TEST
#include "serial.h"
bool lzcnt_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
    u32 ext_ecx = ecx;
    if(!lzcnt_face_gate(ext_ecx)) return false;
    u64 count;
    __asm__ volatile("lzcnt %1, %0" : "=r"(count) : "r"(0x0001000000000000ull));
    serial_text("[LZCNT-FACE] ecx="); serial_hex32(ext_ecx);
    serial_text(" count="); serial_hex64(count);
    bool ok = lzcnt_face_ok(max_ext, ext_ecx, count);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
