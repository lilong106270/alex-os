# o212 TLS 会话恢复与 0-RTT — 验收报告

> **状态：收官。** 主验收 run6 **49/49 PASS**；B3（TLS 1.2 session-ID 恢复）与 B4（0-RTT 响应体）两个真失败均已破案并修复（fix9／fix8），快测与 run6 双重验证通过；门禁六套 **56/56**；settle 复核 o197 60/60、o199 30/30、o200 24/33（与 o211 一致的已知差距）；install **17/17**；20 站小样本 **A2/B2、halt 0**。同族 halt 仍 24 例（本轮新增 1 例，见 §3），无新增开机必现问题。

- 被测构建：`build/BOOTX64.EFI`，6,105,088 B，sha256 `4f7ffcea91171cdc86f050c63f676e021405df3f3054590508ec71c47086cfb9`（fix9 构建；首建 `f50a66d1…`，与 derive_slots.py 重建后之差仅 PE 时间戳，构建不可字节复现）。
- 签名槽（marker 搜索各恰 1 次命中＋fresh map＋节表算术三法一致）：CABND `0x5cee90`、FONT `0x5cef10`（与 fix7/fix8 定值一致，布局未移位，cabnd.h 未动）。
- 主验收：`~/workspace/.scratch-o61/o212-run6-state/`（RESULT.txt：`RESULT: 49/49 PASS`，513 B）。
- 检查点：`~/workspace/.scratch-o61/o212/checkpoint.md`（含 fix1–fix9、run1–run6、B3/B4 破案全过程）。
- 测试站：`~/workspace/.scratch-o61/o212-site/server.py`（21201–21207）；harness：`tools/qemu_o212_test.py`。

## 1. 实现总览（fix1–fix9，源码在位已 grep 核实）

- **会话票据表**（`src/tls.c`，`tls_tkt_lock` 叶子锁，只包纯内存操作）：TLS 1.3 / TLS 1.2 各 4 条，键为 host＋suite（无端口——跨端口同 host 会互相覆盖票据，仅损失恢复、回落全握手，见 §7）；内存态，不落盘；`tls_sess_ensure_init` 显式清零（本启动链不保证 .bss 清零）。
- **ClientHello 扩展**：PSK（1.3，含 binder）、session-id（1.2）、early_data；1.2 简化握手（`tls12_derive_from_master` 分拆＋`tls12_send_abbr_fin`）；store/lookup/clear/dump；诊断行 `[TLS] resumed=/0rtt/ticket`；shell 命令 `tls0rtt on|off`、`tls tickets`、`tls clear`。
- **TLS 1.3 侧**（`src/tls13.c`）：SH 的 PSK 选择、early secret、无 Cert 飞行、EE early_data → early_accepted、EOE、resumption 密钥、NST 解析存票、early_setup/early_write。0-RTT 默认关（`tls0rtt on` 才开）。
- **fix1**：PSK identity 补 4 字节 obfuscated_ticket_age（RFC 8446 §4.2.11）。
- **fix2**：binder 哈希须在 ext_len 写回之后算（static 缓冲残值曾致 transcript 不一致、站端 BINDER_DOES_NOT_VERIFY）。
- **fix3**：1.2 pool 路径简化握手 Finished 须在消费 SH 之后发（曾致站端 DIGEST_CHECK_FAILED）。
- **fix4→fix5**：fix4 改错方向；fix5 四处根因（RFC 8446 原文＋NIST ACVP 向量＋RFC 8448 §4 双锚）：fix5a resumption 标签应为 `"res master"`；fix5b binder 截断点为 binder_val_off-3 且头长度取完整值；fix5c binder_key 上下文须为 Hash("")（空串哈希）而非 0 字节；fix5d binder 须先 Expand-Label(binder_key,"finished","") 得 finished key 再 HMAC。
- **fix6**（run4 后）：fix6a abbreviated 路径发己方 Finished 前快照 hd（验服务端 Finished 时用快照）；fix6b WS 路径 CH 只报 http/1.1；fix6c B4 feeder 改行首 `^GET /early` 计数（后证为误诊，见 §6）。
- **fix7 EMS**（RFC 7627）：CH 报 EMS 扩展 type 23（空）、SH 扫描识别回显→ems_ok、derive_keys 协商时用 EMS 派生（master＝PRF(premaster,"extended master secret",session_hash)）。源码核实：`tls_ext_has_ems`、CH 扩展 23、`tls_prf(...,"extended master secret",...)` 均在位。
- **fix8 EOE 加密 epoch**（B4 根因，见 §6）：EndOfEarlyData 须走 early 写 epoch 而非 handshake 写 epoch。`src/tls13.c:1013`（legacy）`t13_write_record(&s->hs13_ewr, 22, eoe, 4)`→`&s->hs13_eearly`；`:1311`（pool）`&wr`→`&tls_cur_sess->hs13_eearly`；Finished 两处不动（修后自然成为 handshake seq 0）。补丁脚本 `~/workspace/.scratch-o61/o212/patch_fix8.py`（3 处 assert 各恰 1 次）。
- **fix9 简化握手 Finished 延后**（B3 根因，见 §5）：1.2 abbreviated 路径的客端 Finished 改在服务端 Finished 消费之后才发（转录本须含服务端 Finished）。两驱动同款重排——SH 分支只快照 abbr_hd＝SHA256(CH+SH)（供验服务端 Finished）、不发客端 Finished；WAIT_FIN／服务端 Finished 段消费后（转录本已为 CH+SH+ServerFinished）再调 `tls12_send_abbr_fin`；该函数去掉快照（改由 SH 分支做）。完整握手不动（客端 Finished 仍先发）。补丁脚本 `~/workspace/.scratch-o61/o212/patch_fix9.py`（8 处 assert 各恰 1 次）。

