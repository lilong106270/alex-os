# o162 评估：TLS 1.3 + ECDHE 工作量评估与分步路线

- 日期：2026-11-07
- 性质：评估（不落码）。结论先行：**做，分两段上——先 TLS 1.2 ECDHE（o163），再 TLS 1.3（o164）**。
- 依据：o158 TLS 复核、o161 20 站表（唯一解堵项＝ECDHE＋TLS 1.3）。

## 1. 为什么必须做

o161 定案：20/20 采样站在 TLS 握手层被挡。客机唯一套件 TLS_RSA_WITH_AES_128_CBC_SHA256（0x003C）是静态 RSA 密钥交换；IETF 2026 年 1 月草案《Deprecating Obsolete Key Exchange Methods in (D)TLS》明文 "Clients MUST NOT offer and servers MUST NOT select RSA cipher suites"，TLS 1.3 里静态 RSA 不存在。补上 ECDHE 后果：

- TLS 1.2 ECDHE 套件（0xC02F/0xC02B 等）仍被绝大多数服务器接受（o161 宿主实测：TLS 1.2 任意套件 20 站全通）——**只做第一段，预计 20 站中绝大多数即可握手**。
- TLS 1.3 是补齐项：少数只开 1.3 的服务端、以及与 1.2 ECDHE 叠加的完整现代口径。

## 2. 现状盘点（对现行 tls.c 的逐项核对，2026-11-07 实读）

| 组件 | 现状 | 1.2 ECDHE 需要 | 1.3 需要 |
|---|---|---|---|
| bignum（bn_t 80 肢=2560 位） | RSA 公钥运算 only，长除法模约简 | 够（P-256 用固定模特化更快，见 §3） | 同左 |
| RSA（rsa.c 67 行） | verify/encrypt | 不动 | 不动 |
| AES | 只有 AES-128（rk 176B） | AES-256 扩 key schedule 到 240B（小改） | 同左；或 ChaCha20-Poly1305（二选一，见 §4） |
| GCM/GHASH | 无 | **新增**（0xC02F 是 GCM 套件） | **新增**（1.3 只有 AEAD） |
| SHA-384 | sha512.c 在（92 行，SHA-512） | 不必 | HKDF-SHA384 需 SHA-384 截断变体（小改） |
| HMAC/HKDF | hmac.c 在；HKDF 无 | 不必（1.2 PRF 够） | **新增 HKDF**（小，套 HMAC） |
| EC 原语 | **完全没有** | **新增 P-256 点运算＋ECDSA 验签＋ECDH** | 再加 **X25519** |
| x509 | 只认 RSA 公钥与 RSA 签名（sig_alg∈{256,512}，pub 是 rsa_pub_t） | **扩**：ECDSA 签名（sha256/384-with-ECDSA）＋EC 叶公钥（SubjectPublicKeyInfo EC 点） | 同左 |
| 记录层 | CBC＋显式 IV＋HMAC | 加 AEAD 分支（nonce 构造、AAD、无 MAC/填充） | 1.3 记录格式（不透明类型＋内层类型、密钥分 epoch） |
| 握手 | 1.2 全握手、SKE 直接 return "suite" 拒 | 解析 SKE（曲线参数＋ECDH 公钥＋签名）、ClientHello 加 supported_groups/signature_algorithms 扩 ECDSA | **近乎重写**：key_share、HKDF 密钥调度、加密握手流量、Finished 新算法、（可选）PSK/会话票据 |

## 3. 工作量估算（行数为新增/改动量级估计，非承诺）

