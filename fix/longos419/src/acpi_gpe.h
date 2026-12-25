#ifndef LONGOS_ACPI_GPE_H
#define LONGOS_ACPI_GPE_H
#include "types.h"
/* s167 ACPI GPE0 claim: ich9 LPC 8086:2918
   or piix4 PM 8086:7113 config 0x40 PMBA,
   GPE0_STS base+0x20, GPE0_EN base+0x24
   (32-bit); +0x28 window printed for diag.
   s165 PM timer, s166 PM1; GPE face
   uncovered. Read-only: never writes STS
   clear or EN. No PMBA stays silent. */
#define ACPI_GPE_ICH9_LPC 0x2918u
#define ACPI_GPE_PIIX4_PM 0x7113u
static inline bool acpi_gpe_id_match(u16 vendor, u16 device){
    return vendor == 0x8086u &&
           (device == ACPI_GPE_ICH9_LPC ||
            device == ACPI_GPE_PIIX4_PM);
}
static inline u16 acpi_gpe_base(u32 pmba){
    return (u16)(pmba & 0xFFFEu);
}
static inline bool acpi_gpe_enabled(u32 pmba){
    return (pmba & 0x01u) != 0 && acpi_gpe_base(pmba) != 0;
}
static inline bool acpi_gpe_regs_ok(u32 sts, u32 en){
    return sts != 0xFFFFFFFFu && en != 0xFFFFFFFFu;
}
static inline bool acpi_gpe_face_ok(u32 pmba, u32 sts, u32 en){
    return acpi_gpe_enabled(pmba) && acpi_gpe_regs_ok(sts, en);
}
bool acpi_gpe_init(void);
#endif
