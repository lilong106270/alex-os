/* p5mc_msr.c - s202 IA32_P5_MC_ADDR/TYPE claim. */
#include "p5mc_msr.h"
#ifndef LONGOS_P5MC_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool p5mc_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!p5mc_msr_gate(leaf1_edx)) return false;
    u64 addr = rdmsr64(P5MC_ADDR_MSR_ID);
    u64 type = rdmsr64(P5MC_TYPE_MSR_ID);
    serial_text("[P5MC-MSR] addr="); serial_hex64(addr);
    serial_text(" type="); serial_hex64(type);
    serial_text(" type0="); serial_hex32(p5mc_msr_type(type));
    bool ok = p5mc_msr_ok(max_leaf, leaf1_edx, addr, type);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
