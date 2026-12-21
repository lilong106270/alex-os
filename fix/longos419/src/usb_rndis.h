/* usb_rndis.h — s116 P7: USB RNDIS class driver.
 * QEMU usb-net presents RNDIS as configuration 1 and CDC-ECM as
 * configuration 2; this driver claims the RNDIS configuration
 * (control iface E0/01/03, data iface 0A bulk), falling back to
 * the ECM driver when RNDIS init fails. Encapsulated control
 * messages per MS-RNDIS: INIT/QUERY/SET over SEND/GET
 * ENCAPSULATED_COMMAND, data packets carry a 44-byte header. */
#ifndef LONGOS_USB_RNDIS_H
#define LONGOS_USB_RNDIS_H
#include "types.h"
#include "usb_enum.h"

typedef struct {
    bool found;
    u8 ctrl_iface;
    u8 data_iface;
    u8 in_addr, out_addr;
    u16 in_mps, out_mps;
} rndis_info_t;

/* Pure descriptor scan (host-testable). */
bool rndis_scan_config(const u8 *p, u32 n, rndis_info_t *out);
/* Build RNDIS_PACKET_MSG wrapping frame; returns total or -1. */
int rndis_wrap(u8 *buf, u32 cap, const u8 *frame, u32 flen);
/* Parse one packet at buf: frame offset/len + consumed bytes,
 * or -1. */
int rndis_unwrap(const u8 *buf, u32 len, u32 *off, u32 *flen);
/* Build INIT/QUERY/SET encapsulated messages; return length. */
int rndis_build_init(u8 *buf, u32 cap, u32 req_id);
int rndis_build_query(u8 *buf, u32 cap, u32 req_id, u32 oid);
int rndis_build_set_filter(u8 *buf, u32 cap, u32 req_id, u32 filter);
/* Parse QUERY_CMPLT for a 6-byte MAC; true on status success. */
bool rndis_parse_mac(const u8 *buf, u32 len, u8 mac[6]);
/* Parse any *_CMPLT status field; -1 malformed, else status. */
int rndis_parse_status(const u8 *buf, u32 len, u32 expect_type);

bool usb_rndis_attach(usb_enum_device_t *d);

#endif
