/* usb_cdc_ecm.h — s100 P7: USB CDC-ECM class driver.
 * QEMU's usb-net device is a CDC-ECM model, so this path is
 * guest-verifiable end to end (attach -> netdev registry -> DHCP
 * -> TCP). CDC-NCM (subclass 0x0D) is recognised and its NTB16
 * framing is implemented + host-tested, but NOT claimed in the
 * guest: QEMU ships no NCM device model, so claiming it would be
 * unverifiable. Stated, not faked. */
#ifndef LONGOS_USB_CDC_ECM_H
#define LONGOS_USB_CDC_ECM_H
#include "types.h"
#include "usb_enum.h"

typedef struct {
    bool found;          /* CDC control interface present */
    u8 subclass;         /* 0x06 ECM, 0x0D NCM */
    u8 ctrl_iface;
    u8 data_iface;
    u8 data_alt;         /* altsetting carrying the bulk endpoints */
    u8 in_addr, out_addr;
    u16 in_mps, out_mps;
    u8 imac_idx;         /* iMACAddress string index (0 = none) */
} cdc_ecm_info_t;

/* Pure descriptor scan (host-testable): walk a raw configuration
 * descriptor for a CDC control interface (class 02) with subclass
 * ECM/NCM, its Ethernet Networking functional descriptor
 * (type 0x24, subtype 0x0F: iMACAddress at +3), and the data
 * interface (class 0A) altsetting that carries bulk IN+OUT. */
bool cdc_ecm_scan_config(const u8 *p, u32 n, cdc_ecm_info_t *out);

/* CDC-NCM NTB16 framing (host-tested; guest claim pending a real
 * NCM device). build: one datagram. parse: extract first datagram
 * offset/length from an NTB, returns datagram count or -1. */
int cdc_ncm_build(u8 *buf, u32 cap, const u8 *frame, u32 flen, u16 seq);
int cdc_ncm_parse(const u8 *buf, u32 len, u32 *dg_off, u32 *dg_len);
/* s113: multi-datagram NTB16. build_multi packs count frames
 * (4-aligned datagrams, NDP sized to count); parse_nth extracts
 * the nth datagram, returns total count or -1. */
int cdc_ncm_build_multi(u8 *buf, u32 cap, const u8 *const *frames,
                        const u32 *lens, u32 count, u16 seq);
int cdc_ncm_parse_nth(const u8 *buf, u32 len, u32 nth,
                      u32 *dg_off, u32 *dg_len);

bool usb_cdc_ecm_attach(usb_enum_device_t *d);

#endif
