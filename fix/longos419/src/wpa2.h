/* wpa2.h - WPA2-PSK supplicant crypto core (stage 97, P7 breadth).
 * Pure functions over the existing AES/SHA1 primitives; no hardware
 * access, host-testable (tools/test_wpa2_host.c). Covers the PSK
 * key hierarchy: PBKDF2-HMAC-SHA1 PMK, PRF PTK, EAPOL-Key MIC
 * (descriptor version 2: HMAC-SHA1-128), RFC 3394 GTK unwrap, and
 * AES-CCM for CCMP. WPA3 SAE is a follow-on, not claimed here. */
#ifndef LONGOS_WPA2_H
#define LONGOS_WPA2_H
#include "types.h"

/* PMK = PBKDF2-HMAC-SHA1(passphrase, SSID, 4096, 32). */
void wpa2_pmk(const char *passphrase, const char *ssid, u8 pmk[32]);

/* PTK = PRF-512(PMK, "Pairwise key expansion",
 *   min(AA,SPA)||max(AA,SPA)||min(ANonce,SNonce)||max(ANonce,SNonce)).
 * Layout: KCK[0..16) KEK[16..32) TK[32..48) (CCMP), rest spare. */
void wpa2_ptk(const u8 pmk[32], const u8 aa[6], const u8 spa[6],
              const u8 anonce[32], const u8 snonce[32], u8 ptk[64]);

/* EAPOL-Key MIC, descriptor version 2: HMAC-SHA1(KCK, frame with the
 * MIC field zeroed) truncated to 16 bytes. mic_off = offset of the
 * MIC field inside frame. */
void wpa2_mic(const u8 kck[16], const u8 *frame, u32 len, u32 mic_off,
              u8 mic[16]);

/* RFC 3394 AES key unwrap with KEK. wrapped length must be a
 * multiple of 8 and >= 16; returns plaintext length or -1 on
 * integrity failure. */
long wpa2_unwrap(const u8 kek[16], const u8 *wrapped, u32 wlen, u8 *out);

/* AES-CCM (SP 800-38C) as used by CCMP: nonce 13 bytes, tag 8.
 * encrypt: out = ciphertext (len bytes), tag written to mic[8].
 * decrypt: verifies tag, returns false on mismatch. */
void wpa2_ccm_encrypt(const u8 key[16], const u8 nonce[13],
                      const u8 *aad, u32 aad_len,
                      const u8 *plain, u32 len, u8 *out, u8 mic[8]);
bool wpa2_ccm_decrypt(const u8 key[16], const u8 nonce[13],
                      const u8 *aad, u32 aad_len,
                      const u8 *cipher, u32 len, const u8 mic[8], u8 *out);

#endif
