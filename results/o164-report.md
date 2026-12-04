# o164 报告：TLS 1.3 客户端接入（浏览器长线第 ① 段收尾）

- 日期：2026-11-07/08
- 结论：**TLS 1.3 本体收官**——客机可与 TLS 1.3 服务器完成全握手并取页（0x1301/0x1302、RSA 与 EC 证书、X25519＋P-256）。验收 12 项判据 **10/12 PASS**；未过的 2 项是同一条 **1.2 回退路径回归**（见「未决项」），已单列 o164-fix 修复步，**o164 不以全绿收官、如实挂账**。
- 终版构建 sha256：`58d34554…`（诊断打印已全清）。

## 做了什么

- **src/tls13.c（729 行）＋tls13.h（95 行）**：HKDF 密钥调度、双哈希 transcript、epoch 记录保护、CertificateVerify/Finished 验证、post-handshake（NST 解密后忽略、KeyUpdate 按 RFC 滚 epoch、对端 dummy CCS 识别剥离）。build.py 正式入编 tls13.c/x25519.c/hkdf.c。
- **RSA-PSS 验签**（rsa.c 69→154 行）：rsa_pss_verify（MGF1、salt 长自恢复）；x509 扩 RSASSA-PSS 签名 OID＋参数解析（PSS 证书链与 PSS CertificateVerify 均可验）。边界：bn_t 2560 位上限使 RSA-3072 进不了既有 rsa_pub_init（O33 既有上限，非本步引入）。
- **密钥调度三锚对拍**：RFC 8448 §3 向量（自 RFC HTML 抽取，txt 版被页眉页脚污染弃用）→ Python 复算 12 锚点 → C 实现 13 项 CHECK 全过 → 再与 s_server keylog 逐字节对照一致。
- **分流**：ClientHello 同带 1.3+1.2（supported_versions、双组 key_share 一次发全）；首记录快照看 SH 的 supported_versions 扩展，0x0304 转 tls13_handshake，否则走 1.2 老路；1.2 路径另加 DOWNGRD 降级哨兵检查。公开 API 不改名。
- **宿主测试终版全 PASS**：test_pss_host（PSS 24＋调度 13）、test_tls_host、test_x509ec_host。

## 验收（tools/qemu_o164_test.py，run30 终验场）

| 轮 | 配置 | 结果 |
|---|---|---|
| 1 | 1.3＋RSA 证＋0x1301 | ✅ handshake ok ver=1.3 suite=0x1301，取页 260B |
| 2 | 1.3＋EC 证＋0x1301 | ✅ 完整 flight（CCS skip→EE→Cert→CV→Finished） |
| 3 | 1.3＋RSA 证＋0x1302 | ✅ suite=0x1302，NST 三条正确解密忽略后取页 |
| 4 | 1.2 抽查 0xC02F | ❌ `[NET] https fail suite`（见未决项）；串口干净 ✅ |

证据：results/o164-round{1..4}-serial.log（run30）；定位过程证据 o164-run19-round*-serial.log。

## 遇到并修掉的 bug（11 个，择要）

- CH 三处长度字段写错（supported_versions 总长/列表长、key_share 总长/向量长）——靠抓真实 CH 字节与宿主回放二分定罪，全是 TLS 扩展长度记账族（与 O33/o163 同族教训）。
- key_share 条目解析错位 2 字节；对端 dummy CCS 未处理（RFC 8446 §5.1，keylog 对照才定罪）；SHA-384 的 Extract 把 IKM 也按 48B 喂（共享恒 32B，多读栈残留）；master secret Extract 被连带误改、拆 t13_extract_h；KeyUpdate 的 "traffic upd" 须用 Derive-Secret（Hash("") context）而非 Expand-Label 空 context（⚠️本地服务器不主动发 KeyUpdate，此修复未经实测触发，仅口径对齐 RFC）。

## 未决项（o164-fix，已立步）

**1.2 ECDHE 回退被 o164 接入打破**：o163 时期同轮 9/9 全通，现 process_ske 收到的参数呈 x25519 形状（组 0x001D、长度 0x20、总长 296 与真 SKE 一致）——**SKE 消息体字节 1..3 在到达 process_ske 前已被改写**，四处取证（hs_next 交接/hs_buf 拷贝/记录层 rec_buf/process_ske 入口）均为改写后状态，hs_buf 全量扫描无原文 [03 00 17 41]。服务器侧无报错。嫌疑面（未定罪）：CH 生成期临时密钥缓冲共用、sniff 快照与 rec_buf 别名等 1.3 接入新增状态对 1.2 记录流的干扰。确切写入者未抓现行，**不做猜测性修复**。修复验收口径：o163 的 qemu_o163_test.py 须复跑 9/9＋o164 的 qemu_o164_test.py 须 12/12。

## 浏览器长线第 ① 段总账

o163（ECDHE＋PFS）＋o164（TLS 1.3）：o161 所定「唯一解堵项」在协议能力上已齐。信任模型仍 TOFU——第 ② 段（CA 根证书入盘＋验链）接续。公网逐站实测仍受沙箱出网限制，未做、不宣称。

## 收官补记（2026-11-08，o164-fix）

挂账已清，**o164 按全绿收官**（1.3 本体＋1.2 回退）。且原「内存改写」定性被推翻，真相是功能缺失、不是内存损坏：

- **不是改写，是服务器合法选了 x25519**：o164 的 CH 把 x25519 排在 supported_groups 第一位（1.2/1.3 共用列表），1.2 服务器按客户端组序回了结构完整的 x25519 SKE（与客机所见逐字一致，宿主回环复现定案）。客机 1.2 侧只认 P-256，故误读为"被改写"。tls13.c 不引用 hs_buf/rec_buf，"快照别名"嫌疑排除。
- **第二层**：CH 的 signature_algorithms 尾部带了为 1.3 加的 RSA-PSS 三档，OpenSSL 在 1.2 里优先用 PSS 签 SKE，客机 RSA 分支只认 PKCS#1 故报 ske-sig。
- **修复（全在 tls.c，tls13.c 一字未动）**：process_ske 放行 0x001D 并按 RFC 8422 解析、CKE 按组分派（x25519 premaster＝原始 32B 输出、低阶点拒绝、CKE 无 0x04 点头）、SKE 验签接受 RSA-PSS 0x0804/0x0805（走 o164 的 rsa_pss_verify，盐长＝摘要长）。
- **验收**：qemu_o163_test.py 复跑 **9/9 PASS**；qemu_o164_test.py 复跑 **12/12 PASS**（终版构建 sha256 `8ce722b5…`，证据 results/o164fix-*-serial.log）。
- 副产品：客机 1.2 现同时支持 P-256 与 X25519 两组 ECDHE。