## 2. 主验收 run6：49/49 PASS

`python3 tools/qemu_o212_test.py run6`，6 boot，单轮约 27 分钟；全轮 halt 签名 0；QEMU 零残留。逐项（RESULT.txt 原文）：

| Boot | 内容 | 结果 |
|---|---|---|
| B1 | 1.3 wss 恢复（21203） | 全过。resumed `['0','psk','psk']`，conns `[(2,0),(3,1),(4,1)]`；STK tid1 54376（<192 KiB）；halt 0 |
| B2 | 1.3 legacy 恢复（21205） | 全过。resumed `['0','psk']`，conns `[(6,0),(7,1)]`，R13-OK x2；halt 0 |
| B3 | 1.2 session-ID 恢复（21204） | **全过（fix9）**。resumed `['0','sid']`，conns `[(8,0),(9,1)]`（服务端 reused=1），R12-OK x2；halt 0。见 §5 |
| B4 | 0-RTT（s_server 21207） | **全过（fix8）**。accepted=1、EARLY-OK x2、feeder sent=2、early-data-logged；halt 0。见 §6 |
| B5 | 拒票回落（21203/21206） | 全过。resumed `['0','0']`，21203 conns `[(10,0)]`、21206 conns `[(11,0)]`，R13-OK x1，reused06=0；halt 0 |
| B6 | h2 恢复（21203，含 130 s h2conn TTL 等待） | 全过。resumed `['0','psk']`，conns `[(12,0),(14,1)]`，2 beacons；STK tid1 56000；halt 0 |

注：harness 打印行有两处双转义 bug（`r'\\[TLS\\] ticket stored'` 与 `r'\\[TLS\\] 0rtt sent'` 永不匹配，故 B2 打印 "stored x0"、B4 打印 "0rtt sent x0"、RESULT.txt 内 `b4_0rtt_sent=0` 同款假象），检查行用单转义、串口实测均有值（B2 ticket stored x3、B4 0rtt sent x1、`[TLS] 0rtt sent bytes=0x3A`），检查均通过。打印 bug 不影响裁决，但应修（harness 债）。

run5 对照：46/49（B3 2 项、B4 1 项失败）。run6 相对 run5 的改进：B3（fix9）与 B4（fix8）全部修复，49/49。

## 3. 同族 halt 扫描

run6 六 boot STK＋八模式扫描全部 0（B1/B6 有 STK 行，tid1 最大 56,000 B，远低于 192 KiB 上限；B2–B5 无 STK 行、只计 halt 检查）。门禁六套、settle 三套、install、20 站样本各轮 halt 签名亦全部 0。**同族 halt 现 24 例**（o211 末 23 例＋本轮新增 1 例）：

