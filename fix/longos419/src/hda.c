#include "hda.h"
#include "serial.h"
#include "sched.h"
#include "hpet.h"   /* s91: beep deadline off HPET, tick wedges in syscall */

/* ---- PCI config access (self-contained, same pattern as net.c) ---- */
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 pcfg(u8 bus, u8 dev, u8 fn, u8 off) {
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    return inl(0xCFC);
}
static void pcfgw(u8 bus, u8 dev, u8 fn, u8 off, u32 v) {
    outl(0xCF8, 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)fn << 8) | (off & 0xFC));
    outl(0xCFC, v);
}

static volatile u8 *mmio;
#define R32(off) (*(volatile u32 *)(mmio + (off)))
#define W32(off, v) (*(volatile u32 *)(mmio + (off)) = (u32)(v))
#define R16(off) (*(volatile u16 *)(mmio + (off)))
#define W16(off, v) (*(volatile u16 *)(mmio + (off)) = (u16)(v))
#define R8(off) (*(volatile u8 *)(mmio + (off)))
#define W8(off, v) (*(volatile u8 *)(mmio + (off)) = (u8)(v))

static bool present;
static bool stream_on;      /* o194: RUN bit set on the output stream */
static u32 stream_len;      /* o194: bytes in the current chunk (CBL) */
static u32 out_sd = 0x80;   /* first OUTPUT stream descriptor base (GCAP) */
static int volume_pct = 100;
static int amp_max = 127;   /* gain value for full volume, learned from the
                               DAC's output-amp capabilities (its 0 dB
                               offset). QEMU's codec has only 74 steps -
                               driving it with 127 wraps its 8-bit mixer
                               volume and the loudness curve folds over. */
static u8 cad, nid_afg, nid_dac, nid_pin;
static u32 codec_id;

#define PCM_BYTES 192000u                       /* 1 s of 48k/16-bit/stereo */
static u8 pcm[PCM_BYTES] __attribute__((aligned(4096)));
static u32 bdl[8] __attribute__((aligned(128)));      /* 2 entries x 16 B */

/* ---- verbs via the Immediate Command interface (ICII/ICOI/ICIS) ---- */
static u32 verb_imm(u32 v) {
    W32(0x60, v);                                  /* ICOI (0x60 out, 0x64 in) */
    W8(0x68, (u8)(R8(0x68) | 0x01));               /* ICB: go */
    u32 guard = 1000000;
    while ((R8(0x68) & 0x01) && guard--) { }
    if (!guard || !(R8(0x68) & 0x02)) return 0xFFFFFFFFu;   /* timeout or no IRV */
    u32 resp = R32(0x64);                          /* ICII */
    W8(0x68, 0x02);                                /* clear IRV */
    return resp;
}
/* 12-bit verb + 8-bit payload (GET family 0xF00/0xF02, ...) */
static u32 verb12(u8 node, u32 verbid, u8 payload) {
    return verb_imm(((u32)cad << 28) | ((u32)node << 20) | ((verbid & 0xFFF) << 8) | payload);
}
/* 4-bit verb + 16-bit payload (SET_CONVERTER_FORMAT 0x2, SET_AMP 0x3) */
static u32 verb4(u8 node, u32 verbid, u16 payload) {
    return verb_imm(((u32)cad << 28) | ((u32)node << 20) | ((verbid & 0xF) << 16) | payload);
}
/* 0x7 family: sub-op in bits 15:8, data in 7:0 */
static u32 verb7(u8 node, u8 subop, u8 data) {
    return verb_imm(((u32)cad << 28) | ((u32)node << 20) | (0x7u << 16) | ((u32)subop << 8) | data);
}
static u32 get_parm(u8 node, u8 parm) { return verb12(node, 0xF00, parm); }

bool hda_present(void) { return present; }
int hda_volume(void) { return volume_pct; }

