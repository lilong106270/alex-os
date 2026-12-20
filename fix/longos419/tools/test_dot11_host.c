/* Host test for the dot11 soft-MAC core: synthetic frames only. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../src/dot11.h"
#include "../src/wpa2.h"
#include "../src/aes.h"

static void frng(u8 *out, u32 n) { for (u32 i = 0; i < n; i++) out[i] = (u8)(0xA0 + i); }
static u8 ap_ef[512];
static int mk_eapol(const u8 *ptk, const u8 *wmac, const u8 *bssidA,
                    u16 ki, u64 replay, const u8 *nonce,
                    const u8 *kd, u32 kdlen, int with_mic) {
    u8 *ef = ap_ef;
    memset(ef, 0, 512);
    ef[0] = 0x08; ef[1] = 0x02;
    memcpy(ef + 4, wmac, 6); memcpy(ef + 10, bssidA, 6);
    memcpy(ef + 16, bssidA, 6);
    ef[24] = 0xAA; ef[25] = 0xAA; ef[26] = 0x03;
    ef[30] = 0x88; ef[31] = 0x8E;
    u8 *e = ef + 32;
    u32 body = 95 + kdlen;
    e[0] = 2; e[1] = 3; e[2] = (u8)(body >> 8); e[3] = (u8)body;
    e[4] = 2; e[5] = (u8)(ki >> 8); e[6] = (u8)ki;
    e[8] = 16;
    for (int k = 0; k < 8; k++) e[9 + k] = (u8)(replay >> (56 - 8 * k));
    if (nonce) memcpy(e + 17, nonce, 32);
    e[97] = (u8)(kdlen >> 8); e[98] = (u8)kdlen;
    if (kdlen) memcpy(e + 99, kd, kdlen);
    if (with_mic) wpa2_mic(ptk, e, 4 + body, 81, e + 81);
    return (int)(32 + 4 + body);
}

static int fails;
#define CK(name, cond) do { int _ok = (cond); printf("%s: %s\n", name, _ok ? "PASS" : "FAIL"); if (!_ok) fails++; } while (0)

static u8 txbuf[2048]; static u32 txlen; static int txcount;
static u8 cur_ch;
static bool ftx(dot11_t *d, const u8 *f, u32 n) { (void)d; memcpy(txbuf, f, n); txlen = n; txcount++; return true; }
static void fch(dot11_t *d, u8 ch) { (void)d; cur_ch = ch; }

static void mk_beacon(u8 *f, u32 *out_n, const u8 bssid[6], const char *ssid, u8 chan, int secured) {
    memset(f, 0, 512);
    f[0] = 0x80;                       /* beacon */
    memcpy(f + 16, bssid, 6); memcpy(f + 10, bssid, 6);
    f[34] = 0x01; f[35] = secured ? 0x04 : 0x00;   /* capab: ESS (+privacy) */
    if (secured) f[35] |= 0x00, f[34] |= 0x10;
    u32 o = 36;
    f[o++] = 0; f[o++] = (u8)strlen(ssid); memcpy(f + o, ssid, strlen(ssid)); o += (u32)strlen(ssid);
    f[o++] = 1; f[o++] = 4; f[o++] = 0x82; f[o++] = 0x84; f[o++] = 0x8B; f[o++] = 0x96;
    f[o++] = 3; f[o++] = 1; f[o++] = chan;
    if (secured) { f[o++] = 48; f[o++] = 4; f[o++] = 1; f[o++] = 0; f[o++] = 0; f[o++] = 0; }
    *out_n = o;
}

