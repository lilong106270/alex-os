#ifndef LONGOS_EEPRO100_H
#define LONGOS_EEPRO100_H
#include "types.h"

/* s133 Intel 82557/82558/82559 EtherExpress PRO/100 (PCI
   8086:1229), polled CU/RU command blocks over the I/O BAR.
   CSR: SCB status +0x00, SCB command +0x02 (CU cmd bits 6:4,
   RU cmd bits 2:0), SCB general pointer +0x04, PORT +0x08
   (0=software reset), EEPROM control +0x0E (SK 1, CS 2, DI 4,
   DO 8). Command block: status u16 (C 0x8000, OK 0x2000),
   command u16 (EL 0x8000, S 0x4000, I 0x2000, cmd bits 2:0:
   IA setup 1, configure 2, multicast 3, TX 4), link u32,
   params at +8. TX simplified mode: TBD array addr 0xFFFFFFFF,
   byte count u16 (EOF 0x8000 | count), threshold, TBD count,
   frame data at +0x10. RFD: status/command/link, reserved,
   actual count u16 (EOF 0x8000, F 0x4000, count 13:0),
   size u16, frame data at +0x10.
   Clean implementation from the 8255x CSR/CB layout. */
#define EEPRO100_RING 16u
#define EEPRO100_BUF  1600u

static inline bool eepro100_id_match(u16 vendor, u16 device){
    return vendor == 0x8086 &&
           (device == 0x1229 || device == 0x1209);
}
/* SCB command encodings. */
#define EE_SCB_CU_START     0x0010u
#define EE_SCB_CU_RESUME    0x0020u
#define EE_SCB_CU_LOAD_BASE 0x0060u
#define EE_SCB_RU_START     0x0001u
#define EE_SCB_RU_RESUME    0x0002u
#define EE_SCB_RU_LOAD_BASE 0x0006u
/* SCB status fields. */
#define EE_SCB_CU_MASK 0x00C0u
#define EE_SCB_RU_MASK 0x003Cu
#define EE_SCB_RU_READY 0x0010u
/* CB command words (EL|S|cmd). */
#define EE_CB_EL 0x8000u
#define EE_CB_S  0x4000u
#define EE_CB_IA_SETUP  (EE_CB_EL | 1u)
#define EE_CB_CONFIGURE (EE_CB_EL | 2u)
#define EE_CB_TX        (EE_CB_EL | 4u)
static inline bool eepro100_cb_done(u16 status){
    return (status & 0x8000u) != 0;
}
static inline bool eepro100_cb_ok(u16 status){
    return (status & 0xA000u) == 0xA000u;
}
/* RFD actual-count field. */
static inline u32 eepro100_rfd_len(u16 actual){
    return actual & 0x3FFFu;
}
static inline bool eepro100_rfd_eof(u16 actual){
    return (actual & 0x8000u) != 0;
}
static inline bool eepro100_rx_len_ok(u32 len){
    return len >= 14 && len <= 1518;
}
/* EEPROM read: opcode 110 then 6-bit address, MSB first. */
static inline u32 eepro100_eeprom_cmd(u32 addr){
    return (0x6u << 6) | (addr & 0x3Fu);
}
/* TX byte-count field: EOF bit plus count. */
static inline u16 eepro100_tx_count(u32 len){
    return (u16)(0x8000u | (len & 0x3FFFu));
}
u32 eepro100_init_all(void);
#endif
