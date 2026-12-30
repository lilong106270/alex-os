/* iwl9560_face.c - s234 claim, s235 APM/FH ucode load hunt.
   Clean implementation from public CSR/FH register layout.
   Firmware blob user-supplied via /firmware/, never in image.
   Alive is claimed only on CSR_INT ALIVE / GP1 evidence. */
#include "iwl9560_face.h"
#ifndef IWL9560_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "firmware.h"
#include "memory.h"

static volatile u32 *iwl_mmio;
static bool iwl_present;
static bool iwl_clock_ready;

static u32 csr_read(u32 reg){ return iwl_mmio[reg / 4]; }
static void csr_write(u32 reg, u32 v){ iwl_mmio[reg / 4] = v; }
static void csr_set(u32 reg, u32 bits){
    csr_write(reg, csr_read(reg) | bits);
}
static void csr_clear(u32 reg, u32 bits){
    csr_write(reg, csr_read(reg) & ~bits);
}
static bool poll_gp(u32 mask, u32 want, u32 iters){
    for(u32 k = 0; k < iters; k++){
        if((csr_read(IWL9560_CSR_GP_CNTRL) & mask) == want)
            return true;
        __asm__ volatile("pause");
    }
    return (csr_read(IWL9560_CSR_GP_CNTRL) & mask) == want;
}
/* Grab MAC access; returns clock-ready state. */
static bool grab_access(void){
    csr_set(IWL9560_CSR_GP_CNTRL, IWL9560_GP_MAC_ACCESS_REQ);
    return poll_gp(IWL9560_GP_MAC_CLOCK_READY,
                   IWL9560_GP_MAC_CLOCK_READY, 2000000u);
}
static void release_access(void){
    csr_clear(IWL9560_CSR_GP_CNTRL, IWL9560_GP_MAC_ACCESS_REQ);
}

bool iwl9560_face_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !iwl9560_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || !dv->bars[0]) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        iwl_mmio = (volatile u32 *)(uptr)(dv->bars[0] & ~0xFull);
        iwl_present = true;
        u32 rev = csr_read(IWL9560_CSR_HW_REV);
        u32 gp  = csr_read(IWL9560_CSR_GP_CNTRL);
        u32 rf  = csr_read(IWL9560_CSR_HW_RF_ID);
        serial_text("[IWL9560] A1 see ");
        serial_hex32(dv->vendor); serial_text(":");
        serial_hex32(dv->device);
        serial_text(" bar0="); serial_hex64(dv->bars[0] & ~0xFull);
        serial_text("\r\n[IWL9560] A2 rev=");
        serial_hex32(rev);
        serial_text(" gp="); serial_hex32(gp);
        serial_text(" rf="); serial_hex32(rf);
        serial_text(iwl9560_rev_ok(rev) ? " PASS\r\n" : " FAIL\r\n");
        if(!iwl9560_rev_ok(rev)) return false;
        /* APM init (s235): chicken L0S, INIT_DONE=bit2 (s234
           wrote bit1 -- never latched), poll clock, grab. */
        csr_set(IWL9560_CSR_GIO_CHICKEN, 0x00000001u);
        csr_set(IWL9560_CSR_GP_CNTRL, IWL9560_GP_INIT_DONE);
        bool clk = poll_gp(IWL9560_GP_MAC_CLOCK_READY,
                           IWL9560_GP_MAC_CLOCK_READY, 2000000u);
        u32 gp1 = csr_read(IWL9560_CSR_GP_CNTRL);
        serial_text("[IWL9560] B1 apm gp=");
        serial_hex32(gp1);
        serial_text(clk ? " clock-ready\r\n" : " clock-TIMEOUT\r\n");
        bool ready = grab_access();
        iwl_clock_ready = ready;
        u32 gp2 = csr_read(IWL9560_CSR_GP_CNTRL);
        serial_text("[IWL9560] mac-access gp=");
        serial_hex32(gp2);
        serial_text(ready ? " clock-ready\r\n" : " clock-TIMEOUT\r\n");
        release_access();
        return true;
    }
    return false;
}

/* One FH service-channel DMA chunk: host DRAM -> device SRAM.
   Completion evidence: CSR_INT DNLD/FH_TX or FH_INT nonzero. */
