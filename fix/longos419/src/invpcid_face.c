/* invpcid_face.c - s213 claim. */
#include "invpcid_face.h"
#ifndef LONGOS_INVPCID_FACE_HOST_TEST
#include "serial.h"
bool invpcid_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 7u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7u), "c"(0u));
    u32 leaf7_ebx = ebx;
    if(!invpcid_face_gate(leaf7_ebx)) return false;
    static const u64 desc[2] = {0, 0};
    u64 type = 2u;
    __asm__ volatile("invpcid %1, %0" :: "r"(type), "m"(desc) : "memory");
    serial_text("[INVPCID-FACE] ebx="); serial_hex32(leaf7_ebx);
    serial_text(" invpcid="); serial_hex32(invpcid_face_gate(leaf7_ebx) ? 1u : 0u);
    bool ok = invpcid_face_ok(max_leaf, leaf7_ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
