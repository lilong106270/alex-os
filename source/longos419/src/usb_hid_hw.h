#pragma once
#include "types.h"
bool usb_hid_hw_start(u32 slot,u32 ep_in,u8 *report_dma,u32 report_len);
void usb_hid_hw_transfer_event(u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual);
