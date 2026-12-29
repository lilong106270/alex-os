/* pmaddubsw_face.c - s229 claim. */
#include "pmaddubsw_face.h"
#ifndef LONGOS_PMADDUBSW_FACE_HOST_TEST
#include "serial.h"
bool pmaddubsw_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!pmaddubsw_face_gate(leaf1_ecx)) return false;
    u64 buf[2] __attribute__((aligned(16))) = {0, 0};
    u64 save0[2] __attribute__((aligned(16)));
    u64 save1[2] __attribute__((aligned(16)));
    u8 in0[16] __attribute__((aligned(16))) = {10,20,30,40,50,60,70,80,90,100,110,120,130,140,150,160};
    u8 in1[16] __attribute__((aligned(16))) = {1,0xFE,3,0xFC,5,0xFA,7,0xF8,9,0xF6,11,0xF4,13,0xF2,15,0xF0};
    __asm__ volatile(
        "movdqu %%xmm0, %1\n\t"
        "movdqu %%xmm1, %2\n\t"
        "movdqu %3, %%xmm0\n\t"
        "movdqu %4, %%xmm1\n\t"
        "pmaddubsw %%xmm1, %%xmm0\n\t"
        "movdqu %%xmm0, %0\n\t"
        "movdqu %1, %%xmm0\n\t"
        "movdqu %2, %%xmm1"
        : "=m"(buf), "=m"(save0), "=m"(save1) : "m"(in0), "m"(in1) : "memory");
    serial_text("[PMADDUBSW-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" lo="); serial_hex64(buf[0]);
    bool ok = pmaddubsw_face_ok(max_leaf, leaf1_ecx, buf[0], buf[1]);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
