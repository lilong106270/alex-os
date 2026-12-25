/* tsc_face.c - s170 TSC claim. */
#include "tsc_face.h"
#ifndef LONGOS_TSC_FACE_HOST_TEST
#include "serial.h"
static u32 cpuid_edx(u32 leaf){
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(0));
    (void)a; (void)b; (void)c;
    return d;
}
static u32 cpuid_max_ext(void){
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(0x80000000u), "c"(0));
    (void)b; (void)c; (void)d;
    return a;
}
static u64 rdtsc64(void){
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}
bool tsc_face_init(void){
    u32 edx = cpuid_edx(1);
    if(!tsc_face_supported(edx)) return false;
    u32 inv = 0;
    if(cpuid_max_ext() >= 0x80000007u)
        inv = tsc_face_invariant(cpuid_edx(0x80000007u)) ? 1 : 0;
    u64 t1 = rdtsc64();
    for(volatile u32 i = 0; i < 100000; i++){ }
    u64 t2 = rdtsc64();
    serial_text("[TSC-FACE] inv="); serial_hex32(inv);
    serial_text(" t1="); serial_hex64(t1);
    serial_text(" t2="); serial_hex64(t2);
    serial_text(tsc_face_ok(edx, t1, t2) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return tsc_face_ok(edx, t1, t2);
}
#endif
