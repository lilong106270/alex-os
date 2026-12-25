#ifndef LONGOS_SCSI_CD_H
#define LONGOS_SCSI_CD_H
#include "types.h"

/* s161 SCSI CD-ROM on the second PVSCSI controller
   (15ad:07c0 instance #2; pvscsi.c s131 claims the
   first controller's target-0 disk face, type 0 /
   512B). CD face: INQUIRY peripheral type 5,
   READ CAPACITY block size 2048, READ(10) LBA0
   magic. Claim + read probe only; no block device
   is registered. */
#define SCSI_CD_TYPE     0x05u
#define SCSI_CD_BLKSZ    2048u
#define SCSI_CD_MAGIC    "ALEXS161"
#define SCSI_CD_MAGIC_LEN 8u

static inline bool scsi_cd_type_ok(u8 inq0){
    return (inq0 & 0x1Fu) == SCSI_CD_TYPE;
}
static inline bool scsi_cd_blksz_ok(u32 blksz){
    return blksz == SCSI_CD_BLKSZ;
}
static inline bool scsi_cd_magic_ok(const u8 *p){
    const char *m = SCSI_CD_MAGIC;
    for(u32 i = 0; i < SCSI_CD_MAGIC_LEN; i++)
        if(p[i] != (u8)m[i]) return false;
    return true;
}
static inline bool scsi_cd_face_ok(u8 inq0, u32 blksz,
                                   const u8 *lba0){
    return scsi_cd_type_ok(inq0) &&
           scsi_cd_blksz_ok(blksz) &&
           scsi_cd_magic_ok(lba0);
}
bool scsi_cd_init(void);
#endif
