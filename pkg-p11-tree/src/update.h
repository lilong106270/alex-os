#ifndef LONGOS_UPDATE_H
#define LONGOS_UPDATE_H
#include "types.h"
/* o99: dual-slot online updater. g_boot_slot is set by efi_main from
   the slotboot LoadOptions ("SLOT=X"); 0 means a legacy direct boot
   (no slot state, updater refuses). */
extern char g_boot_slot;
void update_boot_commit(void);              /* kernel_main, after mount */
bool update_read_state(char* cur, char* pend, u32* tries);
const char* update_stage(const char* base_url);   /* 0 on success, else error text */
bool update_cancel(void);
bool http_get(const char* url, u8* buf, u64 cap, u64* out_len);  /* shared with pkg.c (o100) */
#endif
