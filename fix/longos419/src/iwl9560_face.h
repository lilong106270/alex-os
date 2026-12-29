#ifndef LONGOS_IWL9560_FACE_H
#define LONGOS_IWL9560_FACE_H
#include "types.h"
/* s234 Wi-Fi 9560 VFIO claim (stage 234, criteria A1-A6
   pre-registered s232): PCI 8086:a370 (CNVi) / 8086:31dc,
   BAR0 CSR read (HW_REV/GP_CNTRL/RF_ID), MAC access grab,
   firmware file load + TLV parse via /firmware/ channel.
   Ucode alive / scan / WPA2 are NOT implemented here and
   print UNMET honestly; no fabricated radio state. */
#define IWL9560_CSR_GP_CNTRL 0x024u
#define IWL9560_CSR_HW_REV   0x028u
#define IWL9560_CSR_HW_RF_ID 0x09Cu
#define IWL9560_GP_MAC_CLOCK_READY 0x00000001u
#define IWL9560_GP_INIT_DONE       0x00000002u
#define IWL9560_GP_MAC_ACCESS_REQ  0x00000008u
#define IWL9560_TLV_MAGIC 0x0A4C5749u
#define IWL9560_TLV_HDR   88u

static inline bool iwl9560_id_match(u16 ven, u16 dev){
    return ven == 0x8086u && (dev == 0xA370u || dev == 0x31DCu);
}
static inline bool iwl9560_rev_ok(u32 rev){
    return rev != 0u && rev != 0xFFFFFFFFu;
}
static inline u32 iwl9560_rd32(const u8 *p, u32 off){
    return (u32)p[off] | ((u32)p[off+1] << 8) |
           ((u32)p[off+2] << 16) | ((u32)p[off+3] << 24);
}
/* Walk TLV ucode: header 88B (zero,magic,human[64],ver,...),
   then {type,len,payload padded to 4}. Returns TLV count,
   or 0 on bad magic/truncation. *ver_out = header version,
   *sec_bytes = summed payload bytes. */
static inline u32 iwl9560_tlv_walk(const u8 *p, u32 len,
                                   u32 *ver_out, u32 *sec_bytes){
    if(ver_out) *ver_out = 0;
    if(sec_bytes) *sec_bytes = 0;
    if(!p || len < IWL9560_TLV_HDR + 8u) return 0;
    if(iwl9560_rd32(p, 0) != 0u) return 0;
    if(iwl9560_rd32(p, 4) != IWL9560_TLV_MAGIC) return 0;
    if(ver_out) *ver_out = iwl9560_rd32(p, 72);
    u32 off = IWL9560_TLV_HDR, n = 0, bytes = 0;
    while(off + 8u <= len){
        u32 tl = iwl9560_rd32(p, off + 4u);
        if(tl > len - off - 8u) return 0;
        bytes += tl;
        off += 8u + ((tl + 3u) & ~3u);
        n++;
        if(n > 4096u) return 0;
    }
    if(sec_bytes) *sec_bytes = bytes;
    return n;
}
bool iwl9560_face_init(void);
void iwl9560_fw_init(void);
#endif
