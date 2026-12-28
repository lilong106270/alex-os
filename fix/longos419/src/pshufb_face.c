/* pshufb_face.c - s225 claim. */
#include "pshufb_face.h"
#ifndef LONGOS_PSHUFB_FACE_HOST_TEST
#include "serial.h"
bool pshufb_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!pshufb_face_gate(leaf1_ecx)) return false;
    u64 buf[2] __attribute__((aligned(16))) = {0, 0};
    u64 save0[2] __attribute__((aligned(16)));
    u64 save1[2] __attribute__((aligned(16)));
    static const u8 src[16] __attribute__((aligned(16))) = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
    static const u8 ctrl[16] __attribute__((aligned(16))) = {15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0};
    __asm__ volatile(
        "movdqu %%xmm0, %1\n\t"
        "movdqu %%xmm1, %2\n\t"
        "movdqu %3, %%xmm0\n\t"
        "movdqu %4, %%xmm1\n\t"
        "pshufb %%xmm1, %%xmm0\n\t"
        "movdqu %%xmm0, %0\n\t"
        "movdqu %1, %%xmm0\n\t"
        "movdqu %2, %%xmm1"
        : "=m"(buf), "=m"(save0), "=m"(save1) : "m"(src), "m"(ctrl) : "memory");
    serial_text("[PSHUFB-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" lo="); serial_hex64(buf[0]);
    bool ok = pshufb_face_ok(max_leaf, leaf1_ecx, buf[0], buf[1]);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
