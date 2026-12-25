/* seg_face.c - s173 segment selector/TR claim. */
#include "seg_face.h"
#ifndef LONGOS_SEG_FACE_HOST_TEST
#include "serial.h"
bool seg_face_init(void){
    u32 cs, ss, ds, es, fs, gs, tr, ldtr;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    __asm__ volatile("mov %%ss,%0" : "=r"(ss));
    __asm__ volatile("mov %%ds,%0" : "=r"(ds));
    __asm__ volatile("mov %%es,%0" : "=r"(es));
    __asm__ volatile("mov %%fs,%0" : "=r"(fs));
    __asm__ volatile("mov %%gs,%0" : "=r"(gs));
    __asm__ volatile("str %0" : "=r"(tr));
    __asm__ volatile("sldt %0" : "=r"(ldtr));
    serial_text("[SEG-FACE] cs="); serial_hex32(cs);
    serial_text(" ss="); serial_hex32(ss);
    serial_text(" ds="); serial_hex32(ds);
    serial_text(" es="); serial_hex32(es);
    serial_text(" fs="); serial_hex32(fs);
    serial_text(" gs="); serial_hex32(gs);
    serial_text(" tr="); serial_hex32(tr);
    serial_text(" ldtr="); serial_hex32(ldtr);
    bool ok = seg_face_ok(cs, ss, tr);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