- **#24**（b4tap boot1，B4 tap 对拍期间）：B4 全部检查完成后（末行 TLSGET ok 行 887、EARLY-OK 行 894、0rtt disabled 行 985）于空闲 beat 刷屏期间 halt：行 1058 park-offstack me=3 tidx=0x44 rip=0x3331B955 **fa=0x3FE66300**（o152 定案签名，UEFI 栈）、行 1076 park-offstack fa=0x47DCE60、行 1094 bad-faddr faddr=0x47DCE60 rip=0x33209892、行 1150 `[SFRAME] halting`（其间 SWHIST 在 tid 0x44↔0x05 间往复）。B4 结论不受影响（全部检查在 halt 前完成）；B4FIX8 快测 boot 与 run6 B4 boot 的 halt 均为 0，属偶发。证据：`results/o212-b4tap-halt-serial.log`（75,001 B）。不阻塞收官。

## 4. B3 之前的状态（run5，见检查点）

- B1 beacon（WS 在协商出 h2 的连接上发明文 HTTP/1.1 Upgrade，站端 bad preface）——fix6b 已修，run5 已过。
- B3（2 项，abbreviated Finished transcript 问题）——fix6a 收至 2 项失败（客机侧 resumed 已稳，服务端拒收未解），**fix9 根因已破并修复，见 §5**。
- B4 feeder（1 项 harness bug）——fix6c 已修计数，但 run5 同签名复现；§6 定案为客机真 bug（EOE 加密 epoch 错），**fix8 已修**。

## 5. B3：TLS 1.2 session-ID 恢复——根因已破，fix9 已修复并验证

**结论：B3 已解决。根因是客端 Finished 的转录本漏了服务端的 Finished（RFC 5246 §7.4.9＋§7.3）；fix9 把客端 Finished 延后到服务端 Finished 消费之后才发；B3 快测 5/5＋run6 B3 全过，服务端 reused=1、R12-OK x2。**

### 5.1 假 PASS 的纠正（run5 前已定案，仍有效）

- B3 的早期 "PASS"（b3min2/b3ss，对 Python 最小站与 stock s_server）均为**假阳性**：verdict 只看客机侧 `resumed kinds==["0","sid"]`＋`[TLSGET] ok` marker——这两项在服务端拒收 Finished 时照样出现。实读三份 s_server state 目录串口原文，leg-2 均为 `[TLSGET] ok bytes=00000000`。**教训：B3 类裁决必须以站端 reused 日志＋响应体字节数为准；只看客机侧 resumed/marker 是假阳性判据。** b3_test.py／b3min2_test.py／b3c_test.py 的 VERDICT 均有此缺陷，勿再引用。
- run5 复现：站端 `server.log`：`TLS conn=9 port=21204 HS-FAIL err [SSL: DIGEST_CHECK_FAILED] digest check failed (_ssl.c:1000)`；客机 leg-2 0 字节、R12-OK x1。

### 5.2 隔离与取证（证据 `~/workspace/.scratch-o61/o212/b3-evidence/`）

- **C 语言对照服务器**（b3c_server.c，直连 OpenSSL 3.0.13）：plain / default-ciphers / sslike（--op-all --sid-ctx s_server --no-ticket --smodes）三变体**全部 FAIL**（每变体 conn 1 reused=0、conn 2 DIGEST_CHECK_FAILED、leg-2 0 字节、R12-OK x1）。s_server 与 C 服务器的选项／模式／cipher list／sid-ctx／阻塞 I/O 均不是区分因素。
- **s_client 对照**：用客机完全相同的 3 套件列表＋-tls1_2＋-alpn http/1.1 对 C 服务器两 leg，conn 4 reused=1、R12-OK x2，**全通**。cipher 列表不是触发因素。
- **gdb 决定性取证**（CRYPTO_memcmp len==12 断点，gdb-out.log）：leg-1 received == expected == `caaec174bf4b6eec6881a9df`（逐字节相同，验过）；leg-2 received（客机 vd）=`e00d1adbc11c5408310c9ea5`，expected（服务端期望）=`068c383cb08efb6db5d7c037`，**不同**——DIGEST_CHECK_FAILED 的直接证据。
- 客机 vd 与宿主侧 PRF 验证一致：`PRF(站端 master, "client finished", SHA256(tap CH2+SH2))`＝e00d1adb…（find_transcript.py 重算吻合；keylog 两 leg master 相同 447637d6…；GCM 解密 Finished 成功，AAD 长度口径须为明文 16 字节）。**客机 Finished 对 SHA256(CH2+SH2) 这个转录本是正确的——但转录本本身是错的。**
- **已排除**：EMS、cipher 列表、ALPN（有／无均失败）、TLS 1.3 扩展、ETM、票据扩展、服务端选项／模式／cipher 串、阻塞 vs 非阻塞 I/O、sid-ctx 取值、证书链形状。

