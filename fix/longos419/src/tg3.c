#include "tg3.h"
#ifndef TG3_HOST_TEST
#include "pci.h"
#include "serial.h"
#endif
bool tg3_id_match(u16 vendor, u16 device) {
    if (vendor != 0x14E4) return false;
    switch (device) {
    case 0x1645: case 0x1646: case 0x1647: case 0x1648:  /* BCM5701-5704 */
    case 0x1653: case 0x1654: case 0x1659: case 0x165A:  /* BCM5714/5715 */
    case 0x1668: case 0x1669: case 0x166A: case 0x166B:  /* BCM5721/5722 */
    case 0x1677: case 0x1678: case 0x1679: case 0x167A:  /* BCM5751/5752 */
    case 0x167B: case 0x167D: case 0x167E: case 0x1680:
    case 0x1681: case 0x1684: case 0x1692: case 0x1693:  /* BCM5755/5761 */
    case 0x1639: case 0x163A: case 0x163B:               /* BCM5720/5719 */
    case 0x165F: case 0x1650: case 0x1651: case 0x1652:
        return true;
    }
    return false;
}
/* tg3 TX buffer descriptor flags dword: length in low bits,
 * SND_END(1<<26) on last fragment, OWN is implicit by index. */
u32 tg3_tx_desc_flags(u32 len, bool eop) {
    return (len & 0xFFFFu) | (eop ? (1u << 26) : 0);
}
u32 tg3_rx_desc_len(u32 len_flags) { return len_flags & 0xFFFFu; }
bool tg3_rx_desc_error(u32 len_flags) { return (len_flags & (1u << 30)) != 0; }

#ifndef TG3_HOST_TEST
static u32 tg3_magic; static u32 tg3_n;
u32 tg3_scan(void) {
    if (tg3_magic == 0x7A330001u) return tg3_n;
    tg3_magic = 0x7A330001u; tg3_n = 0;
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || !tg3_id_match(dv->vendor, dv->device)) continue;
        tg3_n++;
        serial_text("[TG3] Broadcom NetXtreme recognised dev=");
        serial_hex32(dv->device);
        serial_text(" (claim deferred: firmware PHY bring-up, unverified)\r\n");
    }
    return tg3_n;
}
#endif