static void apply_volume(void) {
    if (!present || !nid_dac) return;
    u16 payload = (u16)(0x8000 | 0x2000 | 0x1000 | (u16)((volume_pct * amp_max) / 100));
    if (volume_pct == 0) payload |= 0x0080;        /* mute */
    verb4(nid_dac, 0x3, payload);                  /* SET_AMP_GAIN_MUTE, out L+R */
}

bool hda_init(void) {
    u32 found_bar = 0; u8 fb = 0, fd = 0, ff = 0; bool found = false;
    for (u32 bus = 0; bus < 8 && !found; bus++)
        for (u32 dev = 0; dev < 32 && !found; dev++)
            for (u32 fn = 0; fn < 8 && !found; fn++) {
                u32 id = pcfg((u8)bus, (u8)dev, (u8)fn, 0);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                u32 cls = pcfg((u8)bus, (u8)dev, (u8)fn, 8);
                if ((cls >> 24) == 0x04 && ((cls >> 16) & 0xFF) == 0x03) {
                    found_bar = pcfg((u8)bus, (u8)dev, (u8)fn, 0x10) & 0xFFFFFFF0u;
                    fb = (u8)bus; fd = (u8)dev; ff = (u8)fn; found = true;
                }
            }
    if (!found || !found_bar) { serial_text("[HDA] no controller\r\n"); return false; }
    u32 cmd = pcfg(fb, fd, ff, 4);
    pcfgw(fb, fd, ff, 4, cmd | 0x6);               /* MEM + bus master */
    mmio = (volatile u8 *)(uptr)found_bar;
    out_sd = 0x80 + 4 * 0x20;   /* QEMU intel-hda lays out 4 input SDs then
                                   4 output SDs: the first output descriptor
                                   is #4 (verified in QEMU's intel-hda.c:
                                   output = reg->stream >= 4). */
    W32(0x08, R32(0x08) | 1);                      /* GCTL.CRST out of reset */
    u32 guard = 1000000;
    while (!(R32(0x08) & 1) && guard--) { }
    if (!guard) { serial_text("[HDA] reset timeout\r\n"); return false; }
    { volatile u32 i; for (i = 0; i < 2000000; i++) { } }   /* ~codec wake settle; ticks do not run yet at init time (IRQs still masked) */
    if (!(R16(0x0E) & 1)) { serial_text("[HDA] no codec\r\n"); return false; }
    cad = 0;
    codec_id = get_parm(0, 0x00);
    u32 sub = get_parm(0, 0x04);
    u8 first = (u8)(sub >> 16), count = (u8)(sub & 0xFF);   /* start node is bits 23:16 */
    nid_afg = 0;
    for (u8 n = first; n < first + count; n++)
        if ((get_parm(n, 0x05) & 0xFF) == 1) { nid_afg = n; break; }
    if (!nid_afg) { serial_text("[HDA] no AFG\r\n"); return false; }
    sub = get_parm(nid_afg, 0x04);
    first = (u8)(sub >> 16); count = (u8)(sub & 0xFF);
    nid_dac = 0; nid_pin = 0;
    u32 hdmi_pins = 0, dp_pins = 0;   /* s116 HDMI audio assessment */
    for (u8 n = first; n < first + count; n++) {
        u8 type = (u8)((get_parm(n, 0x09) >> 20) & 0xF);
        if (type == 0 && !nid_dac) nid_dac = n;
        if (type == 4) {
            u32 caps = get_parm(n, 0x0C);
            if (hda_pin_is_hdmi(caps)) hdmi_pins++;
            if (hda_pin_is_dp(caps)) dp_pins++;
            if (!nid_pin && (caps & 0x10)) nid_pin = n;
        }
    }
    serial_text("[HDA] hdmi_pins="); serial_hex32(hdmi_pins);
    serial_text(" dp_pins="); serial_hex32(dp_pins);
    serial_text("\r\n");
    if (!nid_dac || !nid_pin) { serial_text("[HDA] no output path\r\n"); return false; }
    verb7(nid_afg, 0x05, 0x00);                    /* power D0 */
    verb7(nid_dac, 0x05, 0x00);
    verb7(nid_pin, 0x05, 0x00);
    if (get_parm(nid_pin, 0x0E) & 0xFF) verb7(nid_pin, 0x01, 0x00);  /* conn select: entry 0 */
    verb7(nid_pin, 0x07, 0x40);                    /* pin OUT_EN */
    if (get_parm(nid_pin, 0x0C) & 0x10000) verb7(nid_pin, 0x0C, 0x02);  /* EAPD */
    verb7(nid_dac, 0x06, 0x10);                    /* stream 1, channel 0 */
    verb4(nid_dac, 0x2, 0x0011);                   /* format 48k/16bit/2ch */
    {   /* Output-amp capabilities (param 0x12): bits [6:0] = the gain
           offset, i.e. the step value that means 0 dB / full volume. */
        u32 off = get_parm(nid_dac, 0x12) & 0x7F;
        if (off >= 8 && off <= 127) amp_max = (int)off;
    }
    present = true;
    apply_volume();
    serial_text("[HDA] codec ok id="); serial_hex32(codec_id);
    serial_text(" dac="); serial_hex32(nid_dac);
    serial_text(" pin="); serial_hex32(nid_pin); serial_text("\r\n");
    return true;
}