### 5.3 根因：转录本漏了服务端的 Finished

重读 b3-evidence/brute_transcript.py 的候选清单，发现约 30 候选里**漏了 CH2+SH2+ServerFinished**。RFC 5246 §7.4.9：Finished 的 verify_data 覆盖"截至本消息之前全部握手消息"；§7.3 简化握手时序里服务端的 Finished 在客机 Finished 之前发出（与完整握手相反，完整握手里客机 Finished 先发、故不含服务端 Finished）。用 b3-evidence/tap-gdb.log＋keylog-gdb.txt 宿主验算：服务端 Finished 消息可无解密构造（其 vd＝PRF(master,"server finished",SHA256(CH2+SH2))，run4 已验证正确）→ **PRF(master,"client finished",SHA256(CH2+SH2+ServerFinished))＝068c383cb08efb6db5d7c037，与 gdb CRYPTO_memcmp len==12 断点抓到的服务端期望值逐字节相同**；客机所发 e00d1adb…＝PRF(同一 master,"client finished",SHA256(CH2+SH2))，即客机转录本漏了服务端的 Finished。

客机侧机制：legacy 驱动 tls12_hs_step 与 pool 驱动 tls_connect 均在收到 SH、回显 session id 命中后立即调 `tls12_send_abbr_fin` 发 CCS＋客机 Finished（当时 hs_hash 只有 CH+SH），再进 WAIT_FIN 读服务端 CCS＋Finished 并用 fix6a 快照 abbr_hd（CH+SH）验签。完整握手无此问题（客机 Finished 本就先于服务端 Finished 发出，转录本不含它是对的）。EMS 是红鲱鱼（fix7 已加，与本根因无关）；s_client 通是因为它等服务端 Finished 后才算 vd。

### 5.4 fix9 与验证

- **fix9**（patch_fix9.py，8 处 assert 各恰 1 次）：两驱动同款重排——①SH 分支：consume SH 后快照 abbr_hd＝SHA256(CH+SH)（`sha256_final(&snap, s->abbr_hd)`／pool 用 `tls_cur_sess->abbr_hd`），置 abbr_hd_valid，不发 Finished，进 WAIT_FIN；②WAIT_FIN／服务端 Finished 段：读服务端 CCS＋Finished、用 abbr_hd 验签、consume（hs_hash 变为 CH+SH+ServerFinished）后**再调 `tls12_send_abbr_fin`**（vd 随之正确）；③`tls12_send_abbr_fin` 本身去掉快照（注释改为 fix9 说明：调用方保证转录本已含服务端 Finished）；④tls_sess.h 的 abbr_hd 注释同步更正；⑤pool 验签注释的快照归属同步更正。调用点现为两处：legacy WAIT_FIN（tls.c 约:1613，`if (s->sid12_resumed)` 守卫防完整路径重复发送）与 pool Finished 消费后（tls.c 约:1897，`if (abbr12)`）；完整路径的 CKE 发送位置不动。
- **B3 快测** `~/workspace/.scratch-o61/o212/b3fix9_test.py`（复用 harness 的 Boot/ctl，独立状态目录 o212-b3fix9-state；verdict 用服务端口径）：**5/5 PASS**（RESULT.txt 在盘）。resumed kinds=['0','sid']、21204 conns=[(2,0),(3,1)]（服务端 reused=1）、R12-OK x2、两 tlsget marker 全 True、halt 0。服务端日志无 DIGEST_CHECK_FAILED。首跑 1/5 FAIL 是测试侧站崩（见 §10），非产品。
- **run6 B3**：resumed ['0','sid']、conns [(8,0),(9,1)]、R12-OK x2、halt 0（见 §2）。

## 6. B4：0-RTT——根因已破，fix8 已修复并验证

**结论：B4 已解决。根因是客机把 EndOfEarlyData 用 handshake epoch 而非 early epoch 加密（tls13.c:1013/:1311）；fix8 改走 early 写 epoch；B4 快测 8/8＋record tap 对拍 20/20＋run6 B4 全过。**

### 6.1 run5 现象

