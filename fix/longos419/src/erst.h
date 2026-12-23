#ifndef LONGOS_ERST_H
#define LONGOS_ERST_H
#include "types.h"

/* s141 ACPI ERST (Error Record Serialization Table):
   SDT header, u32 serialization header size, u32
   reserved, then 32-byte serialization instruction
   entries starting at the header-size offset. Each
   entry: action u8, instruction u8, flags u8, reserved
   u8, register GAS 12B, value u64, mask u64. GAS:
   space id u8 (0 MMIO, 1 IO), bit width u8, bit offset
   u8, access size u8, address u64. Clean implementation
   from the ACPI ERST layout. */
#define ERST_SIG "ERST"
#define ERST_ENTRY_LEN 32u

#define ERST_ACT_BEGIN_WRITE    0u
#define ERST_ACT_BEGIN_READ     1u
#define ERST_ACT_BEGIN_CLEAR    2u
#define ERST_ACT_END            3u
#define ERST_ACT_SET_REC_OFFSET 4u
#define ERST_ACT_EXECUTE        5u
#define ERST_ACT_CHECK_BUSY     6u
#define ERST_ACT_GET_CMD_STATUS 7u
#define ERST_ACT_GET_REC_ID     8u
#define ERST_ACT_SET_REC_ID     9u
#define ERST_ACT_GET_REC_COUNT  10u
#define ERST_ACT_BEGIN_DUMMY    11u
/* Action 12 is reserved in the ACPI table; the error
   log actions start at 13 (rig diag4 dump: act13 read
   returned the log range address 0x810C4000). */
#define ERST_ACT_LOG_RANGE      13u
#define ERST_ACT_LOG_LENGTH     14u
#define ERST_ACT_LOG_ATTRS      15u
#define ERST_ACT_EXECUTE_TIMED  16u

/* Instruction encoding (rig diag1 dump): 0 read
   register value (masked result), 1 read register
   (compare masked == value), 2 write register (caller
   value), 3 write register value (entry value). One
   action may carry several entries executed in order
   (e.g. write command register, then read data). */
#define ERST_INSTR_READ_VALUE   0u
#define ERST_INSTR_READ_REG     1u
#define ERST_INSTR_WRITE_REG    2u
#define ERST_INSTR_WRITE_VALUE  3u

#define ERST_GAS_MMIO 0u
#define ERST_GAS_IO   1u

typedef struct {
    u8 action, instruction, flags;
    u8 gas_space, gas_bit_width, gas_bit_offset, gas_access;
    u64 gas_addr, value, mask;
} erst_entry_t;

static inline u32 erst_rd32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 erst_rd64(const u8 *p){
    return (u64)erst_rd32(p) | ((u64)erst_rd32(p + 4) << 32);
}
static inline u32 erst_header_size(const u8 *t){
    return erst_rd32(t + 36);
}
static inline u32 erst_entry_count(const u8 *t, u32 len){
    u32 hs = erst_header_size(t);
    if(hs < 44u || hs >= len) return 0;
    return (len - hs) / ERST_ENTRY_LEN;
}
static inline bool erst_entry_parse(const u8 *t, u32 len,
                                    u32 idx, erst_entry_t *out){
    if(idx >= erst_entry_count(t, len)) return false;
    const u8 *e = t + erst_header_size(t) +
                  idx * ERST_ENTRY_LEN;
    out->action = e[0];
    out->instruction = e[1];
    out->flags = e[2];
    out->gas_space = e[4];
    out->gas_bit_width = e[5];
    out->gas_bit_offset = e[6];
    out->gas_access = e[7];
    out->gas_addr = erst_rd64(e + 8);
    out->value = erst_rd64(e + 16);
    out->mask = erst_rd64(e + 24);
    return true;
}
static inline bool erst_find_action(const u8 *t, u32 len,
                                    u8 action,
                                    erst_entry_t *out){
    u32 n = erst_entry_count(t, len);
    for(u32 i = 0; i < n; i++){
        erst_entry_t e;
        if(erst_entry_parse(t, len, i, &e) &&
           e.action == action){
            *out = e;
            return true;
        }
    }
    return false;
}
/* CHECK_BUSY read semantics: busy while the masked
   register equals the entry value. */
static inline bool erst_busy(u64 reg, const erst_entry_t *e){
    return (reg & e->mask) == (e->value & e->mask);
}
bool erst_init(void);
#endif
