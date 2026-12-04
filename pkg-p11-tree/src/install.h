#ifndef LONGOS_INSTALL_H
#define LONGOS_INSTALL_H
#include "types.h"
u32 install_disk_count(void);
bool install_disk_info(u32 idx, u32 *id, u64 *sectors, bool *is_system);
u64 install_selfimg_size(void);
/* Returns 0 on success, else a static reason string. */
const char* install_run(u32 target_id, u32 *out_esp, u32 *out_data);
#endif