- 客机 leg-1（0-RTT 关）：握手 ok、TLSGET ok 91 B（EARLY-OK），票据已存（串口 `[TLS] ticket stored … max_early=0x4000` ×2）。
- 客机 leg-2（0-RTT 开）：0rtt sent 58 B、handshake ok resumed=psk、accepted=1、TLSGET ok **0 字节**。
- s_server 侧：leg-2 收到 early data（"Early data received: GET /early"）后报 `Error reading early data / decryption failed or bad record mac`、连接关闭、accept 未完成（"1 server accepts that finished"）；feeder 尝试写 RESP #2 时 Broken pipe（feeder 已数到 2 个 `^GET /early`，fix6c 计数本身已生效，败在 s_server 已退出）。
- fix6c 未解决 B4（run4/run5 同签名复现）。**fix6c 是误诊**——问题从来不在 feeder 计数，在 s_server 收到 early data 后读后续记录时解密失败。

### 6.2 s_client 对照（决定性）

对照脚本 `b4-evidence/b4_sclient_control.py`（同款 SServer0RTT 配置，端口 21223；另有 `b4_sclient_control2.py` 验票据跨进程不可移植）：

- leg-1：拿票＋EARLY-OK；leg-2：**Reused、"Early data was accepted"、EARLY-OK 到手**，feeder 送达 #2，站端 "Early data received: GET /early"、**无 "Error reading early data"、无 "decryption failed"、server accepts finished: 2**。
- **stock 客户端 × stock 服务端 0-RTT 全通；客机同款 leg 失败。B4 的 1 项失败是客机真产品 bug。**

### 6.3 机制（OpenSSL 3.0.13 源码对证，源码存 b4-evidence/）

- `SSL_read_early_data`（ssl_lib.c）：先 `SSL_accept`（读 CH、发 SH＋EE＋…、读客机 EndOfEarlyData＋Finished），再 `SSL_read_ex` 读 early data；读到 EndOfEarlyData 时状态机置 `FINISHED_READING` 才回 FINISH；`SSL_read_ex` 返回 ≤0 且状态非 FINISHED_READING 即 ERROR。
- s_server（s_server.c）：early-data 循环里 ERROR 且非 WANT_READ/WANT_WRITE 即印 "Error reading early data" 并 abort。
- 客机 early-data 之后的飞行（EndOfEarlyData/Finished）必有一处加密口径错，致服务端读后续记录时 MAC 校验失败。正常恢复路径的 Finished 验签全过（B1/B2/B6），故错在 early-data 特有的写路径——候选：EndOfEarlyData 用了 early secret 而非 handshake secret、或 early-data 写路径的 nonce/序列错。**tap 实证定案为前者，见 §6.4。**
- 0-RTT 核心能力（发送 early data、服务端接受）已证；响应回路待修后重验——**已修并重验通过，见 §6.5**。

### 6.4 tap 实证（第四任接力代理）

工具（`~/workspace/.scratch-o61/o212/`）：b4tap_proxy.py（参数化 tap 代理，21246→21247）、b4tap_decrypt.py（keylog＋tap 解析、按 epoch 解记录）、b4tap_test.py（客机经 tap 代理）、b4tap_sclient.py（s_client 对照经同一 tap 代理）。

- **s_client 对照结论**（证据 `~/workspace/.scratch-o61/o212-b4tap-sclient-state/`）：leg1/leg2 全通（sess/Reused、EARLY-OK、feeder=1/2、server accepts finished=2、无 decrypt-fail）。**EOE 加密口径（决定性）**：leg-2 C>S：early data = c_early seq 0（58 B GET）；**EOE = c_early seq 1**（明文 `05 000000`＋inner 22）；**Finished = c_hs seq 0**（EOE 不占 handshake seq）；app data = c_app seq 0/1；S>C：NST = s_app seq 0/1、resp = s_app seq 2。
- **工具 bug 两则（已修，记入检查点）**：①keylog 解析用 `endswith("_SECRET")` 会漏掉 `CLIENT_TRAFFIC_SECRET_0`/`SERVER_TRAFFIC_SECRET_0`（以 `_0` 结尾），致 app 数据全 FAIL 的假象；已改为 `"_SECRET" in label`。②decrypt 脚本的 epoch 判定须按"逐 epoch 试解、成功才进 seq"，不可按记录序号猜（EOE 与 early data 同属 c_early）。修正后 s_client 捕获 20/20 DECRYPT-OK、0 FAIL。
- **B4 根因定案**：客机在 tls13.c:1013（legacy）/:1311（pool）把 EOE 经 `t13_write_record(&s->hs13_ewr, 22, eoe, 4)` 以 handshake epoch seq 0 发出；服务端在 early-data 读取态下用 early 密钥 seq 1 解 EOE → bad record mac。且客机 Finished 随之落在 handshake seq 1（应为 seq 0）。

