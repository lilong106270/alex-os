#pragma once
#include "types.h"
void serial_init(void);
void serial_hold(void);   /* hold the serial lock across a whole line/segment; nests per CPU */
void serial_release(void);
void serial_putc(char c);
void serial_text(const char *s);
void serial_hex32(u32 v);
void serial_hex64(u64 v);
