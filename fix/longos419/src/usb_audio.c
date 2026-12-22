#include "usb_audio.h"
#ifndef LONGOS_HOST_TEST
#include "xhci_hid3.h"
#include "serial.h"
#endif

bool usb_audio_scan_config(const u8 *p, u32 n, usb_audio_info_t *out) {
    if (!p || !out) return false;
    for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0;
    bool in_stream = false; u8 cur_iface = 0, cur_alt = 0;
    bool have_ctrl = false;
    for (u32 pos = 0; pos + 2 <= n;) {
        u8 l = p[pos], t = p[pos + 1];
        if (l < 2 || pos + l > n) break;
        if (t == 4 && l >= 9) {                    /* interface */
            cur_iface = p[pos + 2]; cur_alt = p[pos + 3];
            if (p[pos + 5] == 1 && p[pos + 6] == 1) { have_ctrl = true; out->ctrl_iface = cur_iface; in_stream = false; }
            else if (p[pos + 5] == 1 && p[pos + 6] == 2) { in_stream = true; }
            else in_stream = false;
        } else if (in_stream && t == 0x24 && l >= 7 && p[pos + 2] == 1) {
            /* s112: AS_GENERAL subtype=1 (was 2): bTerminalLink +3,
             * bDelay +4, wFormatTag +5 (1=PCM) */
            if ((p[pos + 5] | (p[pos + 6] << 8)) == 1) {
                out->stream_iface = cur_iface; out->alt = cur_alt;
            }
        } else if (in_stream && t == 0x24 && l >= 8 && p[pos + 2] == 2) {
            /* s112: FORMAT_TYPE subtype=2 (was 3): bFormatType+3
             * bNrChannels+4 bSubframeSize+5 bBitResolution+6
             * bSamFreqType+7, then 3-byte rates */
            if (p[pos + 3] == 1) {
                out->channels = p[pos + 4];
                out->subframe = p[pos + 5];
                out->bits = p[pos + 6];
                if (p[pos + 7] >= 1 && l >= 11)
                    out->rate = p[pos + 8] | ((u32)p[pos + 9] << 8) | ((u32)p[pos + 10] << 16);
            }
        } else if (in_stream && t == 5 && l >= 7) { /* endpoint */
            u8 addr = p[pos + 2], attr = p[pos + 3] & 3;
            u16 mps = (u16)(p[pos + 4] | ((p[pos + 5] & 7) << 8));
            if (attr == 1 && !(addr & 0x80) && mps) {   /* isoc OUT */
                out->out_addr = addr; out->out_mps = mps;
                out->interval = p[pos + 6];
                out->stream_iface = cur_iface; out->alt = cur_alt;
            }
        }
        pos += l;
    }
    out->found = have_ctrl && out->out_addr && out->channels && out->subframe;
    return out->found;
}

#ifndef LONGOS_HOST_TEST
static struct { bool ready; int ep_idx; usb_audio_info_t info; u32 slot; } ua;
static u8 ua_buf[65536] __attribute__((aligned(64)));

bool usb_audio_present(void) { return ua.ready; }

u32 usb_audio_tone(u32 freq_hz, u32 ms) {
    if (!ua.ready || !freq_hz) return 0;
    u32 rate = ua.info.rate ? ua.info.rate : 48000;
    u32 frame = (u32)ua.info.channels * ua.info.subframe;
    if (!frame) return 0;
    u32 bytes_per_ms = rate * frame / 1000;
    u32 total = bytes_per_ms * ms;
    if (total > sizeof ua_buf) total = sizeof ua_buf;
    total -= total % frame;
    /* square-ish sine approximation: triangle wave, 16-bit samples
     * (subframe 2) or 8-bit; other widths silence-padded pattern */
    u32 period = rate / freq_hz; if (!period) period = 1;
    for (u32 i = 0; i < total; i += frame) {
        u32 ph = (i / frame) % period;
        int v = ph < period / 2 ? (int)(ph * 24000 / (period / 2 + 1)) - 12000
                                : 12000 - (int)((ph - period / 2) * 24000 / (period / 2 + 1));
        for (u32 ch = 0; ch < ua.info.channels; ch++) {
            u8 *s = ua_buf + i + ch * ua.info.subframe;
            if (ua.info.subframe >= 2) { s[0] = (u8)v; s[1] = (u8)(v >> 8); }
            else s[0] = (u8)(128 + (v >> 8));
            for (u32 b = 2; b < ua.info.subframe; b++) s[b] = 0;
        }
    }
    u32 done = xhci_hid3_isoc_xfer(ua.ep_idx, ua_buf, total, ua.info.out_mps);
    serial_text("[USB AUDIO] tone completions="); serial_hex32(done);
    serial_text(" bytes="); serial_hex32(total); serial_text("\r\n");
    return done;
}