static bool fh_chunk(u64 phys, u32 dst, u32 len, u32 *int_out){
    csr_write(IWL9560_CSR_INT, 0xFFFFFFFFu);
    csr_write(IWL9560_CSR_FH_INT, 0xFFFFFFFFu);
    csr_write(IWL9560_FH_TCSR_CONFIG, IWL9560_FH_CFG_PAUSE);
    csr_write(IWL9560_FH_SRAM_ADDR, dst);
    csr_write(IWL9560_FH_TFDIB_CTRL0, (u32)phys);
    csr_write(IWL9560_FH_TFDIB_CTRL1,
              (u32)((phys >> 32) & 0xFu) << 28 | len);
    csr_write(IWL9560_FH_TCSR_BUFSTS, IWL9560_FH_BUFSTS_VAL);
    csr_write(IWL9560_FH_TCSR_CONFIG, IWL9560_FH_CFG_ENABLE);
    for(u32 k = 0; k < 4000000u; k++){
        u32 in = csr_read(IWL9560_CSR_INT);
        u32 fh = csr_read(IWL9560_CSR_FH_INT);
        if(int_out) *int_out = in;
        if((in & (IWL9560_INT_DNLD | IWL9560_INT_FH_TX)) || fh)
            return true;
        __asm__ volatile("pause");
    }
    if(int_out) *int_out = csr_read(IWL9560_CSR_INT);
    return false;
}

/* Load all loadable sections of one TLV type. Returns secs
   loaded; *bytes_out total, *fail_out failed chunks. */
static u32 load_secs(const u8 *buf, u32 len, u32 want_type,
                     u32 want_cpu,
                     u64 dma_phys, u32 *bytes_out, u32 *fail_out){
    u32 off = IWL9560_TLV_HDR, secs = 0, bytes = 0, fails = 0;
    u32 cpu = 1, sec_num = 1;
    u8 *dma = (u8 *)(uptr)dma_phys;
    while(off + 8u <= len){
        u32 type = iwl9560_rd32(buf, off);
        u32 tl = iwl9560_rd32(buf, off + 4u);
        if(tl > len - off - 8u) break;
        if(type == want_type && tl > 4u){
            u32 dst = iwl9560_rd32(buf, off + 8u);
            if(dst == 0xFFFFCCCCu) cpu = 2;
            else if(cpu == want_cpu &&
                    iwl9560_sec_loadable(type, tl, dst)){
                const u8 *data = buf + off + 12u;
                u32 remain = tl - 4u, done = 0;
                while(done < remain){
                    u32 n = iwl9560_chunk(remain - done);
                    for(u32 j = 0; j < n; j++)
                        dma[j] = data[done + j];
                    __asm__ volatile("mfence" ::: "memory");
                    u32 in = 0;
                    if(!fh_chunk(dma_phys, dst + done, n, &in))
                        fails++;
                    done += n;
                }
                secs++; bytes += remain;
                /* Notify boot ROM: section loaded (s235 V4) */
                u32 lv = csr_read(0x1AF0u);
                csr_write(0x1AF0u, lv |
                    (sec_num << (want_cpu == 2 ? 16 : 0)));
                sec_num = (sec_num << 1) | 1u;
                serial_text("[IWL9560] B2 sec type=");
                serial_hex32(type);
                serial_text(" dst="); serial_hex32(dst);
                serial_text(" len="); serial_hex32(remain);
                serial_text(" fails="); serial_hex32(fails);
                serial_text("\r\n");
            }
        }
        off += 8u + ((tl + 3u) & ~3u);
    }
    if(bytes_out) *bytes_out = bytes;
    if(fail_out) *fail_out = fails;
    return secs;
}

static bool poll_alive(u32 iters, u32 *int_out, u32 *gp1_out){
    for(u32 k = 0; k < iters; k++){
        u32 in = csr_read(IWL9560_CSR_INT);
        u32 g1 = csr_read(IWL9560_CSR_UCODE_GP1);
        if(int_out) *int_out = in;
        if(gp1_out) *gp1_out = g1;
        if(in & IWL9560_INT_ALIVE) return true;
        __asm__ volatile("pause");
    }
    return false;
}

