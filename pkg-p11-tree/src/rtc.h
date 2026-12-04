#ifndef RTC_H
#define RTC_H
/* CMOS real-time clock (ports 0x70/0x71): reads the wall-clock date
   and time the hypervisor/host presents. Values returned in binary,
   24-hour form. */
void rtc_read(int* year, int* mon, int* day, int* hour, int* min, int* sec);
void rtc_write(int year, int mon, int day, int hour, int min, int sec);
#include "types.h"
u64 rtc_epoch_now(void);
#endif
