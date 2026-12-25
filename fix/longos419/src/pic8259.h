#ifndef LONGOS_PIC8259_H
#define LONGOS_PIC8259_H
#include "types.h"

/* s164 PIC 8259 claim: master 0x20/0x21, slave
   0xA0/0xA1. OCW3 0x0B selects ISR read, 0x0A
   restores IRR read. Chipset-resident face
   (q35/i440fx); the kernel interrupts on
   APIC/IOAPIC, so the PIC face is read-only
   here: IMR/ISR reads, never writes IMR or EOI.
   Floating 0xFF ISR (absent) stays silent.
   Clean implementation from the 8259 layout. */
#define PIC8259_M_CMD 0x20u
#define PIC8259_M_DATA 0x21u
#define PIC8259_S_CMD 0xA0u
#define PIC8259_S_DATA 0xA1u
static inline bool pic8259_present(u8 isr){
    return isr != 0xFFu;
}
static inline bool pic8259_face_ok(u8 isr_m, u8 isr_s){
    return pic8259_present(isr_m) &&
           pic8259_present(isr_s);
}
bool pic8259_init(void);
#endif
