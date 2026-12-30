#ifndef LONGOS_IWL9560_FACE_H
#define LONGOS_IWL9560_FACE_H
#include "types.h"
/* s234/s235 Wi-Fi 9560 VFIO claim + APM/FH ucode load hunt.
   CSR layout from public register documentation.
   s235 fix: GP_CNTRL INIT_DONE is bit2 (0x4); s234 wrote
   0x2, so INIT_DONE never latched and MAC clock never
   readied (gp readback 08040008). Alive/scan/WPA2 print
   PASS only on real register evidence, else UNMET. */
#define IWL9560_CSR_HW_IF_CONFIG 0x000u
#define IWL9560_CSR_INT          0x008u
#define IWL9560_CSR_INT_MASK     0x00Cu
#define IWL9560_CSR_FH_INT       0x010u
#define IWL9560_CSR_RESET        0x020u
#define IWL9560_CSR_GP_CNTRL     0x024u
#define IWL9560_CSR_HW_REV       0x028u
#define IWL9560_CSR_GIO_CHICKEN  0x040u
#define IWL9560_CSR_GP_UCODE     0x048u
#define IWL9560_CSR_UCODE_GP1    0x054u
#define IWL9560_CSR_UCODE_GP2    0x058u
#define IWL9560_CSR_HW_RF_ID     0x09Cu
#define IWL9560_GP_MAC_CLOCK_READY 0x00000001u
#define IWL9560_GP_INIT_DONE       0x00000004u
#define IWL9560_GP_MAC_ACCESS_REQ  0x00000008u
#define IWL9560_GP_GOING_TO_SLEEP  0x00000010u
#define IWL9560_INT_ALIVE   0x00000001u
#define IWL9560_INT_FH_TX   0x08000000u
#define IWL9560_INT_DNLD    0x10000000u
/* FH service channel (chnl 9) register block */
#define IWL9560_FH_TFDIB_CTRL0 0x1948u
#define IWL9560_FH_TFDIB_CTRL1 0x194Cu
#define IWL9560_FH_SRAM_ADDR   0x19C8u
#define IWL9560_FH_TCSR_CONFIG 0x1E20u
#define IWL9560_FH_TCSR_BUFSTS 0x1E28u
#define IWL9560_FH_CFG_PAUSE   0x00000000u
#define IWL9560_FH_CFG_ENABLE  0x80100000u /* enable|CIRQ host endTFD */
#define IWL9560_FH_BUFSTS_VAL  ((1u<<20)|(1u<<12)|0x3u)
#define IWL9560_FH_CHUNK_MAX   0x20000u
#define IWL9560_TLV_MAGIC 0x0A4C5749u
#define IWL9560_TLV_HDR   88u
#define IWL9560_TLV_SEC_RT   19u
#define IWL9560_TLV_SEC_INIT 20u
/* s236: HW_IF_CONFIG prepare/ready, CSR_RESET sw-reset/master,
   GP/OTP dump regs, FH load-status, prph window */
#define IWL9560_HW_IF_PREPARE 0x00000080u
#define IWL9560_HW_IF_READY   0x00000100u
#define IWL9560_RESET_SW      0x00000080u
#define IWL9560_RESET_MASTER_DISABLED 0x00000100u
#define IWL9560_CSR_OTP_GP    0x034u
#define IWL9560_CSR_GP_DRIVER 0x050u
#define IWL9560_FH_LOAD_STATUS 0x1AF0u
#define IWL9560_PRPH_RADDR    0x448u
#define IWL9560_PRPH_RDAT     0x450u
static inline bool iwl9560_hw_if_ready(u32 v){
    return (v & IWL9560_HW_IF_READY) != 0u;
}
static inline bool iwl9560_master_disabled(u32 v){
    return (v & IWL9560_RESET_MASTER_DISABLED) != 0u;
}
static inline u32 iwl9560_load_status_bit(u32 cpu, u32 idx){
    return 1u << (idx + (cpu == 2u ? 16u : 0u));
}
static inline bool iwl9560_alive_evidence(u32 in, u32 gp1){
    return (in & IWL9560_INT_ALIVE) != 0u || gp1 != 0u;
}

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
/* A section is FH-loadable to SRAM when its dst is a plain
   device SRAM address; paging/DRAM dsts (high bit set) and
   CPU separators are skipped honestly. */
static inline bool iwl9560_sec_loadable(u32 type, u32 len, u32 dst){
    if(type != IWL9560_TLV_SEC_RT && type != IWL9560_TLV_SEC_INIT)
        return false;
    if(len <= 4u) return false;
    if(dst == 0xFFFFCCCCu || dst == 0xDDDDEEEEu) return false;
    if(dst & 0x80000000u) return false;
    return true;
}
static inline u32 iwl9560_chunk(u32 remain){
    return remain > IWL9560_FH_CHUNK_MAX ?
           IWL9560_FH_CHUNK_MAX : remain;
}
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
