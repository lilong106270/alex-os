#ifndef LONGOS_UFS_H
#define LONGOS_UFS_H
#include "types.h"

/* s145 UFS host controller (UFSHCI), PCI class 01/09
   (mass storage / UFS), QEMU model 1b36:0013. MMIO
   register map from the UFSHCI specification:
   +0x00 CAP, +0x08 VER, +0x10 HCPID, +0x14 HCPMID,
   +0x20 IS, +0x24 IE, +0x30 HCS, +0x34 HCE.
   HCS bits: DP 0, UTRLRDY 1, UTMRLRDY 2, UCRDY 3.
   Clean implementation; claim + controller enable,
   no UIC link startup yet. */
#define UFS_VENDOR 0x1B36u
#define UFS_DEVICE 0x0013u
#define UFS_CLASS  0x01u
#define UFS_SUBCLASS 0x09u
#define UFS_REG_CAP   0x00u
#define UFS_REG_VER   0x08u
#define UFS_REG_HCPID 0x10u
#define UFS_REG_HCS   0x30u
#define UFS_REG_HCE   0x34u
#define UFS_HCS_UCRDY (1u << 3)

static inline bool ufs_id_match(u16 vendor, u16 device,
                                u8 class_code, u8 subclass){
    return (vendor == UFS_VENDOR && device == UFS_DEVICE) ||
           (class_code == UFS_CLASS && subclass == UFS_SUBCLASS);
}
static inline bool ufs_ver_ok(u32 ver){
    return ver != 0 && ver != 0xFFFFFFFFu;
}
bool ufs_init(void);
#endif
