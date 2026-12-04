#ifndef LONGOS_BLOCK_H
#define LONGOS_BLOCK_H
#include "types.h"
typedef struct {u32 id,block_size;u64 block_count;bool(*read)(u64,u32,void*);bool(*write)(u64,u32,const void*);void *ctx;bool(*flush)(void*);} block_device_t;
void block_init(void);bool block_register(block_device_t*);u32 block_count(void);const block_device_t*block_get(u32);
#endif
