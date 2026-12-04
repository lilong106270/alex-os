#pragma once
#include "types.h"
typedef enum { D36_PCI,D36_BAR,D36_MMIO,D36_PORT,D36_RESET,D36_ENABLE,D36_ADDRESS,D36_EP0,D36_DEVICE,D36_CONFIG,D36_HID,D36_HIDIN,D36_KEY } d36_stage_t;
void d36_init(void); void d36_ok(d36_stage_t); void d36_fail(d36_stage_t,u32); void d36_note(d36_stage_t,u32); void d36_key(char);
const char *d36_name(d36_stage_t);
