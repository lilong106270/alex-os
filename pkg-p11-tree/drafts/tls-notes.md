# O33 TLS 设计稿（2026-10-23）

目标：TLS 1.2 客户端，能与真实服务器完成握手并收发应用数据；IMAP 验证可走 993 隐式 TLS（后续小步），浏览器 https 同理。

## 套件收敛（一套做透，不做全集）

- 密钥交换：静态 RSA（TLS_RSA_*），客户端只需 RSA 公钥加密 premaster（e 通常 65537），无需临时 DH/ECDHE。代价：无前向 secrecy（边界写明）。
- 记录层：AES-128-CBC + HMAC-SHA256（TLS_RSA_WITH_AES_128_CBC_SHA256，0x003C）。MAC-then-encrypt 按 RFC 5246 实现，填充校验与 MAC 校验合并报错路径（填充预言机只能尽力而为，边界写明）。
- 摘要/PRF：SHA-256（既有 sha256.c 流式上下文）+ HMAC + P_hash PRF。
- 证书：X.509 DER 解析（TBS/有效期/CN/SAN/RSA SPKI/sha256WithRSA 签名校验、链式逐级验签）。信任锚：数据卷 /CA.DER（单个 DER 证书，链顶须与之逐字节相同）；无锚时 TOFU——连接照走但结果标记 UNPINNED 并在串口/页面明示指纹。主机名校验：SAN dNSName 优先，支持 *. 尾缀通配。
- 随机数：RDRAND 可用则用（CPUID leaf1 ECX.30）；否则 xorshift 以 RTC^tick^计数播种——弱熵，边界写明（QEMU 默认 CPU 无 RDRAND 时走此路）。

## 分段

- O33a 原语：bignum（u32 肢 + u64 中间乘；二进长除法取模；modexp）/ RSA（PKCS#1 v1.5 验签+加密）/ AES-128（FIPS-197）/ HMAC-SHA256 / X.509 解析+验签 / RNG。宿主向量测试：FIPS-197、RFC 4231、openssl 现场生成的 RSA 签名与证书交叉验证、python pow() 对照 modexp。
- O33b 协议：tls.c 客户端状态机骑 net_tcp 会话 API：ClientHello（SNI）→ 解析 ServerHello/Certificate/ServerHelloDone → 验链+主机名 → ClientKeyExchange + CCS + Finished（verify_data 双向校验）→ 记录层收发 API（tls_connect/read/write/close）。QEMU 验收：openssl s_server 夹具（自签 CA 证书经 /CA.DER 锚定），访客完成握手 + GET 回显；负例：锚不匹配 → 拒绝。

## 明确不做

ECDHE/ECDHE-ECDSA、TLS 1.3、会话恢复/票据、ALPN、客户端证书、OCSP/CRL、SNI 多主机名以外的高级策略。
