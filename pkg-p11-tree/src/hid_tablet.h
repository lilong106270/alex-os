#pragma once
#include "types.h"
/* USB HID absolute-pointer (tablet) report mapping, derived from the
   device's report descriptor. Only the fields a desktop cursor needs:
   absolute X/Y (Generic Desktop page) and up to 3 buttons (Button page).
   A report without X and Y is not a tablet (valid=false). */
typedef struct {
    bool valid;
    bool has_id; u8 report_id;
    int x_bit, x_size; int x_min, x_max;
    int y_bit, y_size; int y_min, y_max;
    int btn_bit[3]; int nbtn;
} hid_tablet_map_t;
bool hid_tablet_parse(const u8* desc, u32 len, hid_tablet_map_t* out);
/* Apply one interrupt-IN report: scale to screen pixels and drive the
   desktop cursor directly. */
void hid_tablet_report(const hid_tablet_map_t* m, const u8* rep, u32 len);
