#ifndef LONGOS_ACPI_PM1_H
#define LONGOS_ACPI_PM1_H
#include "types.h"

/* s166 ACPI PM1 claim: ich9 LPC (8086:2918)
   or piix4 PM (8086:7113) config 0x40 PMBA,
   PM1a_STS at base+0, PM1a_EN at base+2,
   PM1a_CNT at base+4 (all 16-bit). Chipset-
   resident face (q35/i440fx); acpi.c writes
   PM1_CNT only for poweroff and s165 reads
   only the PM timer, so this claim is
   read-only: STS/EN/CNT reads, never writes
   (no STS clear, no EN/CNT change). No PMBA
   stays silent. Clean implementation from
   the ACPI PM1 layout. */
#define ACPI_PM1_ICH9_LPC 0x2918u
#define ACPI_PM1_PIIX4_PM 0x7113u
#define ACPI_PM1_STS_MASK 0xC721u
#define ACPI_PM1_EN_MASK  0x4721u
#define ACPI_PM1_CNT_MASK 0x3C07u
static inline bool acpi_pm1_id_match(u16 vendor, u16 device){
    return vendor == 0x8086u &&
           (device == ACPI_PM1_ICH9_LPC ||
            device == ACPI_PM1_PIIX4_PM);
}
static inline u16 acpi_pm1_base(u32 pmba){
    return (u16)(pmba & 0xFFFEu);
}
static inline bool acpi_pm1_enabled(u32 pmba){
    return (pmba & 0x01u) != 0 && acpi_pm1_base(pmba) != 0;
}
static inline bool acpi_pm1_regs_ok(u16 sts, u16 en, u16 cnt){
    return sts != 0xFFFFu && en != 0xFFFFu &&
           cnt != 0xFFFFu &&
           (sts & (u16)~ACPI_PM1_STS_MASK) == 0 &&
           (en & (u16)~ACPI_PM1_EN_MASK) == 0 &&
           (cnt & (u16)~ACPI_PM1_CNT_MASK) == 0;
}
static inline bool acpi_pm1_face_ok(u32 pmba, u16 sts,
                                    u16 en, u16 cnt){
    return acpi_pm1_enabled(pmba) &&
           acpi_pm1_regs_ok(sts, en, cnt);
}
bool acpi_pm1_init(void);
#endif
