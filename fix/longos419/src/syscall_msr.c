/* syscall_msr.c - s172 STAR/LSTAR/CSTAR/SFMASK claim. */
#include "syscall_msr.h"
#ifndef LONGOS_SYSCALL_MSR_HOST_TEST
#include "serial.h"
static u64 syscall_msr_rd(u32 msr){
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
bool syscall_msr_init(void){
    u32 eax, ebx, ecx, edx1, edx8;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx1) : "a"(1u));
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx8) : "a"(0x80000001u));
    if(!syscall_msr_gate_ok(edx1, edx8)) return false;
    u64 star = syscall_msr_rd(0xC0000081u);
    u64 lstar = syscall_msr_rd(0xC0000082u);
    u64 cstar = syscall_msr_rd(0xC0000083u);
    u64 sfmask = syscall_msr_rd(0xC0000084u);
    serial_text("[SYSCALL-MSR] star="); serial_hex64(star);
    serial_text(" lstar="); serial_hex64(lstar);
    serial_text(" cstar="); serial_hex64(cstar);
    serial_text(" sfmask="); serial_hex64(sfmask);
    bool ok = syscall_msr_ok(edx1, edx8, star, lstar);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
