#ifndef LONGOS_MEGASAS_H
#define LONGOS_MEGASAS_H
#include "types.h"

/* s132 LSI MegaRAID SAS 8708EM2 (PCI 1000:0060, gen1 MFI),
   I/O BAR register window: outbound_msg0 0x18 (firmware state
   in bits31:28: READY 0xb, OPERATIONAL 0xc), outbound_doorbell
   0x2c (write 0x07 to leave OPERATIONAL for READY),
   inbound_queue_port 0x40 (write frame_addr | count<<1 | 1).
   MFI frame 64B: cmd@0 sense_len@1 cmd_status@2 scsi_status@3
   target@4 lun@5 cdb_len@6 sge_count@7 context@8 flags@0x10
   timeout@0x12 data_xfer_len@0x14; dcmd: opcode@0x18
   mbox@0x1c sgl@0x28; pthru: sense@0x18 cdb@0x20 sgl@0x30.
   SGL32 entry: addr u32, len u32 (embedded first entry).
   Flags: DATA_IN 0x0001 DATA_OUT 0x0002 SGL32 0x0008.
   Cmds: LD_READ 1 LD_WRITE 2 LD_SCSI_IO 3 PD_SCSI_IO 4
   DCMD 5. LD_LIST_QUERY opcode 0x03010000, reply: count u32,
   reserved u32, then 16B entries {target,lun,seq u16,state,
   reserved[3],size u64}. gen2 1000:0079 not claimed here.
   Clean implementation from the MFI interface layout. */
#define MEGASAS_REG_OMSG0 0x18u
#define MEGASAS_REG_ODB 0x2cu
#define MEGASAS_REG_IQP 0x40u
#define MEGASAS_STATE_MASK 0xf0000000u
#define MEGASAS_STATE_READY 0xb0000000u
#define MEGASAS_STATE_OPERATIONAL 0xc0000000u
#define MEGASAS_CMD_LD_SCSI_IO 3u
#define MEGASAS_CMD_DCMD 5u
#define MEGASAS_FLAG_DATA_IN 0x0001u
#define MEGASAS_FLAG_DATA_OUT 0x0002u
#define MEGASAS_FLAG_SGL32 0x0008u
#define MEGASAS_DCMD_LD_LIST 0x03010000u
#define MEGASAS_FRAME_SIZE 64u

static inline bool megasas_id_match(u16 vendor, u16 device){
    return vendor == 0x1000 && device == 0x0060;
}
static inline void megasas_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline u32 megasas_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 megasas_get64(const u8 *p){
    return (u64)megasas_get32(p) |
           ((u64)megasas_get32(p + 4) << 32);
}
static inline u32 megasas_be32(const u8 *p){
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}
/* Inbound queue port value for one frame at a 256B-aligned
   physical address. */
static inline u32 megasas_iqp_value(u32 frame_addr, u32 count){
    return frame_addr | (count << 1) | 1u;
}
static inline bool megasas_state_ready(u32 omsg0){
    return (omsg0 & MEGASAS_STATE_MASK) == MEGASAS_STATE_READY;
}
static inline bool megasas_state_operational(u32 omsg0){
    return (omsg0 & MEGASAS_STATE_MASK) ==
           MEGASAS_STATE_OPERATIONAL;
}
/* Build a DCMD frame (LD list query shape). */
static inline void megasas_dcmd_frame(u8 *f, u32 opcode,
                                      u32 data_pa, u32 data_len,
                                      u32 context){
    for(u32 i = 0; i < MEGASAS_FRAME_SIZE; i++) f[i] = 0;
    f[0] = MEGASAS_CMD_DCMD;
    f[2] = 0xFF;                    /* cmd_status pending */
    f[4] = 0xFF;                    /* target_id: DCMD */
    f[7] = 1;                       /* sge_count */
    megasas_put32(f + 8, context);
    f[0x10] = (u8)(MEGASAS_FLAG_DATA_IN | MEGASAS_FLAG_SGL32);
    f[0x11] = 0;
    megasas_put32(f + 0x14, data_len);
    megasas_put32(f + 0x18, opcode);
    megasas_put32(f + 0x28, data_pa);
    megasas_put32(f + 0x2c, data_len);
}
/* Build an LD_SCSI_IO passthrough frame. dir_in: device->host. */
static inline void megasas_pthru_frame(u8 *f, u8 target, u8 lun,
                                       const u8 *cdb, u32 cdb_len,
                                       u32 data_pa, u32 data_len,
                                       bool dir_in, u32 context){
    for(u32 i = 0; i < MEGASAS_FRAME_SIZE; i++) f[i] = 0;
    f[0] = MEGASAS_CMD_LD_SCSI_IO;
    f[2] = 0xFF;
    f[4] = target;
    f[5] = lun;
    f[6] = (u8)cdb_len;
    f[7] = data_len ? 1 : 0;
    megasas_put32(f + 8, context);
    u16 flags = (u16)(MEGASAS_FLAG_SGL32 |
        (dir_in ? MEGASAS_FLAG_DATA_IN : MEGASAS_FLAG_DATA_OUT));
    if(!data_len) flags = 0;
    f[0x10] = (u8)flags;
    f[0x11] = (u8)(flags >> 8);
    megasas_put32(f + 0x14, data_len);
    for(u32 i = 0; i < cdb_len && i < 16; i++) f[0x20 + i] = cdb[i];
    megasas_put32(f + 0x30, data_pa);
    megasas_put32(f + 0x34, data_len);
}
/* LD list reply helpers. */
static inline u32 megasas_ld_count(const u8 *p){
    return megasas_get32(p);
}
static inline const u8 *megasas_ld_entry(const u8 *p, u32 i){
    return p + 8 + i * 16;
}
static inline bool megasas_frame_done(const u8 *f){
    return f[2] != 0xFF;
}
static inline bool megasas_frame_ok(const u8 *f){
    return f[2] == 0;
}
bool megasas_init(void);
#endif