/* s124 PCM stream over the isoc OUT endpoint. Submission is
 * synchronous (xhci_hid3_isoc_xfer spins for completions), so
 * played tracks completed bytes of the current stream. */
static bool ua_stream_on;
static u32 ua_stream_played;
int usb_audio_stream_begin(u32 rate, u32 ch, u32 bits) {
    if (!ua.ready) return -2;
    if (ch != ua.info.channels || bits != ua.info.bits ||
        ua.info.subframe != 2 ||
        (ua.info.rate && rate != ua.info.rate)) return -1;
    ua_stream_on = true; ua_stream_played = 0;
    return 0;
}
int usb_audio_stream_write(const u8 *data, u32 len) {
    if (!ua.ready || !ua_stream_on || !data || !len) return -1;
    u32 done = xhci_hid3_isoc_xfer(ua.ep_idx, (void *)data, len, ua.info.out_mps);
    u32 bytes = done * ua.info.out_mps;
    if (bytes > len) bytes = len;
    ua_stream_played += bytes;
    return bytes == len ? 0 : -1;
}
u32 usb_audio_stream_played(void) { return ua_stream_played; }
void usb_audio_stream_stop(void) { ua_stream_on = false; }
bool usb_audio_stream_active(void) { return ua_stream_on; }

bool usb_audio_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || ua.ready) return false;
    usb_audio_info_t info;
    if (!usb_audio_scan_config(d->config_raw, d->config_len, &info)) {
        if (d->iface_info.class_code == 1) {
            serial_text("[USB AUDIO] scan FAIL cfglen="); serial_hex32(d->config_len);
            serial_text(" ctrl="); serial_hex32(info.ctrl_iface);
            serial_text(" stream="); serial_hex32(info.stream_iface);
            serial_text(" alt="); serial_hex32(info.alt);
            serial_text(" ep="); serial_hex32(info.out_addr);
            serial_text(" ch="); serial_hex32(info.channels);
            serial_text(" sub="); serial_hex32(info.subframe);
            serial_text(" rate="); serial_hex32(info.rate); serial_text("\r\n");
        }
        return false;
    }
    serial_text("[USB AUDIO] UAC1 stream="); serial_hex32(info.stream_iface);
    serial_text(" alt="); serial_hex32(info.alt);
    serial_text(" ep="); serial_hex32(info.out_addr); serial_text("/"); serial_hex32(info.out_mps);
    serial_text(" ch="); serial_hex32(info.channels);
    serial_text(" bits="); serial_hex32(info.bits);
    serial_text(" rate="); serial_hex32(info.rate); serial_text("\r\n");
    if (info.alt &&
        !xhci_hid3_control(d->slot, 0x01, 0x0B, info.alt, info.stream_iface, 0, 0, false)) {
        serial_text("[USB AUDIO] FAIL set-interface\r\n"); return false;
    }
    /* SET_CUR sampling frequency on the endpoint (UAC1 5.2.3.2):
     * bmRequestType 0x22, bRequest 0x01, wValue 0x0100, wIndex ep */
    if (info.rate) {
        static u8 rb[3];
        rb[0] = (u8)info.rate; rb[1] = (u8)(info.rate >> 8); rb[2] = (u8)(info.rate >> 16);
        if (!xhci_hid3_control(d->slot, 0x22, 0x01, 0x0100, info.out_addr, rb, 3, false))
            serial_text("[USB AUDIO] sampling-freq SET_CUR refused (continuing)\r\n");
    }
    ua.ep_idx = xhci_hid3_add_isoc(d->slot, info.out_addr, info.out_mps, info.interval, false);
    if (ua.ep_idx < 0) { serial_text("[USB AUDIO] FAIL isoc endpoint setup\r\n"); return false; }
    ua.info = info; ua.slot = d->slot; ua.ready = true;
    serial_text("[USB AUDIO] PASS\r\n");
    return true;
}
#endif
