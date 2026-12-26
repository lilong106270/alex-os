/* perfglobal_msr.c - s186 IA32 perf global MSR claim. */
#include "perfglobal_msr.h"
#ifndef LONGOS_PERFGLOBAL_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool perfglobal_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0x0Au) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x0Au), "c"(0u));
    u32 leaf0a_eax = eax;
    if(!perfglobal_msr_gate(leaf0a_eax)) return false;
    u64 fixed = rdmsr64(PERFGLOBAL_FIXED_MSR_ID);
    u64 status = rdmsr64(PERFGLOBAL_STATUS_MSR_ID);
    u64 ctrl = rdmsr64(PERFGLOBAL_CTRL_MSR_ID);
    serial_text("[PERFGLOBAL-MSR] fixed="); serial_hex64(fixed);
    serial_text(" status="); serial_hex64(status);
    serial_text(" ctrl="); serial_hex64(ctrl);
    bool ok = perfglobal_msr_ok(max_leaf, leaf0a_eax, fixed);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
