/* clflush_face.c - s214 claim. */
#include "clflush_face.h"
#ifndef LONGOS_CLFLUSH_FACE_HOST_TEST
#include "serial.h"
static volatile u8 clflush_face_line[64];
bool clflush_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!clflush_face_gate(leaf1_edx)) return false;
    clflush_face_line[0] = 0xA5u;
    __asm__ volatile("clflush %0" :: "m"(clflush_face_line[0]) : "memory");
    __asm__ volatile("sfence" ::: "memory");
    serial_text("[CLFLUSH-FACE] edx="); serial_hex32(leaf1_edx);
    serial_text(" clflush="); serial_hex32(clflush_face_gate(leaf1_edx) ? 1u : 0u);
    bool ok = clflush_face_ok(max_leaf, leaf1_edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
