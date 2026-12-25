/* cr_face.c - s170 control-register claim. */
#include "cr_face.h"
#ifndef LONGOS_CR_FACE_HOST_TEST
#include "serial.h"
bool cr_face_init(void){
    u64 cr0, cr4;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    serial_text("[CR-FACE] cr0="); serial_hex64(cr0);
    serial_text(" cr4="); serial_hex64(cr4);
    serial_text(cr_face_ok(cr0, cr4) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return cr_face_ok(cr0, cr4);
}
#endif