- **EC 原语（P-256）**：仿射/Jacobian 点加倍点≈250–400 行；标量乘双倍加（double-and-add）≈60 行。为速度与简单，用模 p 的特化约简（p＝2^256−2^224＋2^192＋2^96−1 的 Solinas 式快速约简）或先用通用 bn_ 约简跑通再优化。ECDSA 验签≈80 行（两标量乘＋一次模逆；模逆走 Fermat 小定理 bn_modexp 或扩展欧几里得）。X25519：Montgomery ladder＋25519 域运算≈300–400 行（与 P-256 不共域，独立实现）。
- **AES-GCM**：AES-256 扩展≈30 行改动；GHASH（GF(2^128) 乘法，查表或逐位）≈120–180 行；GCM 封装≈60 行。
- **HKDF**：Extract/Expand 套 hmac≈50 行。
- **x509 扩 EC**：SPKI 解析 EC 点＋sig_alg 扩 ECDSA 两档＋verify 分派≈150–200 行。
- **TLS 1.2 ECDHE 接入**：ClientHello 扩展（supported_groups、ec_point_formats、signature_algorithms 补 ECDSA 项）＋SKE 解析＋ECDH 共享密钥→premaster＋套件协商表（优先 ECDHE 套件、回退 0x003C）＋记录层 AEAD 分支≈400–500 行改动。
- **TLS 1.3 接入**：ClientHello（supported_versions/key_share/pre_shared_key 空/signature_algorithms 全集）＋ServerHello 解析＋HKDF 密钥调度（early/handshake/master 三段）＋握手流量加解密＋EncryptedExtensions/CertificateVerify（ECDSA/RSA-PSS 验签——**注意：1.3 的 CertificateVerify 与证书签名走 RSA-PSS，现有 RSA 只有 PKCS#1 v1.5，须加 PSS 验签≈120 行**）＋Finished＋应用流量密钥＋close/警报处理≈900–1,200 行改动，且握手状态机与 1.2 分叉管理。

合计：第一段（1.2 ECDHE）≈1,100–1,400 行；第二段（1.3）≈1,300–1,700 行。参照系：现 tls.c 全文 460 行、整套密码原语约 1,300 行——两段都是"再写一个 tls.c 量级"的工程，但每一步都有标准测试向量可宿主对拍，风险可控。

## 4. 关键裁定

1. **套件选择**：第一段目标套件 TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256（0xC02F）＋ TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256（0xC02B）；第二段 1.3 套件 TLS_AES_128_GCM_SHA256（0x1301）＋ TLS_AES_256_GCM_SHA384（0x1302）。**不做 ChaCha20-Poly1305**（0xCCA8/0x1303）：多一套多项式 MAC 实现与向量维护，GCM 一条线够用；日后若遇只开 ChaCha 的服务端再补（立此为界）。
2. **曲线**：只做 P-256（secp256r1）＋ X25519。P-384 不做（服务端 ECDHE 选 P-256/X25519 占绝大多数；证书链 ECDSA 多为 P-256，少数 P-384 链届时按失败样本再补）。
3. **顺序**：先原语宿主对拍（ECDSA/X25519/GCM/HKDF/x509-EC 五件，每件独立 host test 全过才进内核）→ 再 1.2 ECDHE 接入（本地 OpenSSL ECDHE 服务器验收，与 o158 同法）→ 1.3 独立一步（o164）。**不一口吃成**：1.2 ECDHE 落地即解掉 o161 的主要堵塞，1.3 失败不拖累已交付部分。
4. **验收口径沿用既定**：本地服务器实测握手 ok＋取页全载＋零 fault；回归抽查 o158 的 tlsprobe（静态 RSA 路径不回退）；公网逐站仍受沙箱出网限制，结论口径与 o161 一致（能力推导＋本地实测，不编造公网实测）。
5. **不顺手做的**：CA 信任库入盘、HTTPS 读缓冲扩容、fetch/XHR 的 https 支持、cookie 走 HTTPS——均为已立差距条目，与本工程相邻但不并单，各自另立步。

## 5. 分步路线（已排进执行队列）

- **o163**：宿主原语五件（P-256+ECDSA 验签 → X25519 → AES-256-GCM＋HKDF → x509-EC）＋ TLS 1.2 ECDHE 接入与本地验收。
- **o164**：TLS 1.3 接入（HKDF 调度、PSS 验签、加密握手）＋本地 1.3 服务器验收＋20 站表口径更新（能力推导刷新）。
- 其后按差距清单队列续：cookie/localStorage 持久化、fetch/HTTPS 一致化等（各自立步）。

## 6. 诚实边界

- 本评估的行数与"绝大多数站点可握手"均为估计/推导，非实测；公网实测受沙箱限制（o158/o161 同款），最终以本地 OpenSSL 双版本服务器（1.2 ECDHE 与 1.3 各一）实测为准。
- RSA-PSS 是 1.3 的隐藏前置（CertificateVerify 必用），已计入第二段工作量，不另立项。
