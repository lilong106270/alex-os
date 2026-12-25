/* mtrr_pat.c - s169 MTRR/PAT MSR claim. */
#include "mtrr_pat.h"
#ifndef LONGOS_MTRR_PAT_HOST_TEST
#include "serial.h"
static u32 cpuid_edx(u32 leaf){
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(0));
    (void)a; (void)b; (void)c;
    return d;
}
static u64 rdmsr64(u32 msr){
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
bool mtrr_pat_init(void){
    u32 edx = cpuid_edx(1);
    if(!mtrr_pat_supported(edx)) return false;
    u64 cap = rdmsr64(MTRR_PAT_MTRRCAP);
    u64 pat = rdmsr64(MTRR_PAT_PAT);
    serial_text("[MTRR-PAT] cap="); serial_hex64(cap);
    serial_text(" pat="); serial_hex64(pat);
    serial_text(mtrr_pat_face_ok(edx, cap, pat) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return mtrr_pat_face_ok(edx, cap, pat);
}
#endif