void hda_set_volume(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    volume_pct = pct;
    apply_volume();
    serial_text("[HDA] volume "); serial_hex32((u32)pct); serial_text("\r\n");
}

/* one second of tone: exactly freq_hz cycles so the ring loops cleanly */
static void synth(u32 freq_hz) {
    for (u32 i = 0; i < 48000; i++) {
        u32 ph = (i * freq_hz) % 48000;
        u32 q = ph * 4 / 48000;
        u32 f = (ph * 4) % 48000 * 1000 / 48000;
        int v, ramp = (int)f;
        switch (q) {
            case 0: v = ramp; break;
            case 1: v = 1000 - ramp; break;
            case 2: v = -ramp; break;
            default: v = -(1000 - ramp); break;
        }
        int av = v < 0 ? -v : v;
        v = v * (1500 - av) / 1000;                /* soften triangle toward sine */
        short s = (short)(v * 20);
        pcm[i * 4 + 0] = (u8)(s & 0xFF); pcm[i * 4 + 1] = (u8)((s >> 8) & 0xFF);
        pcm[i * 4 + 2] = (u8)(s & 0xFF); pcm[i * 4 + 3] = (u8)((s >> 8) & 0xFF);
    }
}

void hda_beep(u32 freq_hz, u32 ms) {
    if (!present) { serial_text("[HDA] beep: no device\r\n"); return; }
    if (stream_on) hda_stream_stop();   /* o194: beep shares pcm[]/bdl[] with the stream */
    verb7(nid_dac, 0x06, 0x10);
    verb4(nid_dac, 0x2, 0x0011);
    synth(freq_hz);
    bdl[0] = (u32)(uptr)pcm; bdl[1] = 0; bdl[2] = PCM_BYTES / 2; bdl[3] = 1;
    bdl[4] = (u32)(uptr)pcm + PCM_BYTES / 2; bdl[5] = 0; bdl[6] = PCM_BYTES / 2; bdl[7] = 1;
    const u32 SD = out_sd;                         /* first output stream */
    W8(SD + 0, (u8)(R8(SD + 0) | 0x01));           /* SRST */
    u32 guard = 100000;
    while (!(R8(SD + 0) & 1) && guard--) { }
    W8(SD + 0, (u8)(R8(SD + 0) & ~0x01u));
    guard = 100000;
    while ((R8(SD + 0) & 1) && guard--) { }
    W32(SD + 0x18, (u32)(uptr)bdl);                /* BDPL */
    W32(SD + 0x1C, 0);                             /* BDPU */
    W32(SD + 0x08, PCM_BYTES);                     /* CBL */
    W16(SD + 0x0C, 1);                             /* LVI */
    W16(SD + 0x12, 0x0011);                        /* FORMAT */
    W8(SD + 2, 0x10);                              /* SDCTL.STRM = stream tag 1 */
    serial_text("[HDA] play tone\r\n");
    W8(SD + 0, (u8)(R8(SD + 0) | 0x02));           /* RUN */
    /* s91: deadline on the HPET main counter, not sched_ticks_count:
       from a syscall (case 85) IF is off and the big kernel lock is
       held, so the tick never advances and a tick-based busy-wait
       wedges the whole machine. Iteration cap is the no-HPET floor. */
    u64 per10 = hpet_per10();
    u64 h_end = per10 ? hpet_counter() + per10 * ((ms + 9) / 10) : 0;
    u64 guard2 = 200000000ull;
    u32 lpib_max = 0;
    while (guard2-- && (!per10 || hpet_counter() < h_end)) {
        u32 lp = R32(SD + 0x04);                   /* LPIB */
        if (lp > lpib_max) lpib_max = lp;
    }
    W8(SD + 0, (u8)(R8(SD + 0) & ~0x02u));
    serial_text("[HDA] play done lpib_max="); serial_hex32(lpib_max); serial_text("\r\n");
}

