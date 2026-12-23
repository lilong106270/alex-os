#ifndef LONGOS_CIRRUS_H
#define LONGOS_CIRRUS_H
#include "types.h"

/* s135 Cirrus Logic CL-GD5446 VGA (PCI 1013:00b8). BAR0 is
   the linear framebuffer. Extended sequencer registers are
   unlocked by writing 0x12 to SR6 (index 0x3C4, data 0x3C5);
   while locked SR6 reads back 0x0F-ish mask, unlocked it
   reads 0x12. This step claims the device, probes the
   framebuffer with a saved/restored dword, and unlocks the
   extended registers. Native modeset beyond the firmware
   GOP mode is not driven yet.
   Clean implementation from the CL-GD54xx layout. */
static inline bool cirrus_id_match(u16 vendor, u16 device){
    return vendor == 0x1013 && device == 0x00b8;
}
#define CIRRUS_SR_INDEX 0x3C4u
#define CIRRUS_SR_DATA  0x3C5u
#define CIRRUS_SR_UNLOCK_REG 6u
#define CIRRUS_SR_UNLOCK_VAL 0x12u
#define CIRRUS_FB_PROBE_OFF 0x1000u
#define CIRRUS_FB_PROBE_VAL 0x135C1A55u
static inline bool cirrus_unlocked(u8 sr6){
    return sr6 == CIRRUS_SR_UNLOCK_VAL;
}
bool cirrus_init(void);
#endif
