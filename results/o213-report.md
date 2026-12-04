# o213 收官报告 — P-384 锚定＋OCSP 装订＋HSTS（P11 网络现代化段）

> **状态：收官。** 主验收 run6 **42/42 PASS**；门禁六套 **56/56**；install **17/17**；20 站小样本 **A2/B2、halt 0**。三件全部落地验收。同族 halt 现 **28 例**（本轮新增 3 例 #26/#27/#28，均为 park-offstack 同族，无新增模式）。

## §1 被测构建

- 终版构建：`build/BOOTX64.EFI`，6,136,832 B，sha256 `bf50f1d4de95926e6b9160533a362560be1c7d8b40490733aed38aa70bfbb891`。
- 与 round-6 被测构建 `6ca97822…` 的关系：源码零改动，两次连续构建逐字节比对仅差 PE 时间戳（外层 PE 头时间戳＋内嵌 user ELF 的时间戳各 1 处，.rdata 内 1 字节 0x7f↔0xe9；其余全部相同），故终版构建与 round-6 构建代码等价。终版构建上的门禁/install/20 站均已跑过（见 §3）。
- 签名槽（marker 搜索，各恰 1 次；fresh PE `.data` VA 0x5d8000/rawptr 0x5d6a00 算术）：**CABND 0x5d6a90 / FONT 0x5d6b10**，RVA 0x5d8090/0x5d8110。`src/cabnd.h` 已同步。`build/cur.map` 与 `build/BOOTX64.map` 是过期文件，永不以其推导。
- 活 /CA.BND 长度：**131,849 B（0x20309；121 public＋4 test roots）**。本轮内由 131,848 漂移 +1 B（换代后系统 CA 存储更新），install 测试期望值已同步更新（见 §3.2）。OCSP 好装订响应有效期：This Update Nov 15 18:37 GMT → Next Update Nov 22 19:37 GMT（验收在窗口内完成）。

## §2 主验收（`tools/qemu_o213_test.py`，本地站 21301–21308）

| 簇 | 内容 | 结果 |
|---|---|---|
| B1 | TLS 1.3＋P-384 叶子/根＋好装订（21303 /p384） | 通过。`[TLSGET] ok`，feeder 送 1、站侧 GET 有 |
| B2 | TLS 1.2＋P-384＋好装订（21304 /r12p384） | 通过。`[TLSGET] ok`，feeder 送 1、站侧 GET 有 |
| B3 | TLS 1.3＋P-384＋过期装订（21305 /exp） | 通过。`[TLSGET] fail ocsp`，feeder 0、站侧无 GET |
| B4 | TLS 1.3＋P-384＋无装订（21306 /nostaple） | 通过。`[TLSGET] ok`，feeder 送 1、站侧 GET 有（装订可选） |
| B5a | 浏览器 `https://10.0.2.2:21308/hsts`，记 STS | 通过。串口 `[HSTS] note 10.0.2.2 max-age=01E13380 subdomains` |
| B5b | 重启后 `hsts` 见持久条目；`http://…/hsts` 自动升 https | 通过。persisted=True、upgrade 行在、站侧 TLS /hsts=1、PLAIN-REQ=0 |

- 终轮 round 6：**42/42 PASS**。轮次：r1 29/42 → r2 29/42 → r3 30/42 → r4 32/42 → r5 37/42（B4 被 halt #27 掐断）→ r6 42/42。
- B5a 的 `b5a_hsts_ok=False` 是 harness 记录 artifact（浏览器导航不把页面体打到串口，"HSTS-OK" 串永不会出现在串口；B5a 唯一判据是 note 行，已过）。
- 每 boot halt 扫描（halting/park-offstack/bad-faddr/[FAULT]）与 STK 高水位：终轮全部 0；B5b tid1 0x7028、tid2 0x7d8、tid3 0x0，在预算内。

## §3 门禁 / install / 20 站

- 门禁六套 **56/56**：o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12。o181 首轮 8/11 是 halt #28 掐断 boot2（见 §6），重跑 11/11。
- install **17/17**：`tools/qemu_o177_install_test.py`（期望长度已按活 bundle 更新为 131849/00020309）。
- 20 站小样本 **A2/B2、halt 0**（`tools/qemu_o173_sites_test_h1_o213sample.py`，与 o212 同 4 站）：t01 百度 A（730,302 B、208 boxes）、t04 B站 B（28,587 B）、t05 知乎 A（46,039 B、98 boxes）、t10 抖音 B（2,397 B），与 o212 逐项一致。首轮抖音得 C（0 字节）是客机 DNS 解析失败（`[NET] https fail resolve`×12，TLS 未开始），重跑即 B——站点侧瞬时故障，非产品回归。
- Host 单测（构建前已过，Fix F 后复核仍过）：ec384 24/24、x509ec PASS、x509p384 33/33、OCSP 16/16、HSTS（内存 40＋重载 6）。

