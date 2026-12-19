/* ac97.c - AC97 (ICH) audio backend: mixer bring-up + BDL PCM out. */
#include "ac97.h"
#include "pci.h"
#include "memory.h"
#include "sched.h"
#include "serial.h"
#include "hpet.h"   /* s91: beep deadline off HPET */

static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outl_(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl_(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }

/* NAMBAR (mixer) */
#define MX_RESET   0x00
#define MX_MASTER  0x02
#define MX_PCM     0x18
#define MX_POWER   0x26
/* NABMBAR (bus master), PCM-out channel block at +0x10 */
#define BM_PO_BDBAR 0x10
#define BM_PO_CIV   0x14
#define BM_PO_LVI   0x15
#define BM_PO_SR    0x16
#define BM_PO_CR    0x1B
#define BM_GLOB_CNT 0x2C
#define BM_GLOB_STA 0x30
#define SR_DCH  0x01
#define CR_RUN  0x01
#define CR_RST  0x02

static u16 nam, nabm;
static bool present;
static bool stream_on;      /* o194: PCM stream RUN */
static u32 stream_words;    /* o194: words in the current chunk */
static u32 stream_first;    /* o194: words in BDL entry 0 */
static int volume_pct = 100;
static u32 *bdl;            /* 32 entries x {addr u32, samples u16, ctl u16} */
static u8 *pcm_buf;         /* 128 KiB of generated PCM */
#define PCM_CAP_WORDS 65536u

static void mx_vol_apply(void) {
    int atten = (100 - volume_pct) * 31 / 100;      /* 0 = max .. 31 = -46.5 dB */
    u16 v = (u16)((atten << 8) | atten);
    if (volume_pct <= 0) v |= 0x8000;               /* mute bit */
    outw((u16)(nam + MX_MASTER), v);
}

bool ac97_present(void) { return present; }
int ac97_volume(void) { return volume_pct; }
void ac97_set_volume(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    volume_pct = pct;
    if (present) mx_vol_apply();
}

bool ac97_init(void) {
    static const u16 ids[] = { 0x2415, 0x2425, 0x2445, 0x2485, 0x24C5, 0x27DE };
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *dv = pci_device(i);
        if (!dv || dv->vendor != 0x8086) continue;
        bool m = false;
        for (u32 k = 0; k < sizeof(ids) / sizeof(ids[0]); k++) if (dv->device == ids[k]) m = true;
        if (!m) continue;
        if (!dv->bar_is_io[0] || !dv->bar_is_io[1]) continue;
        nam = (u16)(dv->bars[0] & 0xFFFCu);
        nabm = (u16)(dv->bars[1] & 0xFFFCu);
        if (!nam || !nabm) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x0001 | 0x0004));  /* IO + bus master */
        /* deassert cold reset, then wait for the primary codec */
        outl_((u16)(nabm + BM_GLOB_CNT), 0x00000002u);
        u32 guard = 2000000;
        while (guard--) { if (inl_((u16)(nabm + BM_GLOB_STA)) & (1u << 8)) break; }
        if (!guard) { serial_text("[AC97] codec not ready\r\n"); continue; }
        outw((u16)(nam + MX_RESET), 0);
        guard = 1000000;
        while (guard--) { if ((inw((u16)(nam + MX_POWER)) & 0x0F) == 0x0F) break; }
        u64 bp = pmm_alloc_frames(1);
        u64 pp = pmm_alloc_frames(32);
        if (!bp || !pp) { serial_text("[AC97] no memory\r\n"); return false; }
        bdl = (u32 *)(uptr)bp;
        pcm_buf = (u8 *)(uptr)pp;
        for (int k = 0; k < 256; k++) ((u32 *)pcm_buf)[k] = 0;   /* (buffers are re-filled per beep) */
        mx_vol_apply();
        outw((u16)(nam + MX_PCM), 0x0000);          /* PCM out: 0 dB, unmuted */
        present = true;
        serial_text("[AC97] ready dev=0x"); serial_hex32(dv->device); serial_text("\r\n");
        return true;
    }
    return false;
}

static short sine_q15(u32 phase) {   /* phase 0..1023 -> sine * 32767 */
    static const short T[16] = { 0, 12539, 23170, 30274, 32767, 30274, 23170, 12539,
                                 0, -12539, -23170, -30274, -32767, -30274, -23170, -12539 };
    u32 q = (phase >> 6) & 15, r = phase & 63;
    short a = T[q], b = T[(q + 1) & 15];
    return (short)(a + (int)(((int)b - (int)a) * (int)r / 64));
}

