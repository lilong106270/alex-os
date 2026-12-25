#ifndef LONGOS_ACPI_SMI_H
#define LONGOS_ACPI_SMI_H
#include "types.h"
/* s170 ACPI SMI claim: ich9 LPC 8086:2918
   or piix4 PM 8086:7113 config 0x40 PMBA,
   SMI_EN base+0x30, SMI_STS base+0x34
   (32-bit). s165 PM timer, s166 PM1,
   s167 GPE, s169 TCO; SMI face uncovered.
   Read-only: never writes SMI_EN or STS
   clear. No PMBA stays silent. */
#define ACPI_SMI_ICH9_LPC 0x2918u
#define ACPI_SMI_PIIX4_PM 0x7113u
static inline bool acpi_smi_id_match(u16 vendor, u16 device){
    return vendor == 0x8086u &&
           (device == ACPI_SMI_ICH9_LPC ||
            device == ACPI_SMI_PIIX4_PM);
}
static inline u16 acpi_smi_base(u32 pmba){
    return (u16)(pmba & 0xFFFEu);
}
static inline bool acpi_smi_enabled(u32 pmba){
    return (pmba & 0x01u) != 0 && acpi_smi_base(pmba) != 0;
}
static inline bool acpi_smi_regs_ok(u32 en, u32 sts){
    return !(en == 0xFFFFFFFFu && sts == 0xFFFFFFFFu);
}
static inline bool acpi_smi_face_ok(u32 pmba, u32 en, u32 sts){
    return acpi_smi_enabled(pmba) &&
           acpi_smi_regs_ok(en, sts);
}
bool acpi_smi_init(void);
#endif