## §4 三件实现的落点

### 4.1 P-384 锚定
- 新 `src/ec384.c/h`：12×u32 limb、FIPS 186-4 D.1.2.4 域参数，与 `ec_p256_*` 同接口形状（未参数化 P-256 模板）。host 交叉验证：OpenSSL P-384 密钥＋ECDSA/SHA-384 向量、纯 Python base_mul/ECDH 对拍，24/24。
- `x509.c/h`：OID secp384r1（1.3.132.0.34，`2B 81 04 00 22`）、`X509_KEY_EC_P384`、48 字节 ECDSA 签名解码、颁发者按密钥类型分派（P-256 颁发者→SHA-384 截断 32 B；P-384 颁发者→完整 48 B SHA-384；P-384 颁发者签 ECDSA_SHA256→拒）。`serial`/`serial_len` 与 `spki_pub` 捕获一并加入。
- `tls.c`/`tls13.c`/`tls_sess.h`：ClientHello supported_groups 加 0x0018、key_share 加第三条目（97 字节点）；`t13_extract` 取 `ikm_len`（P-384 共享秘密 48 B）；1.2 SKE 接受 group 0x0018、CKE 加 P-384 ECDH 分支（48 B premaster）；1.3 两驱动接受 0x0018。
- 0x0503 的纠正：RFC 8446 §4.2.3 定义其为 **ecdsa_secp384r1_sha384**（旧代码误作 P-256＋SHA-384 截断；1.3 下按此严格分派，线证服务端 CertificateVerify 确用 0503）。TLS 1.2 下 0403/0503 只定 hash、曲线由对端密钥定（见 Fix B）。

### 4.2 OCSP 装订
- 新 `src/ocsp.c/h`：解析 OCSPResponse→BasicOCSPResponse；responderID byName/byKey、certID（SHA-1 颁发者名/钥哈希＋serial）、certStatus 仅 good、thisUpdate/nextUpdate 对 `rtc_epoch_now()`、签名验（RSA PKCS#1 SHA-256/384/512；ECDSA P-256/P-384 SHA-384；PSS 不支持）。委派响应方（certs[0]）链验；EKU 不查（已记边界）。**不做在线 OCSP 查询。**
- ClientHello 加 status_request（5），数据 `01 00 00 00 00`。装订捕获在三处（1.3 叶子扩展、1.2 两 `t == 22` 分支）；装订出现但无效→握手失败 `"ocsp"`（fail-closed）；无装订放行。
- 验收：好装订在 1.3（B1）与 1.2（B2）均通过；过期装订（B3）被拒；无装订（B4）放行。

### 4.3 HSTS
- 新 `src/hsts.c/h`：表 `HSTS_MAX 32`、magic `"HTS1"`、`/WEBDATA/HSTS.DB`（webdata 口径）、条目 {host（小写）、max-age、includeSubDomains、expires}。仅 https 响应记 STS 头（http 响应上的 STS 头按 RFC 6797 §8.1 忽略）；h2 路径不记（边界）；max-age=0 删除；表满逐出最旧。
- 执行点：`fetch_url`/`fetch_binary` hop 顶＋`browser_load_inner`（全部导航的 choke point；地址栏导航走异步 DLP、不走 fetch_url，见 Fix E）。`hsts` shell 命令列出表。
- 依赖 verdict（评估稿 line 159 的澄清）：HSTS 执行是 RFC 6797 host 匹配（精确＋子域后缀），**不需要 o216 的"站点＝scheme＋可注册域"概念**——评估稿所记依赖不挡强制升级；存储与执行均在本步落地，无延期项。
- 验收：https 导航记条目、重启后持久（B5b `hsts` 见条目）、http 导航自动升 https（站侧 TLS /hsts=1、PLAIN-REQ=0）。

### 明确不做（按派工）
证书透明度 SCT、gzip over h2、浏览器导航 0-RTT 自动开启（仍 1-RTT；o212 的 0-RTT 默认关口径不变）。

## §5 修复轮次（根因均有线证或客机诊断）