/* ---- o194: PCM stream ---- */
int hda_stream_begin(u32 rate, u32 ch, u32 bits) {
    if (!present) return -2;
    if (rate != 48000 || ch != 2 || bits != 16) return -1;
    verb7(nid_dac, 0x06, 0x10);                 /* stream 1, channel 0 */
    verb4(nid_dac, 0x2, 0x0011);                /* format 48k/16bit/2ch */
    stream_on = false; stream_len = 0;
    return 0;
}

int hda_stream_write(const u8 *data, u32 len) {
    if (!present || !data || len == 0 || len > PCM_BYTES) return -1;
    for (u32 i = 0; i < len; i++) pcm[i] = data[i];
    u32 half = len / 2;
    bdl[0] = (u32)(uptr)pcm; bdl[1] = 0; bdl[2] = half; bdl[3] = 1;
    bdl[4] = (u32)(uptr)pcm + half; bdl[5] = 0; bdl[6] = len - half; bdl[7] = 1;
    const u32 SD = out_sd;
    W8(SD + 0, (u8)(R8(SD + 0) | 0x01));        /* SRST */
    u32 guard = 100000;
    while (!(R8(SD + 0) & 1) && guard--) { }
    W8(SD + 0, (u8)(R8(SD + 0) & ~0x01u));
    guard = 100000;
    while ((R8(SD + 0) & 1) && guard--) { }
    W32(SD + 0x18, (u32)(uptr)bdl);             /* BDPL */
    W32(SD + 0x1C, 0);                          /* BDPU */
    W32(SD + 0x08, len);                        /* CBL */
    W16(SD + 0x0C, 1);                          /* LVI */
    W16(SD + 0x12, 0x0011);                     /* FORMAT */
    W8(SD + 2, 0x10);                           /* SDCTL.STRM = stream tag 1 */
    W8(SD + 0, (u8)(R8(SD + 0) | 0x02));        /* RUN */
    stream_on = true; stream_len = len;
    serial_text("[HDA] stream len="); serial_hex32(len); serial_text("\r\n");
    return 0;
}

u32 hda_stream_played(void) {
    if (!present || !stream_on) return 0;
    u32 lp = R32(out_sd + 0x04);                /* LPIB */
    return lp > stream_len ? stream_len : lp;
}

void hda_stream_stop(void) {
    if (!present) return;
    W8(out_sd + 0, (u8)(R8(out_sd + 0) & ~0x02u));
    stream_on = false; stream_len = 0;
}

bool hda_stream_active(void) { return present && stream_on; }
