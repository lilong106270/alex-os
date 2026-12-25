/* dr_face.c - s171 DR6/DR7 claim. */
#include "dr_face.h"
#ifndef LONGOS_DR_FACE_HOST_TEST
#include "serial.h"
bool dr_face_init(void){
    u64 dr6, dr7;
    __asm__ volatile("mov %%dr6,%0" : "=r"(dr6));
    __asm__ volatile("mov %%dr7,%0" : "=r"(dr7));
    serial_text("[DR-FACE] dr6="); serial_hex64(dr6);
    serial_text(" dr7="); serial_hex64(dr7);
    bool ok = dr_face_ok(dr6, dr7);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