void ac97_beep(u32 freq_hz, u32 ms) {
    if (!present) { serial_text("[AC97] beep: no device\r\n"); return; }
    if (stream_on) ac97_stream_stop();   /* o194: beep shares pcm_buf/bdl[] with the stream */
    u32 frames = 48u * ms;                          /* 48 kHz */
    u32 words = frames * 2;
    if (words > PCM_CAP_WORDS) { words = PCM_CAP_WORDS; frames = words / 2; }
    int amp = 20000 * volume_pct / 100;
    u32 phase = 0, step = freq_hz * 1024 / 48000;
    short *pcm = (short *)(uptr)pcm_buf;
    for (u32 f = 0; f < frames; f++) {
        short s = (short)(sine_q15(phase) * amp / 32767);
        pcm[2 * f] = s; pcm[2 * f + 1] = s;
        phase = (phase + step) & 1023;
    }
    /* one or two BDL entries (samples field is u16 words per entry) */
    u32 first = words > 0xFFFEu ? 0xFFFEu : words;
    bdl[0] = (u32)(uptr)pcm_buf;
    bdl[1] = (first & 0xFFFFu) | (1u << 30);   /* samples (low) + IOC bit in the control half */
    u32 nent = 1;
    if (words > first) {
        bdl[2] = (u32)(uptr)pcm_buf + first * 2;
        bdl[3] = ((words - first) & 0xFFFFu) | (1u << 30);
        nent = 2;
    }
    outb((u16)(nabm + BM_PO_CR), CR_RST);
    for (int g = 0; g < 100000 && (inb((u16)(nabm + BM_PO_CR)) & CR_RST); g++) { }
    outl_((u16)(nabm + BM_PO_BDBAR), (u32)(uptr)bdl);
    outb((u16)(nabm + BM_PO_CIV), 0);
    outb((u16)(nabm + BM_PO_LVI), (u8)(nent - 1));
    outw((u16)(nabm + BM_PO_SR), 0x1C);             /* clear status latches */
    outb((u16)(nabm + BM_PO_CR), CR_RUN);
    /* completion: PICB counts down to 0 as samples are consumed */
    u64 per10 = hpet_per10();
    u64 h_end = per10 ? hpet_counter() + per10 * (u64)(ms / 10 + 400) : 0;
    u64 guard2 = 200000000ull;
    u16 picb0 = inw((u16)(nabm + 0x18));
    while (guard2-- && (!per10 || hpet_counter() < h_end)) {
        if (inw((u16)(nabm + 0x18)) == 0) {
            outb((u16)(nabm + BM_PO_CR), 0);
            serial_text("[AC97] beep done\r\n");
            return;
        }
    }

    outb((u16)(nabm + BM_PO_CR), 0);
    serial_text("[AC97] beep timeout sr="); serial_hex32(inb((u16)(nabm + BM_PO_SR)));
    serial_text(" picb="); serial_hex32(inw((u16)(nabm + 0x18)));
    serial_text(" picb0="); serial_hex32(picb0); serial_text("\r\n");
}

/* ---- o194: PCM stream ---- */
int ac97_stream_begin(u32 rate, u32 ch, u32 bits) {
    if (!present) return -2;
    if (rate != 48000 || ch != 2 || bits != 16) return -1;
    stream_on = false; stream_words = 0; stream_first = 0;
    return 0;
}

int ac97_stream_write(const u8 *data, u32 len) {
    if (!present || !data || len == 0 || len > PCM_CAP_WORDS * 2) return -1;
    u32 words = len / 2;
    for (u32 i = 0; i < len; i++) pcm_buf[i] = data[i];
    u32 first = words > 0xFFFEu ? 0xFFFEu : words;
    bdl[0] = (u32)(uptr)pcm_buf;
    bdl[1] = (first & 0xFFFFu) | (1u << 30);
    u32 nent = 1;
    if (words > first) {
        bdl[2] = (u32)(uptr)pcm_buf + first * 2;
        bdl[3] = ((words - first) & 0xFFFFu) | (1u << 30);
        nent = 2;
    }
    outb((u16)(nabm + BM_PO_CR), CR_RST);
    for (int g = 0; g < 100000 && (inb((u16)(nabm + BM_PO_CR)) & CR_RST); g++) { }
    outl_((u16)(nabm + BM_PO_BDBAR), (u32)(uptr)bdl);
    outb((u16)(nabm + BM_PO_CIV), 0);
    outb((u16)(nabm + BM_PO_LVI), (u8)(nent - 1));
    outw((u16)(nabm + BM_PO_SR), 0x1C);
    outb((u16)(nabm + BM_PO_CR), CR_RUN);
    stream_on = true; stream_words = words; stream_first = first;
    serial_text("[AC97] stream words="); serial_hex32(words); serial_text("\r\n");
    return 0;
}

u32 ac97_stream_played(void) {
    if (!present || !stream_on) return 0;
    if (inb((u16)(nabm + BM_PO_SR)) & SR_DCH) return stream_words * 2;
    u32 civ = inb((u16)(nabm + BM_PO_CIV));
    u32 picb = inw((u16)(nabm + 0x18));    /* remaining samples, current entry */
    u32 played_words;
    if (civ == 0) played_words = stream_first > picb ? stream_first - picb : 0;
    else played_words = stream_first + ((stream_words - stream_first) > picb ? (stream_words - stream_first) - picb : 0);
    if (played_words > stream_words) played_words = stream_words;
    return played_words * 2;
}

void ac97_stream_stop(void) {
    if (!present) return;
    outb((u16)(nabm + BM_PO_CR), 0);
    stream_on = false; stream_words = 0; stream_first = 0;
}

bool ac97_stream_active(void) { return present && stream_on; }
