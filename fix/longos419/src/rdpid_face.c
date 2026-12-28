/* rdpid_face.c - s215 claim. */
#include "rdpid_face.h"
#ifndef LONGOS_RDPID_FACE_HOST_TEST
#include "serial.h"
bool rdpid_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ecx = ecx;
    if(!rdpid_face_gate(leaf7_ecx)) return false;
    u64 val;
    __asm__ volatile("rdpid %0" : "=r"(val));
    serial_text("[RDPID-FACE] ecx="); serial_hex32(leaf7_ecx);
    serial_text(" val="); serial_hex64(val);
    bool ok = rdpid_face_ok(max_leaf, leaf7_ecx, val);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
