# O33 — TLS 1.2 客户端（收官报告，2026-10-23）

## 交付

从零手写完整 TLS 1.2 客户端，接进内核网络栈：

- **密码学原语**（新文件）：`bignum.c`（2560 位大数、模幂，非恒定时间，仅公钥运算）、`rsa.c`（PKCS#1 v1.5 验签/加密）、`aes.c`（AES-128 + CBC，S 盒由 GF(2^8) 定义推导）、`hmac.c`（HMAC-SHA256 + TLS PRF 全密钥版）、`x509.c`（DER 解析、链验签、有效期、SAN/CN 主机名含通配 + IP SAN）、`rng.c`（RDRAND 优先，xorshift64star 回退）。
- **协议层** `tls.c`：TLS 1.2、静态 RSA 密钥交换、唯一套件 `TLS_RSA_WITH_AES_128_CBC_SHA256 (0x003C)`、SHA-256 PRF；记录层显式 IV CBC + HMAC、序列号 MAC、CCS 后序列清零。
- **信任模型**：数据卷 `/CA.DER` 单锚（链顶证书须逐字节相同）；无锚时 TOFU（连接照走，`tls_unpinned()` 置真，串口打印对端指纹）。
- **新内核 shell 命令**：`fetch <host/path> <name>`（明文 HTTP 下载存盘）、`tlsget <host> <port> <path>`（TLS GET，串口回显）。
- **顺手修的真 bug**：`net_tcp_send` 对 >~1.5KB 发送整段静默丢弃 → 改为 ≤1400B 分段逐段等 ACK + 一次重传（O32 IMAP 此前未触发）。

## 验收（双轨）

- **宿主套件** `tools/test_tls_host.sh` 全 PASS：AES FIPS-197 向量、HMAC RFC 4231、大数与 Python `pow()` 对齐、RSA 验签/篡改拒绝、RSA 加密产物由 OpenSSL 解密回比对、PRF 与 Python hmac 实现对齐、X.509 全项（openssl 现场生成 CA+叶子+自签：解析/链验签/通配主机名/有效期/篡改拒绝）。
- **QEMU 验收** `tools/qemu_o33_test.py` **PASS 8/8**：来宾 `fetch` 下载 CA 证书（791B）锚定 → `tlsget` 与宿主 Python/OpenSSL TLS 1.2 服务器完成真握手（`handshake ok pinned=1`，双向 Finished 校验，应用数据 "LONGOS-TLS-OK /hello" 回显）→ rogue CA 服务器被 `untrusted` 拒绝 → 存储自检与关机正常。
- **途中真 bug**：ClientHello 签名算法 6 字节被双计数，线上多出 6 个 0x00，OpenSSL 报 LENGTH_MISMATCH——靠代理抓包逐字节定位后修复。
- **全量回归**（results/o33-regression.log）：38 套 QEMU + host 组（storage/bt/wifi/imap/tls）+ 探针 6/6 全 rc=0；唯一 o13d rc=1 为已知 BOOT_READY 串口行吞没假阴性（其余 10 项全过），单独立复跑 11/11 裁定绿。**回归期间与收尾各遇一次 VM 换代**：回归本体 17:05 已跑完落盘（ALL DONE），收尾时工具链经 reinstall-toolchain.sh 重装后完成裁定复跑。

## 产物

- EFI 771,072B；安装镜像 `LongOS-6.8-install.img` 已刷新；全量 diff 34,136 行（210 文件）。

## 边界（诚实清单）

- 静态 RSA 密钥交换，**无前向 secrecy**；无 TLS 1.3、无 ECDHE/ECDSA、无会话恢复、无 ALPN、无客户端证书、无 OCSP/CRL。
- 仅 sha256/sha512WithRSA 证书签名（sha384 链不支持）；证书链总长受握手缓冲 8KB 限制；/CA.DER 单锚（非多根信任库）。
- QEMU 默认 CPU 无 RDRAND，走 xorshift 回退播种（RTC^tick）——弱熵，仅演示级；真机有 RDRAND 时自动启用。
- CBC 填充与 MAC 校验合并失败路径仅尽力而为（非严格恒定时间）；大数运算非恒定时间（只做公钥运算，私钥不在客户端侧，常量时间要求低）。
- 浏览器尚未接入 TLS（tlsget 为 shell 级）；HTTPS 网页浏览待后续把 browser 的 net_http_get 换成 tls 通道。
