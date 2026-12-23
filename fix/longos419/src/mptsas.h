#ifndef LONGOS_MPTSAS_H
#define LONGOS_MPTSAS_H
#include "types.h"

/* s137 LSI SAS1068 Fusion-MPT (PCI 1000:0054), MPI 1.x.
   MMIO BAR0: doorbell +0x00, write-seq +0x04, host-diag
   +0x08, istatus +0x30, imask +0x34, request queue +0x40,
   reply queue +0x44. Doorbell functions: IOC reset
   0x40<<24, handshake 0x42<<24 | dwords<<16. IOCInit
   function 0x02 via handshake; SCSI IO function 0x00 via
   request queue frame, reply via reply queue (context
   reply = context value, address reply = A-bit | addr>>1).
   Clean implementation from the MPI message layout. */
static inline bool mptsas_id_match(u16 vendor, u16 device){
    return vendor == 0x1000 && device == 0x0054;
}
#define MPT_DOORBELL 0x00u
#define MPT_WRITE_SEQ 0x04u
#define MPT_HOST_DIAG 0x08u
#define MPT_ISTATUS  0x30u
#define MPT_IMASK    0x34u
#define MPT_REQ_Q    0x40u
#define MPT_REP_Q    0x44u
#define MPT_DB_RESET     0x40000000u
#define MPT_DB_HANDSHAKE 0x42000000u
#define MPT_IST_DOORBELL 0x01u
#define MPT_IST_REPLY    0x08u
#define MPT_FUNC_SCSI_IO 0x00u
#define MPT_FUNC_IOC_INIT 0x02u
#define MPT_FUNC_PORT_ENABLE 0x03u
#define MPT_WHO_HOST 0x04u
#define MPT_WHO_ROMBIOS 0x02u
/* SCSI IO Control data direction (bits 25:24). */
#define MPT_CTL_NONE  0x00000000u
#define MPT_CTL_WRITE 0x01000000u
#define MPT_CTL_READ  0x02000000u
static inline void mpt_put16(u8 *p, u16 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
}
static inline void mpt_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline u16 mpt_get16(const u8 *p){
    return (u16)(p[0] | (p[1] << 8));
}
static inline u32 mpt_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
/* IOCInit request, 24 bytes. */
static inline void mpt_iocinit_req(u8 *f, u32 context,
                                   u16 reply_frame_size){
    for(u32 k = 0; k < 24; k++) f[k] = 0;
    f[0] = MPT_WHO_ROMBIOS;
    f[3] = MPT_FUNC_IOC_INIT;
    f[5] = 16;  /* MaxDevices */
    f[6] = 1;   /* MaxBuses */
    mpt_put32(f + 8, context);
    mpt_put16(f + 12, reply_frame_size);
    /* HostMfaHighAddr +16, SenseBufferHighAddr +20 = 0 */
}
/* Simple SGE (32-bit address), 8 bytes: flags/length +
   address. Flags top byte: last 0x80, end-of-buffer 0x40,
   element type simple 0x10, buffer-contains-data 0x04,
   end-of-list 0x01. */
static inline u32 mpt_sge_flagslen(u32 len, bool contains){
    u32 fl = 0x80u | 0x40u | 0x10u | 0x01u;
    if(contains) fl |= 0x04u;
    return (fl << 24) | (len & 0xFFFFFFu);
}
static inline void mpt_sge_simple(u8 *p, u32 len, u32 addr,
                                  bool contains){
    mpt_put32(p, mpt_sge_flagslen(len, contains));
    mpt_put32(p + 4, addr);
}
/* SCSI IO request frame, 56 bytes with one simple SGE. */
static inline void mpt_scsiio_req(u8 *f, u32 context,
                                  const u8 *cdb, u32 cdb_len,
                                  u32 control, u32 data_len,
                                  u32 data_addr, u32 sense_addr){
    for(u32 k = 0; k < 56; k++) f[k] = 0;
    f[0] = 0; /* TargetID */
    f[1] = 0; /* Bus */
    f[3] = MPT_FUNC_SCSI_IO;
    f[4] = (u8)cdb_len;
    f[5] = 32; /* SenseBufferLength */
    mpt_put32(f + 8, context);
    /* LUN[8] at +12 = 0 */
    mpt_put32(f + 20, control);
    for(u32 k = 0; k < cdb_len && k < 16; k++)
        f[24 + k] = cdb[k];
    mpt_put32(f + 40, data_len);
    mpt_put32(f + 44, sense_addr);
    if(data_len)
        mpt_sge_simple(f + 48, data_len, data_addr,
                       control == MPT_CTL_WRITE);
}
bool mptsas_init(void);
#endif