int main(void) {
    static dot11_t d;
    u8 mac[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
    dot11_init(&d, mac, ftx, fch, 0);
    u8 bssidA[6] = { 0xAA, 0, 0, 0, 0, 1 };
    u8 bssidB[6] = { 0xBB, 0, 0, 0, 0, 2 };
    u8 f[512]; u32 n;

    dot11_scan_start(&d);
    CK("SCAN_TX_PROBE", txcount == 1 && txbuf[0] == 0x40);
    mk_beacon(f, &n, bssidA, "SecureAP", 6, 1);
    dot11_rx(&d, f, n, -50);
    mk_beacon(f, &n, bssidB, "CafeNet", 1, 0);
    dot11_rx(&d, f, n, -70);
    mk_beacon(f, &n, bssidB, "CafeNet", 1, 0);      /* duplicate BSSID */
    dot11_rx(&d, f, n, -65);
    CK("SCAN_COUNT", d.net_count == 2);
    CK("SCAN_SECURE", d.nets[0].security == 1 && strcmp(d.nets[0].ssid, "SecureAP") == 0 && d.nets[0].channel == 6);
    CK("SCAN_OPEN", d.nets[1].security == 0 && d.nets[1].rssi_dbm == -65);

    CK("CONNECT_SECURE_REFUSED", dot11_connect(&d, "SecureAP") == false);
    txcount = 0;
    CK("CONNECT_OPEN", dot11_connect(&d, "CafeNet") == true);
    CK("AUTH_SENT", txcount == 1 && txbuf[0] == 0xB0 && d.state == D11_AUTH);
    /* auth response (success): subtype 11, body at 24: alg,seq,status */
    memset(f, 0, 64); f[0] = 0xB0; memcpy(f + 16, bssidB, 6);
    dot11_rx(&d, f, 30, -60);
    CK("ASSOC_SENT", d.state == D11_ASSOC && txbuf[0] == 0x00);
    /* assoc response: capab(2) status(2) aid(2) at 24.. */
    memset(f, 0, 64); f[0] = 0x10; memcpy(f + 16, bssidB, 6);
    f[28] = 5;                          /* AID low byte at offset 28 */
    dot11_rx(&d, f, 30, -60);
    CK("ONLINE", d.state == D11_ONLINE && d.aid == 5);
    /* data round trip */
    u8 out[256]; u8 da[6] = { 1, 2, 3, 4, 5, 6 };
    u32 en = dot11_encap(&d, da, (const u8 *)"hello", 5, 0x0800, out, sizeof(out));
    CK("ENCAP", en == 37 && out[0] == 0x08 && out[1] == 0x01);
    u8 back[256]; u16 et = 0;
    /* build the FromDS twin: FC flags FromDS, addr1=us, addr2=bssid */
    out[1] = 0x02; memcpy(out + 4, mac, 6); memcpy(out + 10, bssidB, 6); memcpy(out + 16, mac, 6);
    long dn = dot11_decap(&d, out, en, back, sizeof(back), &et);
    CK("DECAP", dn == 5 && et == 0x0800 && memcmp(back, "hello", 5) == 0);
    CK("DECAP_BADLLC", dot11_decap(&d, out, 20, back, sizeof(back), &et) == -1);
    dot11_disconnect(&d);
    CK("DISCONNECT", d.state == D11_IDLE);

    /* ---- s97 wpa2 handshake: mock AP on the wpa2 core ---- */
    {
        static dot11_t w;
        u8 wmac[6] = { 0x5C, 0xF3, 0x70, 0x09, 0xA1, 0xB2 };
        dot11_init(&w, wmac, ftx, fch, 0);
        dot11_set_rng(&w, frng);
        dot11_scan_start(&w);
        mk_beacon(f, &n, bssidA, "SecureAP", 6, 1);
        dot11_rx(&w, f, n, -50);
        CK("WPA2_CONNECT_PSK", dot11_connect_psk(&w, "SecureAP", "password") == true);
        memset(f, 0, 64); f[0] = 0xB0; memcpy(f + 16, bssidA, 6);
        dot11_rx(&w, f, 30, -50);
        CK("WPA2_ASSOC_RSN_IE", w.state == D11_ASSOC &&
           memmem(txbuf, txlen, "\x30\x14\x01\x00\x00\x0f\xac\x04", 8) != NULL);
        memset(f, 0, 64); f[0] = 0x10; memcpy(f + 16, bssidA, 6); f[28] = 7;
        dot11_rx(&w, f, 30, -50);
        CK("WPA2_ONLINE_PREKEY", w.state == D11_ONLINE && !w.keys_installed);

        /* AP side keys */
        u8 pmk[32], ptk[64], anonce[32];
        for (int i = 0; i < 32; i++) anonce[i] = (u8)(0x10 + i);
        wpa2_pmk("password", "SecureAP", pmk);
        u8 snonce[32]; for (int i = 0; i < 32; i++) snonce[i] = (u8)(0xA0 + i);
        wpa2_ptk(pmk, bssidA, wmac, anonce, snonce, ptk);

        u8 *ef = ap_ef;
        /* message 1: ACK, no MIC */
        int en1 = mk_eapol(ptk, wmac, bssidA, 0x008A, 1, anonce, NULL, 0, 0);
        txcount = 0;
        dot11_rx(&w, ef, (u32)en1, -50);
        CK("WPA2_MSG2_SENT", txcount == 1 && txbuf[30] == 0x88 && txbuf[31] == 0x8E);
        /* verify msg2 MIC + RSN IE key data */
        {
            u8 *e = txbuf + 32;
            u8 want[16];
            wpa2_mic(ptk, e, txlen - 32, 81, want);
            CK("WPA2_MSG2_MIC", memcmp(want, e + 81, 16) == 0);
            CK("WPA2_MSG2_RSN", e[99] == 0x30 && e[100] == 0x14);
            CK("WPA2_PTK_MATCH", memcmp(w.ptk, ptk, 64) == 0);
        }

        /* message 3: ACK+MIC+install+encrypted, GTK KDE wrapped */
        u8 gtk[16]; for (int i = 0; i < 16; i++) gtk[i] = (u8)(0x40 + i);
        u8 kde[24]; kde[0] = 0xDD; kde[1] = 22;
        kde[2] = 0x00; kde[3] = 0x0F; kde[4] = 0xAC; kde[5] = 0x01;
        kde[6] = 1; kde[7] = 0; memcpy(kde + 8, gtk, 16);
        /* RFC3394 wrap with KEK (test-local, inverse of wpa2_unwrap) */
        u8 wrapped[32];
        {
            aes128_ctx aes; aes128_init(&aes, ptk + 16);
            u8 a[8]; memset(a, 0xA6, 8);
            u8 r[3][8]; memcpy(r, kde, 24);
            for (int j = 0; j < 6; j++)
                for (int i = 0; i < 3; i++) {
                    u8 b[16]; memcpy(b, a, 8); memcpy(b + 8, r[i], 8);
                    aes128_encrypt_block(&aes, b, b);
                    unsigned ctr = 3 * j + i + 1;
                    for (int k = 7; k >= 0; k--) { b[k] ^= (u8)ctr; ctr >>= 8; }
                    memcpy(a, b, 8); memcpy(r[i], b + 8, 8);
                }
            memcpy(wrapped, a, 8); memcpy(wrapped + 8, r, 24);
        }
        int en3 = mk_eapol(ptk, wmac, bssidA, 0x13CA, 2, anonce, wrapped, 32, 1);
        txcount = 0;
        dot11_rx(&w, ef, (u32)en3, -50);
        CK("WPA2_KEYS_INSTALLED", w.keys_installed && w.gtk_len == 16 &&
           memcmp(w.gtk, gtk, 16) == 0);
        CK("WPA2_MSG4_SENT", txcount == 1);

        /* CCMP data round trip: encap (ToDS) then AP-side decrypt check
           via decap of a FromDS twin built by swapping addresses and
           re-encrypting is not possible (PN/AAD differ), so verify
           encap output decrypts with TK through wpa2_ccm directly. */
        u8 out2[256];
        u32 en = dot11_encap(&w, da, (const u8 *)"secret", 6, 0x0800, out2, sizeof(out2));
        CK("WPA2_ENCAP_PROTECTED", en == 32 + 8 + 6 + 8 && out2[1] == 0x41);
        {
            u8 nonce[13], aad[22], plain[64];
            nonce[0] = 0; memcpy(nonce + 1, wmac, 6);
            memset(nonce + 7, 0, 6); nonce[7] = 1;   /* tx_pn starts 1 */
            aad[0] = out2[0]; aad[1] = 0x41;
            memcpy(aad + 2, out2 + 4, 18); aad[20] = 0; aad[21] = 0;
            int ok = wpa2_ccm_decrypt(ptk + 32, nonce, aad, 22,
                                      out2 + 32, 14, out2 + 32 + 14, plain);
            CK("WPA2_CCMP_DECRYPT", ok && memcmp(plain + 8, "secret", 6) == 0);
        }
        /* decap: AP sends CCMP FromDS frame */
        {
            u8 fr[256]; memset(fr, 0, sizeof(fr));
            fr[0] = 0x08; fr[1] = 0x42;
            memcpy(fr + 4, wmac, 6); memcpy(fr + 10, bssidA, 6);
            memcpy(fr + 16, da, 6);
            fr[24] = 1; fr[27] = 0x20;               /* PN=1, key id 0 */
            u8 nonce[13], aad[22], plain[64];
            nonce[0] = 0; memcpy(nonce + 1, bssidA, 6);
            memset(nonce + 7, 0, 6); nonce[7] = 1;
            aad[0] = 0x08; aad[1] = 0x42;
            memcpy(aad + 2, fr + 4, 18); aad[20] = 0; aad[21] = 0;
            memcpy(plain, "\xaa\xaa\x03\x00\x00\x00\x08\x00", 8);
            memcpy(plain + 8, "reply!", 6);
            wpa2_ccm_encrypt(ptk + 32, nonce, aad, 22, plain, 14,
                             fr + 32, fr + 32 + 14);
            u8 back2[256]; u16 et2 = 0;
            long dn = dot11_decap(&w, fr, 32 + 14 + 8, back2, sizeof(back2), &et2);
            CK("WPA2_DECAP_CCMP", dn == 6 && memcmp(back2, "reply!", 6) == 0);
            long dn2 = dot11_decap(&w, fr, 32 + 14 + 8, back2, sizeof(back2), &et2);
            CK("WPA2_DECAP_REPLAY", dn2 == -1);
        }
    }
    printf("DOT11 HOST TEST: %s\n", fails ? "FAIL" : "ALL PASS");
    return fails != 0;
}