### 6.5 fix8 与验证

- **fix8**（patch_fix8.py，三处 assert 各恰 1 次）：legacy:1013 `hs13_ewr`→`hs13_eearly`（注释同步更正）；pool:1311 `&wr`→`&tls_cur_sess->hs13_eearly`；Finished 两处不动（修后自然成为 handshake seq 0）。机制：`tls13_early_setup` 武装 `hs13_eearly`（seq=0），`tls13_early_write`（tls.c:1315，CH 发送后唯一一次调用）发 early data 占 seq 0，EOE 续到 seq 1；CH 构建器 `tls12_send_ch`（tls.c:1075）为两路径共用。
- **B4 快测** `~/workspace/.scratch-o61/o212/b4fix8_test.py`（复用 harness 的 Boot/SServer0RTT，独立状态目录 o212-b4fix8-state）：**8/8 PASS**（RESULT.txt 在盘）。串口：leg-1 TLSGET ok 91 B、0rtt sent 58 B、leg-2 handshake ok resumed=psk、accepted=1、EARLY-OK x2；sserver.log：`Early data received:` 有、`2 server accepts that finished`、无 `Error reading early data`；feeder sent=2；halt 0；QEMU 零残留。注：RESULT.txt 内 `b4_0rtt_sent=0` 是结果记录行的正则是 `[TLS]` 未转义（字符类）所致的计数假象，检查行用 `\[TLS\]` 单转义已通过、串口实有 `[TLS] 0rtt sent bytes=0x3A`——与 run5 同款打印口径问题，不影响结论。
- **客机 tap 对拍** b4tap_test.py（独立状态目录 o212-b4tap-state）：**通过**。run_shell=True、feeder=2、EARLY-OK x2、sserver `End of early data: True`、decrypt-fail False、accepts finished=1。**记录层对拍**（b4tap_decrypt.py，**20/20 DECRYPT-OK、0 FAIL**）：leg-2 C>S：early data c_early seq 0（GET）、**EOE c_early seq 1（明文 `05 000000`＋inner 22）**、**Finished c_hs seq 0（`14 000020`＋32 B vd，套件 0x1301）**、close_notify c_app seq 0——与 s_client 对照逐项一致。S>C：EE 含 early_data ext、NST s_app seq 0、resp s_app seq 1。
- **run6 B4**：accepted=1、EARLY-OK x2、feeder sent=2、halt 0（见 §2）。

### 6.6 对照实验副产物（方法论，已记检查点）

- Python `subprocess.communicate()` 会立即关掉子进程 stdin——驱动 s_client 延迟输入时必须用线程 drain＋wait，勿用 communicate（此前三轮 CLI/驱动失败均源于此：feeder_sent=0、sess 未写出皆为该 bug 的表象）。
- s_server 的 `-naccept`＋`< /dev/null`＋shell 后台组合会在 1 个连接后自行退出（"shutdown accept socket"）；Python 子进程 stdin=PIPE 配置则正常服务多连接。
- 跨进程票据不可移植（plain 服务端的票在 early-data 服务端上不被接受，full handshake）。

## 7. 已知差距与边界（o212）

- ~~B3：TLS 1.2 session-ID 恢复对 OpenSSL 3.0.13 服务端全败~~——**已解决（fix9，§5）**。
- ~~B4：0-RTT 响应体未通~~——**已解决（fix8，§6）**。
- 票据表键为 host＋suite、无端口（跨端口同 host 会互相覆盖票据，仅损失恢复、回落全握手；真实世界同 host 单 TLS 服务无此问题）。
- 票据表内存态，不落盘（重启后恢复失效，回落全握手）。
- 0-RTT 默认关（`tls0rtt on` 才开；early 记录在版本协商前发出、同 host 异端口只认 1.2 的服务端会握手失败；harness 纪律 B4 前后开关）。
- o208 两项产品差距未动（browser_dl_settle 缺 wm_redraw；install.c sha512 逐字节打印非原子）。
- o200 下载泵/settle 时序差距（settle 复核：o200 24/33，下载进度显示/取消 UI 时序，下载本体正确；见 §8）。
- harness 债：B2/B4 打印行双转义 bug（见 §2 注）；b3_test.py／b3min2_test.py／b3c_test.py 的 VERDICT 是假阳性判据（见 §5.1）；b4fix8 RESULT.txt 的 `b4_0rtt_sent=0` 是结果记录行正则未转义所致（见 §6.5 注）；o212-site 目前未运行（换代后未重启，run6 前由 harness 自启）。

