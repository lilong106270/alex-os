/* topo_face.c - s175 topology claim. */
#include "topo_face.h"
#ifndef LONGOS_TOPO_FACE_HOST_TEST
#include "serial.h"
bool topo_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    serial_text("[TOPO-FACE] logical="); serial_hex32(topo_face_logical(ebx));
    serial_text(" clflush="); serial_hex32(topo_face_clflush(ebx));
    serial_text(" apicid="); serial_hex32(topo_face_apicid(ebx));
    bool ok = topo_face_ok(ebx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
