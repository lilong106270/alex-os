/* clflushopt_face.c - s213 claim. */
#include "clflushopt_face.h"
#ifndef LONGOS_CLFLUSHOPT_FACE_HOST_TEST
#include "serial.h"
static volatile u8 clflushopt_face_line[64];
bool clflushopt_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!clflushopt_face_gate(leaf7_ebx)) return false;
    clflushopt_face_line[0] = 0x5Au;
    __asm__ volatile("clflushopt %0" :: "m"(clflushopt_face_line[0]) : "memory");
    __asm__ volatile("sfence" ::: "memory");
    serial_text("[CLFLUSHOPT-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" clflushopt="); serial_hex32(clflushopt_face_gate(leaf7_ebx) ? 1u : 0u);
    bool ok = clflushopt_face_ok(max_leaf, leaf7_ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
