# o163 报告：TLS 1.2 ECDHE 接入（ECDHE-RSA/ECDSA-AES128-GCM）

- 日期：2026-11-07
- 结论：**收官**。客机 TLS 不再只有静态 RSA：新增 TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256（0xC02F）与 TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256（0xC02B），**前向安全（PFS）已有**；静态 RSA（0x003C）作回退逐字保留、无回归。验收 **9/9 PASS**（tools/qemu_o163_test.py，三轮一体）。
- 构建 sha256：`5269cc0e…`（BOOTX64.EFI）。tls.c 460 → 639 行。

## 做了什么（五步）

1. **P-256＋ECDSA 验签＋ECDH**（src/ec.c，506 行）：模 p 走 Montgomery 乘法（bn_t 长除法路线经估算为几十秒量级、弃用）；RFC 6979 A.2.5 官方向量＋OpenSSL＋Python 三方对拍，24 项全过；验签约 14 ms/次（宿主）。
2. **X25519**（src/x25519.c）：RFC 7748 向量全过（含 1000 次迭代整跑）；单次约 0.7 ms。本步未进 build 清单（TLS 1.2 ECDHE 用 P-256），留 o164。本步执行中**纠正了任务简报的向量转写错误**——以 RFC 原文＋OpenSSL 实算＋自写 Python 梯子三方定案，未迁就期望值（父代理独立复算 §5.2 向量 1 确认）。
3. **AES-256＋GCM＋SHA-384＋HKDF**：AES 泛化 key schedule 加 256 档；GCM 逐位 GHASH（约 1.4 MB/s，接口可换表加速）；HKDF 双档（RFC 5869 全过）。59 项全过，老 TLS 宿主套件复跑无回退。
4. **x509 扩 ECDSA**：EC 公钥（P-256）证书解析、ECDSA-SHA256/384 签名链验证、RSA×EC 混合链；57 项全过。分派走新增 x509_verify_sig_cert，旧 x509_verify_sig 签名与语义逐字保留（避免打断 tls.c 与 RSA 套件）。
5. **tls.c 接入**：ClientHello 偏好 0xC02F→0xC02B→0x003C，加 supported_groups（仅 P-256）/ec_point_formats/signature_algorithms（补 ECDSA 两项，扩展长度逐字节记账避 O33 旧坑）；SKE 解析＋验签（签名覆盖 randoms‖params 原文；RSA 侧为此补 SHA-384 EMSA 一档；失败新标签 "ske-sig"）；ECDH premaster＝共享 x 定长 32B（RFC 4492 §5.10）；记录层按套件分派 GCM（nonce 显式序号＋盐、AAD 含序号），**CBC 分支代码逐字未动**；handshake ok 行打印协商套件。

## 验收（三轮，本地服务器限定套件，服务器日志交叉核对）

| 轮 | 服务器限定 | 客机协商 | 页面 | 串口 |
|---|---|---|---|---|
| 1 | ECDHE-RSA-AES128-GCM-SHA256（RSA 自签） | 0xC02F | 69B 全载 | 干净 |
| 2 | ECDHE-ECDSA-AES128-GCM-SHA256（P-256 自签） | 0xC02B | 69B 全载 | 干净 |
| 3 | AES128-SHA256（静态 RSA 限定） | 0x003C | 69B 全载 | 干净 |

证据：results/o163-round{1,2,3}-serial.log（三份累积快照中三条 suite 行俱在：0xC02F/0xC02B/0x003C）；harness tools/qemu_o163_test.py。

## 意义与边界

- **对 o161 的意义**：20 站全堵在"服务器不能选静态 RSA"。ECDHE 套件在 TLS 1.2 下仍被绝大多数服务器接受（o161 宿主实测 TLS 1.2 任意套件 20 站全通）——能力推导上，主要堵塞已解；**公网逐站仍未实测**（沙箱出网限制，o158/o161 同款），不宣称"20 站已通"。
- 仍缺：TLS 1.3（o164：含 RSA-PSS 验签、HKDF 调度、X25519 接入）；信任模型仍是 TOFU（/CA.DER 未入盘）——浏览器长线第 ② 段「CA 根证书入盘＋验链」处理；HTTPS 读缓冲 512 KiB、fetch/XHR 的 https 与 cookie-over-HTTPS 仍为既立差距条目。
- 性能注记：ECDSA 验签客机折算约 1 秒量级/次（TCG），握手总时延可接受；实机（KVM）会快得多。
