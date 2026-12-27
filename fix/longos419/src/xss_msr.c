/* xss_msr.c - s209 claim. */
#include "xss_msr.h"
#ifndef LONGOS_XSS_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool xss_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xDu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xDu), "c"(1u));
    u32 leaf0d1_eax = eax;
    if(!xss_msr_gate(leaf0d1_eax)) return false;
    u64 v = rdmsr64(XSS_MSR_ID);
    serial_text("[XSS-MSR] v="); serial_hex64(v);
    serial_text(" bits="); serial_hex32(xss_msr_bits(v));
    bool ok = xss_msr_ok(max_leaf, leaf0d1_eax, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
