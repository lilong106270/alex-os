/* Host test for the dot11 soft-MAC core: synthetic frames only. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../src/dot11.h"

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
    printf("DOT11 HOST TEST: %s\n", fails ? "FAIL" : "ALL PASS");
    return fails != 0;
}