## 8. 门禁、settle、install、20 站

### 8.1 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`）

状态目录 `~/workspace/.scratch-o61/o212-gates-state/`，**56/56**：

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS（首轮即过，无点击抖动） |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS（halt 0） |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

o163/o164 在门禁内重跑，覆盖"o212 动 TLS 握手后须重跑 TLS 套件"的评估稿要求。六个 `.pass` 标记齐全。首轮链被 VM 换代 SIGTERM 杀在 o153 中途，恢复工具链后用检查点续跑完成（见 §10）。

### 8.2 o197/o199/o200 settle 重跑

状态目录 `~/workspace/.scratch-o61/o212-gate2-state/`：

| 套件 | 结果 |
|---|---|
| o197（历史持久化） | 60/60 PASS |
| o199（多标签） | 30/30 PASS |
| o200（下载管理） | 24/33 PASS（与 o211 两次一致） |

o200 的 9 项失败集中在下载进度显示/取消 UI 时序：sweep 检测到 120 秒无 `[DL]` 进展（WEDGE-DETECTED）、cancel 导航未命中（`[DL] cancel idx=` False ×2、cancelled idx=None）。下载本体正确：big.bin 3,145,728 B 与 plain.bin 1,024 B 落盘、哈希对、DL.DB 解析对、跨 boot 持久化对（boot2 读回 3 条 done 记录）、损坏 DB 识别对。

与 o212 无机制关联：o200 站页面无 `<link>`/`<img>`/`<script>`（预取批采到 0 个 URL、零干扰）；下载走 `net_dl_submit`／http（不走 h2）；o212 的改动只在 TLS 会话恢复/0-RTT 与 1.2 简化握手。定为已知差距（下载泵/settle 时序，待后续步骤跟进），不阻塞 o212 收官。

### 8.3 install 流程验收（`tools/qemu_o177_install_test.py`，原版）

**17/17 PASS**。本世代 DER 束 131,407 B（121 公共＋3 测试，宿主 PEM 181,489 B，与 o210/o211 世代一致），原版脚本直接可用。P0 11 项全 True（boot READY、自镜像捕获、cabnd 镜像 131,407 B、install PASS、cabnd/font 双签 ok、双播种 sha512 与宿主一致、P0 无 fault）；B 卷 6 项全 True（boot READY、解锁、浏览器开、cjk.html 加载、运行时 CJK 自播种 /FONT 加载、B 无 fault）。串口核对：`[CABND] captured size=0x2014F`、seeded /CA.BND 与 /FONT sha512 两行、`[INSTALL] PASS id=00000002`、serial-PB.log 中 `[FONT] cjk loaded bytes=0x1DC350 glyphs=0x1AFC`、两份串口 fault 计数 0。证据 `~/workspace/.scratch-o61/o177-install-state/`（serial.log＋serial-PB.log＋RESULT.txt——RESULT.txt 为逐字转录，harness 只把 RESULT 打印到 stdout、不写 RESULT.txt，同 o210/o211）。o211 的 install 证据已先备份至 `o177-install-state-o211/`。签名槽 CABND 0x5cee90 / FONT 0x5cef10 在 install 流程中验证通过（cabnd/font 双签 ok）。

### 8.4 20 站小样本探路（o204 §6 要求）

h1 harness 副本（`tools/qemu_o173_sites_test_h1_o212sample.py`，仅改 BASE 与 SITES），4 站：t01 百度 **A**（730,302 B、208 boxes）、t04 B站 **B**（28,587 B）、t05 知乎 **A**（46,039 B、98 boxes）、t10 抖音 **B**（2,397 B）。四站全部加载成功，**A2/B2，halt-sentinels 空**，与 o210/o211 样本逐项一致。证据 `~/workspace/.scratch-o61/o212-sites-sample-state/`。

## 9. 证据与路径