- **Fix A — OCSP 装订捕获存错字节**：三处捕获点把 CertificateStatus 结构体整体存进 staple 缓冲，验签器要的是裸 OCSPResponse DER（首字节 0x30）。线证：s_server 发 `01 000139 30820135…`。三处改剥 4 字节头（验 type==1、4+rl==len）；transcript 哈希仍覆盖整条消息。
- **Fix B — TLS 1.2 SKE ECDSA 分派**：RFC 5246 的 1.2 SignatureAlgorithm 是 (hash, sig)，曲线由对端密钥定；OpenSSL 在 1.2 下按客户端 offer 顺序取 hash，我方 offer 里 0403 在 0503 之前，故 P-384 密钥的 SKE 被签成 0x0403（线证 pair 0403、group 0018、cipher 0xC02C）。改 process_ske 按 hash 分派、按对端密钥曲线验签（P-256 截断 SHA-384 到 32 B；P-384 全 48 B；SHA-256 配 P-384 时左补零到 48 B——值不变）。1.3 不改（严格分派正确）。
- **Fix C — HSTS 持久化缺口**：flush 点全在 https 页加载走不到的路径上（https 取页直接调 `net_https_get`、不走 `net_http_req_cb`；`browser_tick` 无待办时提前 return、不调 `net_async_pump`）。盘证：round-1 的 ext2 分区里 /WEBDATA 只有 HIST.DB＋DL.DB、无 HSTS.DB。修复：在 `net_https_get` 的 header-scan 块内 note 后立即调 `hsts_flush_if_dirty()`（dirty-gated；net_busy 置位但 net_rx_lock 空闲，与 site-1 flush 同姿态）。
- **Fix D/D2/D3 — OCSP 诊断（临时，已全拆）**：`[OCSP]` 分级打印。round-3 定级：装订 313 B、responderID 匹配、**certID 无命中（found=0）**；round-4 细化：`name=1 key=1 serial=0`，guest 的 leaf serial 是 **E9 9F B8**（不在任何证书文件里）。
- **Fix F — serial 改存拷贝（OCSP 根因）**：`x509_cert_t` 加 `serial_buf[20]`，`x509_parse` 把 serialNumber 值拷进结构体（超 20 字节 fail-closed，RFC 5280 上限）。根因：`t13_hs_next()` 每次取下一条记录前都把握手缓冲向前压缩（memmove），`x509_cert_t` 里借来的指针在 CertificateVerify 记录到达后全部悬空；链/CV/主机名检查能过是因为它们在解析时同步跑或用拷贝值（ec_x/y、cn/san），唯独 post-flight 的 OCSP certID 检查读 leaf->serial，读到的是被覆盖的 CV/Finished 字节。issuer 侧安全（锚点来自持久的 /CA.BND 缓冲），故 rid ok＋name/key ok＋serial fail。TLS 1.2 路径同理复用消息缓冲，同一修复覆盖。Fix D/D2/D3 诊断随本轮全拆；host 复核 OCSP 16/16、X509P384 33/33 仍通过。
- **Fix E — HSTS 升级点移到导航 choke point**：round-2 B5b 证明表已载入（n=1）但地址栏导航走 DLP、不走 fetch_url。`browser_load_inner` 开头参数重绑定（nav_url[2048] 拷贝＋`hsts_upgrade_url` 改写；about:/file:///https://h2c:// 原样通过）。
- **Harness 修正**：B5b 的 `n_tls_hsts == 2` 改为 == 1——站日志在 boot5b 前被 reset，B5b 本地计数只能是 1；累计 2 次见于 boot5a＋boot5b 快照。另 `b5a_hsts_ok` 记录行是已知 artifact（见 §2）。

## §6 halt 扫描

- 同族 halt 现 **28 例**（本步前 25 例＋本轮新增 #26/#27/#28）。三例均为 park-offstack 同族（调度器帧/栈归属族，o152 修复后仍偶发），无新模式，不阻塞收官：
  - **#26**：round-3 boot1，park-offstack＋bad-faddr＋halting（tidx=0x44 rip=0x33315A13 fa=0x04547F10 sb=0x04550000）。串口 `results/o213-round3/boot1-serial-halt26.log`。
  - **#27**：round-5 boot4，park-offstack fa=**0x3FE66300**（与 #25 逐字节同值；rip=0x33316475、tidx=0x44），另两次 park-offstack＋halting；boot4 在 tlsget 前 halt，致 B4 当轮未跑（round-6 已干净通过）。串口 `results/o213-round5/boot4-serial-halt27.log`。
  - **#28**：门禁链 o181 boot2，park-offstack 连发（fa=0x0450FF10/0x045AFEF0、tidx=0x43/0x01；boot1 干净 0 行、boot2 共 20 行签名），致 o181 首轮 8/11（重跑 11/11）。串口 `results/o213-gates/o181-boot2-serial-halt28.log`。
