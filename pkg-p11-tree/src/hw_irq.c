#include "types.h"
#include "hw_irq.h"
#include "ioapic.h"
#include "pci.h"
#include "apic.h"

void hw_irq_init(void){
    /* Disable legacy PIC. */
    __asm__ volatile(
        "mov $0xff, %%al\n"
        "outb %%al, $0x21\n"
        "outb %%al, $0xa1\n"
        :::"al");

    ioapic_init();
    pci_init();
}

u8 hw_lapic_id(void){
    return apic_id();
}