void iwl9560_fw_init(void){
    if(!iwl_present) return;
    static const char *names[] = {
        "iwlwifi-9000-pu-b0-jf-b0-46.ucode",
        "iwlwifi-9000-pu-b0-jf-b0-38.ucode",
        "iwlwifi-9000-pu-b0-jf-b0-34.ucode",
    };
    for(u32 i = 0; i < 3; i++){
        u8 *buf = 0; u32 len = 0; u8 digest[32];
        if(firmware_load(names[i], 4u * 1024u * 1024u, 0,
                         &buf, &len, digest) != FW_OK)
            continue;
        u32 ver = 0, sec = 0;
        u32 n = iwl9560_tlv_walk(buf, len, &ver, &sec);
        serial_text("[IWL9560] A3 fw=");
        serial_text(names[i]);
        serial_text(" len="); serial_hex32(len);
        serial_text(" ver="); serial_hex32(ver);
        serial_text(" tlvs="); serial_hex32(n);
        serial_text(" secbytes="); serial_hex32(sec);
        serial_text(n ? " parse-PASS" : " parse-FAIL");
        if(!n || !iwl_clock_ready){
            serial_text(" alive=UNMET scan=UNMET wpa2=UNMET\r\n");
            kfree(buf);
            return;
        }
        serial_text("\r\n");
        u64 dma = pmm_alloc_frames(IWL9560_FH_CHUNK_MAX / 4096u);
        if(!dma){
            serial_text("[IWL9560] B2 dma-alloc FAIL "
                        "alive=UNMET scan=UNMET wpa2=UNMET\r\n");
            kfree(buf);
            return;
        }
        bool alive = false;
        u32 in = 0, g1 = 0;
        /* V2: INIT image first, release CPU, poll alive.
           V3: RT image if INIT did not come alive. */
        /* V5: APMG DMA/BSM clock request via prph 0x3000 */
        if(grab_access()){
            csr_write(0x448u, 0x3000u | (3u << 24));
            u32 apmg = csr_read(0x450u);
            csr_write(0x444u, 0x3000u | (3u << 24));
            csr_write(0x44cu, apmg | 0xA00u);
            csr_write(0x448u, 0x3000u | (3u << 24));
            u32 apmg2 = csr_read(0x450u);
            serial_text("[IWL9560] B1 apmg=");
            serial_hex32(apmg);
            serial_text("->");
            serial_hex32(apmg2);
            serial_text("\r\n");
            release_access();
        }
        static const u32 order[2] = {
            IWL9560_TLV_SEC_INIT, IWL9560_TLV_SEC_RT };
        for(u32 stage = 0; stage < 2 && !alive; stage++){
          for(u32 cpu = 1; cpu <= 2 && !alive; cpu++){
            if(!grab_access()){
                serial_text("[IWL9560] B2 grab clock-TIMEOUT\r\n");
                break;
            }
            u32 bytes = 0, fails = 0;
            u32 secs = load_secs(buf, len, order[stage], cpu, dma,
                                 &bytes, &fails);
            csr_write(0x1AF0u, cpu == 1 ? 0xFFFFu : 0xFFFFFFFFu);
            serial_text("[IWL9560] B2 loaded type=");
            serial_hex32(order[stage]);
            serial_text(" secs="); serial_hex32(secs);
            serial_text(" bytes="); serial_hex32(bytes);
            serial_text(" fails="); serial_hex32(fails);
            serial_text("\r\n");
            csr_write(IWL9560_CSR_INT, 0xFFFFFFFFu);
            csr_write(IWL9560_CSR_RESET, 0u);
            release_access();
            alive = poll_alive(8000000u, &in, &g1);
            serial_text("[IWL9560] B3 stage=");
            serial_hex32(stage * 2 + cpu - 1);
            serial_text(" int="); serial_hex32(in);
            serial_text(" gp1="); serial_hex32(g1);
            serial_text(" gp="); 
            serial_hex32(csr_read(IWL9560_CSR_GP_CNTRL));
            serial_text(alive ? " alive=PASS\r\n"
                              : " alive=UNMET\r\n");
          }
        }
        serial_text(alive ? "[IWL9560] alive=PASS scan=UNMET wpa2=UNMET\r\n"
                          : "[IWL9560] alive=UNMET scan=UNMET wpa2=UNMET\r\n");
        pmm_free_frames(dma, IWL9560_FH_CHUNK_MAX / 4096u);
        kfree(buf);
        return;
    }
    serial_text("[IWL9560] A3 fw=missing alive=UNMET "
                "scan=UNMET wpa2=UNMET\r\n");
}
#endif
