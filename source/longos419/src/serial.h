#pragma once
#include "types.h"
void serial_init(void);
void serial_putc(char c);
void serial_text(const char *s);
void serial_hex32(u32 v);
void serial_hex64(u64 v);
