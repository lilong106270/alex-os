/* popcnt_face.c - s217 claim. */
#include "popcnt_face.h"
#ifndef LONGOS_POPCNT_FACE_HOST_TEST
#include "serial.h"
bool popcnt_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!popcnt_face_gate(leaf1_ecx)) return false;
    u64 count;
    __asm__ volatile("popcnt %1, %0" : "=r"(count) : "r"(0xF0F0F0F0F0F0F0F0ull));
    serial_text("[POPCNT-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" count="); serial_hex64(count);
    bool ok = popcnt_face_ok(max_leaf, leaf1_ecx, count);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
