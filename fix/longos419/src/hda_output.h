#ifndef LONGOS_HDA_OUTPUT_H
#define LONGOS_HDA_OUTPUT_H
#include "types.h"

/* s162 HDA codec output-only face (QEMU
   hda-output): hda_micro.c (s157) and
   hda_duplex.c (s160) claim codecs with an ADC
   plus input pins; the output-only codec has
   no ADC, a DAC and a line-out pin (pin config
   default-device 0). Claim only, no playback
   stream. Init runs before audio_init (same
   reset contract as hda_micro/duplex). No HDA /
   no codec / ADC present stays silent. */
#define HDA_OUTPUT_CLASS 0x04u
#define HDA_OUTPUT_SUBCLASS 0x03u
#define HDA_OUTPUT_WTYPE_DAC 0u
#define HDA_OUTPUT_WTYPE_ADC 1u
#define HDA_OUTPUT_WTYPE_PIN 4u
#define HDA_OUTPUT_DEV_LINE_OUT 0u

static inline bool hda_output_class_ok(u8 class_code,
                                       u8 subclass){
    return class_code == HDA_OUTPUT_CLASS &&
           subclass == HDA_OUTPUT_SUBCLASS;
}
static inline u32 hda_output_widget_type(u32 caps){
    return (caps >> 20) & 0xFu;
}
static inline bool hda_output_is_dac(u32 caps){
    return hda_output_widget_type(caps) ==
           HDA_OUTPUT_WTYPE_DAC;
}
static inline bool hda_output_is_adc(u32 caps){
    return hda_output_widget_type(caps) ==
           HDA_OUTPUT_WTYPE_ADC;
}
static inline u32 hda_output_pin_device(u32 cfg){
    return (cfg >> 20) & 0xFu;
}
static inline bool hda_output_is_line_out(u32 caps,
                                          u32 cfg){
    return hda_output_widget_type(caps) ==
               HDA_OUTPUT_WTYPE_PIN &&
           hda_output_pin_device(cfg) ==
               HDA_OUTPUT_DEV_LINE_OUT;
}
static inline bool hda_output_face_ok(u32 dac_count,
                                      u32 adc_count,
                                      u32 line_out_count){
    return dac_count >= 1u && adc_count == 0u &&
           line_out_count >= 1u;
}
bool hda_output_init(void);
#endif
