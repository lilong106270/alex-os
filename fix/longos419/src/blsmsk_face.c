/* blsmsk_face.c - s224 claim. */
#include "blsmsk_face.h"
#ifndef LONGOS_BLSMSK_FACE_HOST_TEST
#include "serial.h"
bool blsmsk_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!blsmsk_face_gate(leaf7_ebx)) return false;
    u64 val;
    __asm__ volatile("blsmsk %1, %0"
                     : "=r"(val) : "r"(0x123456789ABCDEF0ull) : "cc");
    serial_text("[BLSMSK-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" val="); serial_hex64(val);
    bool ok = blsmsk_face_ok(max_leaf, leaf7_ebx, val);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
