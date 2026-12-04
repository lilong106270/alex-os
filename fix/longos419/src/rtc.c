#include "rtc.h"
#include "types.h"

static u8 cmos_read(u8 reg) {
    __asm__ volatile("outb %0,%1" :: "a"((u8)(0x80 | reg)), "Nd"((u16)0x70));
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"((u16)0x71));
    return v;
}
static u8 bcd(u8 v) { return (u8)((v & 0x0F) + ((v >> 4) * 10)); }
static u8 to_bcd(int v) { return (u8)(((v / 10) << 4) | (v % 10)); }

static void cmos_write(u8 reg, u8 val) {
    __asm__ volatile("outb %0,%1" :: "a"((u8)(0x80 | reg)), "Nd"((u16)0x70));
    __asm__ volatile("outb %0,%1" :: "a"(val), "Nd"((u16)0x71));
}

/* O35: write the wall clock back to the CMOS RTC. Values are
   converted to whatever format Reg B currently declares (BCD vs
   binary, 12h vs 24h) so the write is symmetric with rtc_read.
   Reg B's SET bit halts the update cycle while the fields change.
   Weekday is recomputed from the date (1 = Sunday). */
void rtc_write(int year, int mon, int day, int hour, int min, int sec) {
    u8 regb = cmos_read(0x0B);
    bool binary = (regb & 0x04) != 0;
    bool h24 = (regb & 0x02) != 0;
    int hh = hour;
    u8 pmbit = 0;
    if (!h24) {
        if (hour == 0) hh = 12;
        else if (hour == 12) { hh = 12; pmbit = 0x80; }
        else if (hour > 12) { hh = hour - 12; pmbit = 0x80; }
    }
    cmos_write(0x0B, (u8)(regb | 0x80));
    cmos_write(0x00, binary ? (u8)sec : to_bcd(sec));
    cmos_write(0x02, binary ? (u8)min : to_bcd(min));
    cmos_write(0x04, (u8)((binary ? (u8)hh : to_bcd(hh)) | pmbit));
    /* weekday: days since 1970-01-01 (a Thursday) */
    {
        long long yy = year - (mon <= 2);
        long long era = (yy >= 0 ? yy : yy - 399) / 400;
        u32 yoe = (u32)(yy - era * 400);
        u32 doy = (153u * (u32)(mon + (mon > 2 ? -3 : 9)) + 2) / 5 + (u32)day - 1;
        u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        long long days = era * 146097LL + (long long)doe - 719468;
        int dow = (int)((days + 4) % 7);        /* 0 = Sunday */
        cmos_write(0x06, binary ? (u8)(dow + 1) : to_bcd(dow + 1));
    }
    cmos_write(0x07, binary ? (u8)day : to_bcd(day));
    cmos_write(0x08, binary ? (u8)mon : to_bcd(mon));
    cmos_write(0x09, binary ? (u8)(year % 100) : to_bcd(year % 100));
    cmos_write(0x32, binary ? (u8)(year / 100) : to_bcd(year / 100));
    cmos_write(0x0B, regb);
}

void rtc_read(int* year, int* mon, int* day, int* hour, int* min, int* sec) {
    /* wait out any update-in-progress (bounded) */
    for (int i = 0; i < 100000 && (cmos_read(0x0A) & 0x80); i++) { }
    u8 s = cmos_read(0x00), mi = cmos_read(0x02), h = cmos_read(0x04);
    u8 d = cmos_read(0x07), mo = cmos_read(0x08), y = cmos_read(0x09);
    u8 cen = cmos_read(0x32);
    u8 regb = cmos_read(0x0B);
    bool binary = (regb & 0x04) != 0;
    bool h24 = (regb & 0x02) != 0;
    u8 pm = h & 0x80;
    h &= 0x7F;
    if (!binary) { s = bcd(s); mi = bcd(mi); h = bcd(h); d = bcd(d); mo = bcd(mo); y = bcd(y); cen = bcd(cen); }
    if (!h24) { if (pm && h != 12) h += 12; if (!pm && h == 12) h = 0; }
    int full_year = (cen >= 19 && cen <= 21) ? (int)cen * 100 + y : 2000 + y;
    if (year) *year = full_year;
    if (mon) *mon = mo;
    if (day) *day = d;
    if (hour) *hour = h;
    if (min) *min = mi;
    if (sec) *sec = s;
}

/* Days from civil (Hinnant) + rtc_read -> Unix epoch seconds (UTC as
 * the RTC presents it). Shared by TLS certificate validity checks. */
u64 rtc_epoch_now(void) {
    int y, mo, d, h, mi, s;
    rtc_read(&y, &mo, &d, &h, &mi, &s);
    long long yy = y - (mo <= 2);
    long long era = (yy >= 0 ? yy : yy - 399) / 400;
    u32 yoe = (u32)(yy - era * 400);
    u32 doy = (153u * (u32)(mo + (mo > 2 ? -3 : 9)) + 2) / 5 + (u32)d - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097LL + (long long)doe - 719468;
    return (u64)(days * 86400 + h * 3600 + mi * 60 + s);
}
