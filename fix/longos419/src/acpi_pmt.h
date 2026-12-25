#ifndef LONGOS_ACPI_PMT_H
#define LONGOS_ACPI_PMT_H
#include "types.h"

/* s165 ACPI PM timer claim: ich9 LPC (8086:2918)
   or piix4 PM (8086:7113) config 0x40 PMBA,
   timer at base+8, 24-bit 3.579545 MHz count.
   Chipset-resident face (q35/i440fx); acpi.c
   uses only the FADT PM1 power face, so the PM
   timer face is read-only here: count reads,
   never writes PM config. No PMBA stays silent.
   Clean implementation from the ACPI layout. */
#define ACPI_PMT_ICH9_LPC 0x2918u
#define ACPI_PMT_PIIX4_PM 0x7113u
static inline bool acpi_pmt_id_match(u16 vendor, u16 device){
    return vendor == 0x8086u &&
           (device == ACPI_PMT_ICH9_LPC ||
            device == ACPI_PMT_PIIX4_PM);
}
static inline u16 acpi_pmt_base(u32 pmba){
    return (u16)(pmba & 0xFFFEu);
}
static inline bool acpi_pmt_enabled(u32 pmba){
    return (pmba & 0x01u) != 0 && acpi_pmt_base(pmba) != 0;
}
static inline bool acpi_pmt_advancing(u32 a, u32 b){
    return (a & 0xFFFFFFu) != (b & 0xFFFFFFu);
}
static inline bool acpi_pmt_face_ok(u32 pmba, u32 a, u32 b){
    return acpi_pmt_enabled(pmba) &&
           acpi_pmt_advancing(a, b);
}
bool acpi_pmt_init(void);
#endif
