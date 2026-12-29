/* pmulhrsw_face.c - s228 claim. */
#include "pmulhrsw_face.h"
#ifndef LONGOS_PMULHRSW_FACE_HOST_TEST
#include "serial.h"
bool pmulhrsw_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!pmulhrsw_face_gate(leaf1_ecx)) return false;
    u64 buf[2] __attribute__((aligned(16))) = {0, 0};
    u64 save0[2] __attribute__((aligned(16)));
    u64 save1[2] __attribute__((aligned(16)));
    u16 in0[8] __attribute__((aligned(16))) = {16384,8192,0xC000,32767,1000,0xFC18,0,16384};
    u16 in1[8] __attribute__((aligned(16))) = {16384,16384,16384,32767,1000,1000,12345,0xC000};
    __asm__ volatile(
        "movdqu %%xmm0, %1\n\t"
        "movdqu %%xmm1, %2\n\t"
        "movdqu %3, %%xmm0\n\t"
        "movdqu %4, %%xmm1\n\t"
        "pmulhrsw %%xmm1, %%xmm0\n\t"
        "movdqu %%xmm0, %0\n\t"
        "movdqu %1, %%xmm0\n\t"
        "movdqu %2, %%xmm1"
        : "=m"(buf), "=m"(save0), "=m"(save1) : "m"(in0), "m"(in1) : "memory");
    serial_text("[PMULHRSW-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" lo="); serial_hex64(buf[0]);
    bool ok = pmulhrsw_face_ok(max_leaf, leaf1_ecx, buf[0], buf[1]);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
