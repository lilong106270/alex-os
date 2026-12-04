# o158 报告：TLS 复核

- 日期：2026-11-07
- 构建：`521b2a86…`（复核时重建；TLS 代码自 O33 未动）
- 证据：`results/tls-local-serial.log`（本地 HTTPS 握手成功）、
  `results/tls-resolve-serial.log`（公网 DNS 解析失败）、
  `results/tls-halt-serial.log`（调度器停机）

## 结论

TLS 1.2 握手与 HTTPS 取页**本身是通的**（本地实测），但有三层缺口：
**密码套件过时、信任模型是 TOFU、HTTPS 读缓冲另有 512 KiB 上限**；
另有两项环境/调度器问题在复核中暴露（DNS 解析失败、一次调度器停机）。

## 实测

### 本地 HTTPS（IP 直连，绕开 DNS）——通

- 宿主起 Python ssl（OpenSSL）自签服务器（CN=10.0.2.2，:18443），
  客机浏览器 `https://10.0.2.2:18443/`：
  - `[TLS] connect 10.0.2.2 (10.0.2.2):0000480B`
  - `[TLS] unpinned peer fp=…`（TOFU 指纹打印）
  - `[TLS] handshake ok pinned=0`
  - `[NET] https ok bytes=00000041 unpinned=1`（65 字节，页面 "Local TLS OK"）
  - `[BROWSE] status 000000C8 bytes=00000041`
- 结论：TLS_RSA_WITH_AES_128_CBC_SHA256（0x003C）仍被现代 OpenSSL 接受，
  握手、证书解析、主机名校验、应用数据收发全程通。零 fault、零 SFRAME。

### 公网 example.com——DNS 解析失败（环境问题，非 TLS 代码）

- `https://example.com`：`[NET] https fail resolve`（tls_connect 的
  net_dns_resolve 返回 false）。
- 同轮 `http://example.com` 同样失败（nav False、无 HTTP 行）——
  HTTP 与 HTTPS 共用 dns_resolve_locked，说明问题在 DNS 层，不在 TLS。
- 机制：客机 DNS 发 UDP 到 slirp 10.0.2.3:53；本机沙箱封宿主 UDP
  sendto（EPERM），slirp 的 UDP NAT 回 ICMP net-unreachable，
  故客机 UDP 出网（含 DNS）在本环境不可靠。o151 时 HTTP example.com
  曾载成功，说明 DNS 是时好时坏的环境抖动，非确定性回归。
- 影响：公网 HTTPS 站点在当前沙箱里测不了（不是 TLS 实现的错）；
  真机/家网环境下 DNS 正常时应可测。

## 实现现状（O33，tls.c/tls.h，复核时通读确认）

- 仅 TLS 1.2，唯一套件 TLS_RSA_WITH_AES_128_CBC_SHA256（0x003C）：
  静态 RSA 密钥交换、AES-128-CBC、HMAC-SHA256、SHA-256 PRF。
- 证书链：x509 解析＋链签名验证＋过期检查＋主机名校验
  （x509_host_match，错报 "hostname"）；根证书须与 /CA.DER
  字节一致（存在时），否则 TOFU（接受、tls_unpinned() 为真、
  指纹打串口）。
- 边界（tls.h 已明文）：无前向安全（静态 RSA）、无 TLS 1.3、
  无重协商、无客户端证书、无会话恢复。
- **CA.DER 不在测试盘/安装镜像里**（make_ext2_root.py 无此项），
  故当前一律 TOFU：任意证书都接受，只打指纹告警。等同于不验证
  证书颁发者，中间人可持任意自签证书通过（主机名仍须对上）。
- **HTTPS 读缓冲 `rb[524288]`（net.c）另有 512 KiB 上限**：
  与 HTTP 的 PAGE_CAP（已提至 2 MiB）不一致；大于 512 KiB 的
  HTTPS 页会在此截断。属 o157b 的同类遗留，未随 PAGE_CAP 一并改。

## 复核中暴露的调度器停机（严重，另立项）

- probe2（HTTP example.com 轮）中系统停机：
  `[SMP-DIAG] park-offstack me=1 tidx=0x42 rip=0x3440D835 fa=0x3FE66300`
  → `[SFRAME] home-corrupt tid=0 faddr=0x3FE66300 …` → `[SFRAME] halting`。
  帧被停在共享的 UEFI 栈（0x3FE66300）上、停放期间有字被改写，
  与 o152 同族（帧家园被污染）。o152 的 RDTSCP 修复未完全堵住，
  或存在另一条把帧停到 UEFI 栈的路径。
- 本地 HTTPS 轮未复现（0 SFRAME）；o157/o157b 亦无。属偶发竞态，
  触发条件待 hunt。已立差距清单条目，须专项 hunt（不属 TLS 本步）。

## 遗留与下一步

- 密码套件：静态 RSA 是最大兼容性风险——越来越多公网服务器
  已禁用静态 RSA 密钥交换（无前向安全）；只带 0x003C 时，
  遇上此类服务器握手报 "suite" 失败。ECDHE（前向安全）与
  TLS 1.3 是后续大项。
- 信任模型：/CA.DER 未入盘，一律 TOFU；应把可信根证书打进
  镜像（或做首次 pin＋指纹确认 UI），否则 HTTPS 无实际防中间人。
- HTTPS rb 512 KiB 上限：与 PAGE_CAP 2 MiB 对齐（小改）。
- DNS：沙箱 UDP 封锁致公网解析不可靠，属环境局限；真机验证待实机线。

## 下一步

P10 余项：virgl 3D 探路、视频解码评估、20 站表；随后 P10 收官
（全量回归投 NAS 过夜跑）。
