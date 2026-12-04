#ifndef LONGOS_IOAPIC_H
#define LONGOS_IOAPIC_H
#include "types.h"

typedef struct {
    u64 phys;
    u32 gsi_base;
    u32 max_redir;
} ioapic_t;

void ioapic_init(void);
u32 ioapic_count(void);
const ioapic_t *ioapic_get(u32 i);
int ioapic_find_for_gsi(u32 gsi);
void ioapic_mask_gsi(u32 gsi);
void ioapic_unmask_gsi(u32 gsi);
void ioapic_route(u32 gsi, u8 vector, u8 dest, u8 flags);
#endif
