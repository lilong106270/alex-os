#ifndef M_H
#define M_H
#include "types.h"
typedef struct{u32 Type,Pad;u64 PhysicalStart,VirtualStart,NumberOfPages,Attribute;} MD;
bool memory_init(MD*,u64,u64);
#endif
