#ifndef LONGOS_HDA_MICRO_H
#define LONGOS_HDA_MICRO_H
#include "types.h"

/* s157 HDA codec input face (QEMU hda-micro /
   hda-duplex): hda.c walks only the DAC + output pin;
   the ADC (widget type 1) and input-capable pin
   (pin caps bit5) were uncovered. Claim only, no
   capture stream. This init runs before audio_init,
   so it brings the controller out of reset itself;
   hda_init re-asserts CRST afterwards (no reset edge,
   codec stays present). No HDA / no codec / no ADC
   (hda-output) stays silent. */
#define HDA_MICRO_CLASS 0x04u
#define HDA_MICRO_SUBCLASS 0x03u
#define HDA_MICRO_WTYPE_ADC 1u
#define HDA_MICRO_WTYPE_PIN 4u
#define HDA_MICRO_PIN_IN_CAP 0x20u

static inline bool hda_micro_class_ok(u8 class_code,
                                      u8 subclass){
    return class_code == HDA_MICRO_CLASS &&
           subclass == HDA_MICRO_SUBCLASS;
}
static inline u32 hda_micro_widget_type(u32 widget_caps){
    return (widget_caps >> 20) & 0xFu;
}
static inline bool hda_micro_is_adc(u32 widget_caps){
    return hda_micro_widget_type(widget_caps) ==
           HDA_MICRO_WTYPE_ADC;
}
static inline bool hda_micro_pin_in(u32 widget_caps,
                                    u32 pin_caps){
    return hda_micro_widget_type(widget_caps) ==
               HDA_MICRO_WTYPE_PIN &&
           (pin_caps & HDA_MICRO_PIN_IN_CAP) != 0;
}
static inline bool hda_micro_face_ok(u32 adc_count){
    return adc_count >= 1u;
}
bool hda_micro_init(void);
#endif
