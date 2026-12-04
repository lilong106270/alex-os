#ifndef LONGOS_GPT_H
#define LONGOS_GPT_H
#include "types.h"
#include "block.h"
typedef struct { u64 first_lba; u64 last_lba; u64 sectors; u8 type_guid[16]; u8 unique_guid[16]; char name[40]; } gpt_partition_t;
bool gpt_find_first(block_device_t *disk, gpt_partition_t *out);
bool gpt_make_partition_device(block_device_t *disk, const gpt_partition_t *p, block_device_t *out);
#endif
