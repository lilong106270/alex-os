/* shim/types.h -- LX-side stand-in for the kernel's types.h.
 * Same aliases (u8/u16/u32/u64/uptr/bool), via the musl headers. */
#ifndef SBX_LX_TYPES_H
#define SBX_LX_TYPES_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uintptr_t uptr;
#endif /* SBX_LX_TYPES_H */
