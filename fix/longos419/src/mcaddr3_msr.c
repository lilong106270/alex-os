/* mcaddr3_msr.c - s197 IA32_MC3_ADDR/MISC claim. */
#include "mcaddr3_msr.h"
#ifndef LONGOS_MCADDR3_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mcaddr3_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mcaddr3_msr_gate(leaf1_edx)) return false;
    u64 addr = rdmsr64(MCADDR3_ADDR_MSR_ID);
    u64 misc = rdmsr64(MCADDR3_MISC_MSR_ID);
    serial_text("[MCADDR3-MSR] addr="); serial_hex64(addr);
    serial_text(" misc="); serial_hex64(misc);
    serial_text(" valid="); serial_hex32(mcaddr3_msr_misc_valid(misc));
    bool ok = mcaddr3_msr_ok(max_leaf, leaf1_edx, addr, misc);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
