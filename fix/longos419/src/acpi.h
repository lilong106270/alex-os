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

/* Real-hardware probe (2026-11-26): AML bytecode tables recorded
 * during acpi_parse - index 0 is the DSDT (via the FADT), the rest
 * are SSDTs from the XSDT - so hwinfo can scan them for device
 * _HID strings (touchpad/controller identification). */
/* s100 P7: ACPI _PRT (PCI interrupt routing) table.
 * Entry: address = (device<<16)|function (function 0xFFFF = all),
 * pin 0..3 (INTA..INTD), source is either a GSI integer
 * (gsi_valid) or a link-device name (last NameSeg in source[]),
 * source_index selects among that link's _CRS interrupts. */
#define ACPI_PRT_MAX 128
typedef struct {
    u32 address;
    u8 pin;
    bool gsi_valid;
    u32 gsi;
    char source[5];
    u32 source_index;
} acpi_prt_entry_t;
u32 acpi_prt_count(void);
u32 acpi_prt_overflow(void);
const acpi_prt_entry_t *acpi_prt_entry(u32 i);
/* GSI for (device,function,pin) when the matching _PRT entry has
 * an integer source; -1 when absent or link-device sourced. */
int acpi_prt_gsi(u32 dev, u32 func, u32 pin);
/* Pure AML scanner (host-testable): append _PRT routing entries
 * found in one AML table; returns entries added. */
u32 acpi_prt_parse_aml(const u8 *aml, u32 len, acpi_prt_entry_t *out,
                       u32 max, u32 *overflow);
u32 acpi_aml_table_count(void);
/* s141 P7: generic XSDT table lookup by signature (ERST
   etc). Returns table pointer with checksum verified, or
   NULL when absent. Length via len_out when non-NULL. */
const u8 *acpi_find_table(const char sig4[4], u32 *len_out);
const u8 *acpi_aml_table(u32 i, u32 *len);
/* s109 P7: _PRT link-device _CRS resolution. A link device
 * (Device(LNKA){ Name(_CRS, Buffer{ IRQ descriptors }) }) maps
 * _PRT source names to IRQ numbers; acpi_prt_gsi now resolves
 * link sources through this table (source_index selects). */
#define ACPI_LINK_MAX 32
typedef struct { char name[5]; u32 irqs[8]; u32 irq_n; } acpi_link_t;
u32 acpi_link_count(void);
const acpi_link_t *acpi_link(u32 i);
/* pure: IRQ list from a _CRS resource-template byte stream */
u32 acpi_crs_irq_list(const u8 *res, u32 len, u32 *out, u32 max);
/* pure: scan AML for Device(){_CRS} link entries */
u32 acpi_link_parse_aml(const u8 *aml, u32 len, acpi_link_t *out,
                        u32 max, u32 *overflow);
