#ifndef LONGOS_DMA_PAGE_H
#define LONGOS_DMA_PAGE_H
#include "types.h"
/* s168 DMA page registers claim: 8237
   page ports 0x81/82/83/87 (ch2/3/1/0)
   and 0x89/8A/8B/8F (ch6/7/5/4).
   s164 dma8237 read mask/status only;
   page face uncovered. Read-only: never
   writes page. All-FF stays silent. */
static inline bool dma_page_present(const u8 pg[8]){
    for(int i = 0; i < 8; i++)
        if(pg[i] != 0xFFu) return true;
    return false;
}
static inline bool dma_page_face_ok(const u8 pg[8]){
    return dma_page_present(pg);
}
bool dma_page_init(void);
#endif
