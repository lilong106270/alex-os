# O32 design notes — Online accounts (mail account + IMAP verify)

Standing scope from the user route: an Accounts settings page backed by
a real subsystem. No TLS exists in the kernel, so no OAuth and no
Gmail-class providers; the honest deliverable is a mail account whose
credentials are verified by a REAL IMAP conversation (plaintext port
143): connect, greeting, LOGIN, SELECT INBOX, read the EXISTS count,
LOGOUT. The page and the report state the plaintext boundary plainly.

## Data model (src/accounts.c/h)

One mail account: display name, email, IMAP host, port, username,
password. Persisted in /ACCOUNTS.TXT on the data volume as key=value
(same mechanism as /SYS.CFG). Plaintext at rest — stated on the page
("密码明文保存在本机数据卷, 与 PIN 同一威胁模型") and in the report.
accounts_load() at first GUI use (like cfg_load retry in wm_poll);
accounts_save(), accounts_clear(), accounts_configured().

## IMAP client (src/imap.c/h, on the net.c TCP API)

    int imap_verify(const acct, char *err, u32 errcap, u32 *exists);
Flow: tcp connect (host resolved via DNS or dotted quad) -> expect
"* OK" greeting -> "a LOGIN \"user\" \"pass\"" -> tagged OK/NO/BAD ->
"a SELECT INBOX" -> scan lines for "* <n> EXISTS" -> "a LOGOUT".
Timeouts on every wait (RTC seconds); any failure returns a short
error tag ("connect", "greeting", "login", "select", "timeout").
Synchronous: runs on the Verify click; worst case a few seconds of
blocked GUI — acceptable for v1, noted in the report.

## Settings page (index 14, "账户")

Window height 464 -> 496, sidebar bound 422 -> 450 (rows to index 14).
- 未配置: "尚未添加账户" + 添加账户 button.
- 已配置: email, host:port, user; buttons 验证连接 Verify / 清除账户.
- Verify result line: "验证成功: 收件箱 N 封" or "验证失败: <tag>".
Credential entry reuses the prm prompt as a 4-step chain
(prm_kind 2..5: email -> host -> user -> password; port fixed 143
unless the host field carries "host:port"). The password step masks
input (new prm_mask flag, asterisks) and the value is never logged.
Enter on the last step saves via accounts_save() + wm_log("account set")
— the password itself never reaches the log/serial.

## Acceptance

Host: tools/test_imap_host.c — the response parser (greeting/LOGIN/
EXISTS extraction, error tags) against canned transcripts.
QEMU: tools/qemu_o32_test.py with a fixture IMAP server on the host
(Python, real IMAP dialogue, port 1143 on 10.0.2.2 — the same pattern
as the store catalog fixture): script the guest through the prompt
chain (type email/host:port/user/pass via sendkey — password through
the masked prompt), click Verify, assert serial "[IMAP] inbox n=42"
(the fixture's EXISTS value) and the page result ink; reboot and
assert the account survived (page shows configured state); clear the
account from the page. Plus BOOT/STORAGE/POWEROFF.

Serial evidence (never the password): "[IMAP] connect <host>:<port>",
"[IMAP] login ok", "[IMAP] inbox n=<N>", "[IMAP] fail <tag>".

## Boundaries for the report
- Plaintext IMAP (143) only; no TLS, no OAuth — modern providers
  (Gmail/Outlook) refuse plaintext and are out of scope by physics,
  not by choice. STARTTLS needs a TLS stack (future work).
- Password stored plaintext on the local volume (documented); masked
  on screen; never written to logs.
- One account; verify-only (no mail reading/sending in this version).
