/* rorx_face.c - s224 claim. */
#include "rorx_face.h"
#ifndef LONGOS_RORX_FACE_HOST_TEST
#include "serial.h"
bool rorx_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!rorx_face_gate(leaf7_ebx)) return false;
    u64 val;
    __asm__ volatile("rorx $12, %1, %0"
                     : "=r"(val) : "r"(0x123456789ABCDEF0ull) : "cc");
    serial_text("[RORX-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" val="); serial_hex64(val);
    bool ok = rorx_face_ok(max_leaf, leaf7_ebx, val);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
