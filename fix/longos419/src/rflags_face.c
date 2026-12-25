/* rflags_face.c - s174 RFLAGS claim. */
#include "rflags_face.h"
#ifndef LONGOS_RFLAGS_FACE_HOST_TEST
#include "serial.h"
bool rflags_face_init(void){
    u64 f;
    __asm__ volatile("pushfq; popq %0" : "=r"(f));
    serial_text("[RFLAGS-FACE] flags="); serial_hex64(f);
    serial_text(" if="); serial_hex32((u32)((f >> 9) & 1u));
    bool ok = rflags_face_ok(f);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