- 终轮（round-6 主验收、门禁、install、20 站）各 boot halt 签名全部 0。

## §7 边界与已知差距（带出本步，不阻塞）

- OCSP：EKU（id-kp-OCSPSigning）不查；委派响应方只链验一层；P-384 颁发者签 ECDSA_SHA256 不支持；SHA-1 certID 是协议要求（RFC 6960），非自选。
- HSTS：h2 路径的响应不记 STS 头；异步引擎（anet，o214 前 http-only）不走升级；子资源走 `fetch_binary` hop 顶升级。
- 沿用已知差距（非本步范围）：o208 两项产品差距（异步加载后无输入不重绘、install.c sha512 非原子打印）；o200 下载 pump/settle 计时；#16 调度器 fault；o187 两次静默冻结；Type I 收包竞态（o178hunt，option B 锁在位）；LX syscall 路径 IF=0 下运行；`file://` 绝对形式 `resolve_url` 损坏；o104 批 2 LTP：15 个稳定 FAIL 待现行树复测＋备机 KVM 子进程退出唤醒楔死＋P110 teardown 慢。
- OCSP 好装订响应有效期至 2026-11-22 19:37 GMT——若后续重跑验收滑出该窗口，须用 `~/workspace/.scratch-o61/o213-tls/gen_certs.py` 重新生成证书资产。

## §8 过程备注

- VM 换代 **3 次**（约 19:16 UTC、21:20 UTC、23:17 UTC；末次在门禁链发车后 26 秒 SIGTERM 杀死，uptime 0 分钟）。每次均亲读 `~/workspace/.scratch-o61/o183/recover_o183.sh` 确认与既定模板一致后执行；恢复成功以独立核验为准（which ×6、pkg-config 3.24.41/2.42.10/6.4.2/1.6.0、OVMF 在、/tmp 探针 60、wlkeymap 恰 64755 B、/tmp/gotest 在）；三次 RECOVER_RC/RUNTIME_RC/DEV_RC 均为 0。o213 构建与证据均在 ~/workspace，未丢。
- 主验收轮次 6 轮（29/42、29/42、30/42、32/42、37/42、42/42）；每轮独立状态目录；故障串口均先存档再重跑（round-1：`results/o213-round1/`；#26/#27/#28 见 §6）。
- QEMU 残留检查：无残留 QEMU 进程、无 o213 监听端口。各轮大盘镜像（boot.raw/ext2-data.raw、ext2root-* 暂存）已清，只留 serial.log＋RESULT＋harness 日志。

## §9 证据路径

- 报告：`~/workspace/longos-419/results/o213-report.md`（本文件）
- 检查点：`~/workspace/.scratch-o61/o213/checkpoint.md`
- 主验收 harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o213_test.py`；站：`~/workspace/.scratch-o61/o213-site/server.py`；证书：`~/workspace/.scratch-o61/o213-tls/`；补丁脚本：`~/workspace/.scratch-o61/o213/patch_*.py`
- 轮次证据：`~/workspace/.scratch-o61/o213-run{1..6}-state/`（RESULT.txt＋各 boot serial.log＋harness.log）；round-1 故障串口 `~/workspace/longos-419/results/o213-round1/`；round-6 汇总 `~/workspace/longos-419/results/o213-round6/`；门禁链 `~/workspace/.scratch-o61/o213-gate-state/`；install `~/workspace/.scratch-o61/o213-install-state/`；20 站 `~/workspace/.scratch-o61/o213-sites-state/` 与 `~/workspace/.scratch-o61/o213-sites-sample-state/`
- 改动源码：`src/ec384.c/h`（新）、`src/ocsp.c/h`（新）、`src/hsts.c/h`（新）、`src/x509.c/h`、`src/tls.c`、`src/tls13.c/h`、`src/tls_sess.h`、`src/net.c`、`src/browser.c`、`src/shell.c`、`src/cabnd.h`、`tools/build.py`、`tools/test_roots/o213-p384-root.der`、`tools/qemu_o177_install_test.py`（期望长度 131849）、`tools/qemu_o173_sites_test_h1_o213sample.py`（新）
- Host 单测：`tools/test_ec384_host.sh`、`tools/test_x509ec_host.sh`、`tools/test_x509p384_host.sh`、`tools/test_ocsp_host.sh`、`tools/test_hsts_host.sh`
