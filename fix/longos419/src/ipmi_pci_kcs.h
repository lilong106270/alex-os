#ifndef LONGOS_IPMI_PCI_KCS_H
#define LONGOS_IPMI_PCI_KCS_H
#include "types.h"

/* s146 PCI IPMI KCS host interface. PCI class 0C/07
   (serial bus / IPMI), prog-if 1 = KCS (0 = SMIC,
   2 = BT). BAR0 is the KCS register window: data at
   +0, status/command at +1, same control codes and
   status bits as the s140 ISA KCS (ipmi_kcs.h).
   Clean implementation. */
#define IPMI_PCI_CLASS    0x0Cu
#define IPMI_PCI_SUBCLASS 0x07u
#define IPMI_PCI_PROG_KCS 0x01u
#define IPMI_PCI_KCS_DATA_OFF   0u
#define IPMI_PCI_KCS_STATUS_OFF 1u

static inline bool ipmi_pci_kcs_match(u8 class_code, u8 subclass,
                                      u8 prog_if){
    return class_code == IPMI_PCI_CLASS &&
           subclass == IPMI_PCI_SUBCLASS &&
           prog_if == IPMI_PCI_PROG_KCS;
}
bool ipmi_pci_kcs_init(void);
#endif
