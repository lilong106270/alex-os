/* mulx_face.c - s221 claim. */
#include "mulx_face.h"
#ifndef LONGOS_MULX_FACE_HOST_TEST
#include "serial.h"
bool mulx_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!mulx_face_gate(leaf7_ebx)) return false;
    u64 hi, lo;
    __asm__ volatile("mulx %3, %1, %0"
                     : "=r"(hi), "=r"(lo) : "d"(0xFFFFFFFFFFFFFFFFull), "r"(2ull) : "cc");
    serial_text("[MULX-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" hi="); serial_hex64(hi);
    serial_text(" lo="); serial_hex64(lo);
    bool ok = mulx_face_ok(max_leaf, leaf7_ebx, hi, lo);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
