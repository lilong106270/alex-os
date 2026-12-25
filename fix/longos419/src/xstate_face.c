/* xstate_face.c - s178 xstate claim. */
#include "xstate_face.h"
#ifndef LONGOS_XSTATE_FACE_HOST_TEST
#include "serial.h"
bool xstate_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0xDu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 leaf1_ecx = ecx;
    if(!xstate_face_gate(leaf1_ecx)) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xDu), "c"(1u));
    serial_text("[XSTATE-FACE] eax="); serial_hex32(eax);
    serial_text(" ebx="); serial_hex32(ebx);
    serial_text(" xsaveopt="); serial_hex32(xstate_face_xsaveopt(eax) ? 1u : 0u);
    serial_text(" xsaves="); serial_hex32(xstate_face_xsaves(eax) ? 1u : 0u);
    bool ok = xstate_face_ok(max_leaf, leaf1_ecx, eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
