#ifndef LONGOS_ACPI_TCO_H
#define LONGOS_ACPI_TCO_H
#include "types.h"
/* s169 ACPI TCO watchdog claim: ich9 LPC
   8086:2918 or piix4 PM 8086:7113 config
   0x40 PMBA, TCO_RLD base+0x60 (16-bit),
   TCO1_STS base+0x64, TCO1_CNT base+0x68,
   TCO_TMR base+0x72 (8-bit). s165 PM
   timer, s166 PM1, s167 GPE; TCO face
   uncovered. Read-only: never writes RLD
   reload, STS clear or CNT. No PMBA
   stays silent. */
#define ACPI_TCO_ICH9_LPC 0x2918u
#define ACPI_TCO_PIIX4_PM 0x7113u
static inline bool acpi_tco_id_match(u16 vendor, u16 device){
    return vendor == 0x8086u &&
           (device == ACPI_TCO_ICH9_LPC ||
            device == ACPI_TCO_PIIX4_PM);
}
static inline u16 acpi_tco_base(u32 pmba){
    return (u16)(pmba & 0xFFFEu);
}
static inline bool acpi_tco_enabled(u32 pmba){
    return (pmba & 0x01u) != 0 && acpi_tco_base(pmba) != 0;
}
static inline bool acpi_tco_regs_ok(u16 rld, u16 sts, u16 cnt, u8 tmr){
    return !(rld == 0xFFFFu && sts == 0xFFFFu &&
             cnt == 0xFFFFu && tmr == 0xFFu);
}
static inline bool acpi_tco_face_ok(u32 pmba, u16 rld, u16 sts,
                                    u16 cnt, u8 tmr){
    return acpi_tco_enabled(pmba) &&
           acpi_tco_regs_ok(rld, sts, cnt, tmr);
}
bool acpi_tco_init(void);
#endif
