#ifndef A_H
#define A_H
#include "types.h"
#define MAXISO 24
typedef struct{u64 lapic,ioapic;u32 gsi_base,ioapic_count,iso_count;struct{u8 irq,r;u16 flags;u32 gsi;}iso[MAXISO];} acpi_info;
bool acpi_parse(void*,acpi_info*);bool acpi_poweroff(void);u32 irq_gsi(const acpi_info*,u8,u16*);
#endif

typedef struct { u64 address; u32 gsi_base; } acpi_ioapic_t;
u32 acpi_ioapic_count(void);
const acpi_ioapic_t *acpi_ioapic(u32 i);
u32 acpi_lapic_id(void);

/* O27: HPET from the ACPI HPET table */
bool hpet_present(void);
u64 hpet_address(void);
u32 hpet_period_fs(void);
