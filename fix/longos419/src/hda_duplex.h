#ifndef LONGOS_HDA_DUPLEX_H
#define LONGOS_HDA_DUPLEX_H
#include "types.h"

/* s160 HDA codec duplex face (QEMU hda-duplex):
   hda_micro.c (s157) counts ADC + input-capable
   pins, which duplex and micro share; the pin
   configuration default-device field separates
   them (8 = line-in on duplex, 0xA = mic-in on
   micro). Claim only, no capture stream. Init
   runs before audio_init (same reset contract as
   hda_micro). No HDA / no codec / no ADC /
   no line-in pin stays silent. */
#define HDA_DUPLEX_CLASS 0x04u
#define HDA_DUPLEX_SUBCLASS 0x03u
#define HDA_DUPLEX_WTYPE_ADC 1u
#define HDA_DUPLEX_WTYPE_PIN 4u
#define HDA_DUPLEX_DEV_LINE_IN 8u
#define HDA_DUPLEX_DEV_MIC_IN 0xAu

static inline bool hda_duplex_class_ok(u8 class_code,
                                       u8 subclass){
    return class_code == HDA_DUPLEX_CLASS &&
           subclass == HDA_DUPLEX_SUBCLASS;
}
static inline u32 hda_duplex_widget_type(u32 caps){
    return (caps >> 20) & 0xFu;
}
static inline bool hda_duplex_is_adc(u32 caps){
    return hda_duplex_widget_type(caps) ==
           HDA_DUPLEX_WTYPE_ADC;
}
static inline u32 hda_duplex_pin_device(u32 cfg){
    return (cfg >> 20) & 0xFu;
}
static inline bool hda_duplex_is_line_in(u32 caps,
                                         u32 cfg){
    return hda_duplex_widget_type(caps) ==
               HDA_DUPLEX_WTYPE_PIN &&
           hda_duplex_pin_device(cfg) ==
               HDA_DUPLEX_DEV_LINE_IN;
}
static inline bool hda_duplex_is_mic_in(u32 caps,
                                        u32 cfg){
    return hda_duplex_widget_type(caps) ==
               HDA_DUPLEX_WTYPE_PIN &&
           hda_duplex_pin_device(cfg) ==
               HDA_DUPLEX_DEV_MIC_IN;
}
static inline bool hda_duplex_face_ok(u32 adc_count,
                                      u32 line_in_count){
    return adc_count >= 1u && line_in_count >= 1u;
}
bool hda_duplex_init(void);
#endif
