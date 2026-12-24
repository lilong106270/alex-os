#ifndef LONGOS_TPCI200_H
#define LONGOS_TPCI200_H
#include "types.h"

/* s150 TEWS TPCI200 PCI IndustryPack carrier
   (1498:30c8). Two IP slots; BAR0/BAR2 are the
   slot ID spaces, an occupied slot answers with
   the IndustryPack ID PROM ("IPAC" magic, then
   manufacturer/model/revision bytes). Claim +
   ID read only; IP card function stays off. */
#define TPCI200_VENDOR 0x1498u
#define TPCI200_DEVICE 0x30C8u

static inline bool tpci200_id_match(u16 vendor, u16 device){
    return vendor == TPCI200_VENDOR &&
           device == TPCI200_DEVICE;
}
/* ID PROM magic at stride 1 or 2 (IP ID space is
   byte-wide; carriers may map it on odd bytes). */
static inline bool tpci200_id_magic(const u8 *b, u32 stride){
    return b[0] == 'I' && b[stride] == 'P' &&
           b[2*stride] == 'A' && b[3*stride] == 'C';
}
bool tpci200_init(void);
#endif