- 主验收：`~/workspace/.scratch-o61/o212-run6-state/`（RESULT.txt、harness.log、server.log、sserver.log、boot1–6/serial.log、requests-boot*.log）。
- run5：`~/workspace/.scratch-o61/o212-run5-state/RESULT.txt`（46/49）。
- B3 证据：`~/workspace/.scratch-o61/o212/b3-evidence/`（gdb-out.log、tap-gdb.log、keylog-gdb.txt、find_transcript.py、brute_transcript.py、b3c_server.c、b3c_test.py、b3min2_test.py、min_server.py、gdb.cmds）。B3 快测：`~/workspace/.scratch-o61/o212/b3fix9_test.py`、状态 `~/workspace/.scratch-o61/o212-b3fix9-state/`（RESULT.txt、server.log、requests-boot3.log、boot3/serial.log）。fix9 补丁：`~/workspace/.scratch-o61/o212/patch_fix9.py`。
- B4 证据：`~/workspace/.scratch-o61/o212/b4-evidence/`（sserver-run5.log、boot4-serial-run5.log、RESULT-run5.txt、server-run5.log；b4_sclient_control.py、b4_sclient_control2.py、sclient-control/、sclient-control2/、s_server-3.0.13.c、ssl_lib-3.0.13.c）。B4 tap：`~/workspace/.scratch-o61/o212/b4tap_proxy.py`、b4tap_decrypt.py、b4tap_test.py、b4tap_sclient.py、b4tap_sclient_kl.py；状态 `~/workspace/.scratch-o61/o212-b4tap-state/`、`~/workspace/.scratch-o61/o212-b4tap-sclient-state/`。B4 快测：`~/workspace/.scratch-o61/o212/b4fix8_test.py`、状态 `~/workspace/.scratch-o61/o212-b4fix8-state/`（RESULT.txt、sserver.log、boot4/serial.log）。fix8 补丁：`~/workspace/.scratch-o61/o212/patch_fix8.py`。同族 halt #24 串口：`~/workspace/longos-419/results/o212-b4tap-halt-serial.log`（75,001 B）。
- 门禁：`~/workspace/.scratch-o61/o212-gates-state/`（六套 56/56，六个 .pass）；settle：`~/workspace/.scratch-o61/o212-gate2-state/`（o197 60/60、o199 30/30、o200 24/33）。
- install：`~/workspace/.scratch-o61/o177-install-state/`（17/17）；o211 备份：`o177-install-state-o211/`。
- 20 站小样本：`~/workspace/.scratch-o61/o212-sites-sample-state/`（A2/B2）。
- harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o212_test.py`；20 站样本副本：`tools/qemu_o173_sites_test_h1_o212sample.py`。
- 检查点：`~/workspace/.scratch-o61/o212/checkpoint.md`。
- 工作树：`~/workspace/longos-419/fix/longos419/`（fix9 构建在位，未动）。

## 10. 过程注记

- **VM 换代 1 次（本轮）**：门禁链首轮发车后约 4.5 分钟被换代 SIGTERM 杀死（2026-11-15 约 23:14 CST，uptime 0 分钟；o153 未完成、无 .pass 标记）。恢复：亲读 `~/workspace/.scratch-o61/o183/recover_o183.sh` 确认与既定模板逐字一致后执行，RECOVER_RC=0、RUNTIME_RC=0、DEV_RC=0；独立核验：which 六项齐全、pkg-config 3.24.41/2.42.10/6.4.2/1.6.0、OVMF 在位、探针 60 个、wlkeymap 64755 B、/tmp/gotest 在位、PROBES-OK。fix9 构建在 ~/workspace 完好（sha256 与 run6 被测构建一致）。门禁链用 run-chain 检查点续跑（o153 起重跑）完成 56/56。**"安全标记"说法本轮未再出现**（主线此前已四次证伪；本代理未遇任何读取拒绝）。
- **测试站小修（测试侧恢复，非迁就产品）**：o212-site server.py:344 为 21204 设 `ctx.keylog_filename="/tmp/b3tap/keylog.txt"`（接力③的 B3 hunt 遗留），/tmp/b3tap 随 21:17 换代丢失，SSLContext setter 立即开文件报 FileNotFoundError，21204 监听线程崩溃、B3 快测首跑 1/5 FAIL（两 tlsget 均 `[TLSGET] fail tcp`）。修：server.py 加 `os.makedirs("/tmp/b3tap", exist_ok=True)` 再设 keylog；B3 快测重跑 5/5 PASS。B4 快测未受影响（只用 21201 预检＋独立 s_server 21207）。
- **草稿卫生**：run6/b3fix9/b4fix8/b4tap/样本五目录大盘镜像已清（12.5G→约 5.5M），只留 serial.log 与裁决文件；install 状态目录大盘镜像已清；QEMU 零残留。
- **后续**：o212 收官后合入备机 paging.c 补丁（`~/workspace/.scratch-o61/hunt-kvm/paging.c.patched`）＋本机门禁回归；再派 o213（P-384＋OCSP＋HSTS）。
