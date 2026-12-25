#ifndef LONGOS_DMA8237_H
#define LONGOS_DMA8237_H
#include "types.h"

/* s164 DMA 8237 claim: master status 0x08 /
   mask 0x0F, slave status 0xD8 / mask 0xDE.
   Chipset-resident face (q35/i440fx). Read
   only; note a status read clears the TC bits,
   so this runs in the single-threaded init
   chain with no transfer in flight. Floating
   all-0xFF (absent) stays silent. Clean
   implementation from the 8237 layout. */
#define DMA8237_M_STATUS 0x08u
#define DMA8237_M_MASK 0x0Fu
#define DMA8237_S_STATUS 0xD8u
#define DMA8237_S_MASK 0xDEu
static inline bool dma8237_present(u8 ms, u8 mm,
                                   u8 ss, u8 sm){
    return !(ms == 0xFFu && mm == 0xFFu &&
             ss == 0xFFu && sm == 0xFFu);
}
static inline bool dma8237_face_ok(u8 ms, u8 mm,
                                   u8 ss, u8 sm){
    return dma8237_present(ms, mm, ss, sm);
}
bool dma8237_init(void);
#endif
