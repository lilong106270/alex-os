/* movbe_face.c - s219 claim. */
#include "movbe_face.h"
#ifndef LONGOS_MOVBE_FACE_HOST_TEST
#include "serial.h"
bool movbe_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!movbe_face_gate(leaf1_ecx)) return false;
    static const u8 buf[8] = {0x01,0x23,0x45,0x67,0x89,0xAB,0xCD,0xEF};
    u64 val;
    __asm__ volatile("movbe (%1), %0" : "=r"(val) : "r"(buf));
    serial_text("[MOVBE-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" val="); serial_hex64(val);
    bool ok = movbe_face_ok(max_leaf, leaf1_ecx, val);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
