# o210 收官报告：ALPN＋HTTP/2 帧层与 HPACK

**结论：收官。主验收 62/62 PASS；门禁六套 56/56；install 17/17；20 站小样本 A2/B2、halt 0。**

- 终版构建：`7618b36850f2f9cd92fcc6c34bb6bd6a93cad44d423ccbd13d52107763261b32`（6,056,960 B）
- 签名槽：CABND `0x5c3290` / FONT `0x5c3310`（RVA 0x5c5090/0x5c5110；fresh map＋节表算术＋marker 搜索三法一致，cabnd.h 与 o210 原值一致、无需改动）
- 同族 halt 新增 1 例（第 23 例，见 §6），按既定口径不阻塞收官

## 1. 实现内容

按 o204 评估稿 o210 节定版（评估稿为准；HTTP/2 服务器推送的强制实现、HTTP/3/QUIC、Brotli、IPv6、多流复用与流优先级、TLS 会话恢复、P-384/OCSP/HSTS 均不在 o210 范围）。

- **HPACK（新文件 `src/hpack.c/h`＋生成头 `src/hpack_huff.h`/`src/hpack_static.h`）**：解码器（索引字段、三类 literal、动态表尺寸更新、Huffman 解码、整数编解码）＋最小客户端请求编码器（索引伪头＋literal 不索引的 `:authority`/`:path`＋plain 字符串）＋动态表（默认 4096 B、条目 size＝name＋value＋32、newest-first、64 条上限）。无 .bss 假设：Huffman 树每连接显式重建，动态表显式 init；dyn_insert 先快照 name/value 再移位（防自指覆盖）；Huffman 尾部不足 8 位的全 1 填充才接受为 EOS padding。宿主单测 `hpack_host_test.c` **20/20 ALL PASS**（静态表与 Python hpack 4.2.0 全表对拍 61/61）。
- **HTTP/2 帧层（新文件 `src/h2.c/h`）**：传输抽象 `h2_io_t`（send/recv_some）；`h2_get` 同步单流 GET（stream 1）：发连接前言＋空 SETTINGS＋HEADERS（END_STREAM|END_HEADERS），读帧循环；SETTINGS 回 ACK、PING 回 ACK、CONTINUATION 拼 HEADERS、DATA 按消费量发连接＋流两级 WINDOW_UPDATE（大页超 64 KiB 窗口必需）、GOAWAY 未完成时返回 H2_GOAWAY、RST_STREAM 流 1 失败、未知帧按长度跳过；总帽 120 s、单帧 15 s。诊断行 `[H2]`、`[HPACK]`（值截 48 字符）。
- **ALPN（`tls.c`/`tls13.c`/`tls_sess.h`/`tls.h`）**：`tls_sess_t` 新增 `char alpn[16]`；ClientHello 加 ALPN 扩展 16（`"h2"`＋`"http/1.1"`，`ext_len` 逐字节计数）；`tls_parse_alpn()` 供 1.2/1.3 共用；解析点四处（1.2 ServerHello 增量＋阻塞路径、1.3 EncryptedExtensions 增量＋阻塞路径）；握手 ok 行追加 `alpn=`。
- **net.c 接线**：`net_h2c_get`（h2c:// 解析、默认端口 80、dns_resolve_locked、net_tcp_connect、h2_get 明文 io、静态 512 KiB 缓冲；返回 -2 表示 GOAWAY）；`net_https_get` 在 tls_connect 成功后查 `tls_get_alpn()`：== `"h2"` 走 h2_get（TLS io），GOAWAY 诚实失败（不降级——降级只在 h2c 路径做），其余失败 label `"protocol"`；非 h2 走既有 HTTP/1.0 路径不动。
- **browser.c 接线**：`resolve_url` 绝对形式直通表加 `h2c://`；`fetch_once` 加 h2c 分支（GOAWAY 时把 URL 的 `h2c://` 改 `http://` 降级一次；`dl != NULL` 时直接 false——见 fix2 订正）；`build.py` 清单加 `hpack.c`、`h2.c`。

## 2. 主验收（`tools/qemu_o210_test.py`，6 boot，62 项）

测试站 `~/workspace/.scratch-o61/o210-site/server.py`（venv python 常驻；hpack 4.2.0）：21001 h2c＋HTTP/1.1 同口嗅探、21002 控制口、21003 TLS ALPN h2（TLS 1.3）、21005 TLS 1.2-only ALPN h2、21004 TLS ALPN 仅 http/1.1。页面：/h2c.html、/hpack.html（响应头增量索引＋trailers 动态索引 62）、/huff.html（长 Huffman 值）、/big.html（144,296 B、16 KiB DATA 帧）、/goaway.html（先发 GOAWAY 无响应；HTTP/1.1 同口可重取）。

| 轮 | 结果 | 要点 |
|---|---|---|
| run1 | 39/61 | B5 全过；h2c 导航全败 → o210-fix1 |
| run2 | 39/61 | fix1 生效但仍全败 → o210-fix2 |
| run3 | 59/61 | B1–B5 全过；仅 B6 剩 2 项（harness 断言口径） |
| run4 | 中断 | VM 换代（18:07 UTC），B1/B2 已过 |
| run5 | 58/62 | B1–B4/B6 全过；B5 4 项失败全系同族 halt 第 23 例 |
| **run6** | **62/62** | **全绿，halt 0** |

run6 明细（`~/workspace/.scratch-o61/o210-run6-state/RESULT.txt`）：B1 settings=1、status200=1、preface/reqline 真；B2 hpack-status=1、dyn-x2=2、trailers-log 真；B3 huff=1；B4 goaway=1、http-retry 真；B5 alpn-h2=2、alpn-http11=1、h2-status200=2；B6 beacon 已触发、server sent=144296、[H2] max total=144296。STK max：tid1 ≤ 0x214d8（136,408）、tid2 ≤ 0x79a8、tid3 ≤ 0x1288，均 < 192 KiB。QEMU 零残留。

## 3. run1–run3 的两个真产品 bug（均已修复并验证）

### o210-fix1：地址栏与 nav 入口不认 `h2c://`（run1 定案）

`browser_navigate()`（地址栏提交）与 `browser_load_inner()` 的 `u[]` 构造都不认 `h2c://`，把 `h2c://10.0.2.2:21001/h2c.html` 拼成 `http://h2c://…`，客机 DNS 查 host `h2c`（证据 `results/o210-run1-boot1-serial.log:882–885`）。修复：两处直通表加 `h2c://`（`browser.c`，逐段 assert＋grep 验证）。dlp 泵只认 `http://`（`net_dl_submit` 对 h2c 返回 -1），故 h2c 导航自动落到同步 `fetch_url`→`fetch_once` h2c 分支。

### o210-fix2：`fetch_once` 的 h2c 分支误拒全部导航（run2 定案）

h2c 分支首行 `if (dl) return false;`。`dl != NULL` 并不表示“这是下载”：每次导航 `browser_load_inner` 都传一个 `dl_result_t` 供调用方读 `active`（http 分支走 `net_http_get_dl` 正常处理），于是 h2c 分支对所有导航未动一字节就返回 false（run2 串口：`[BROWSE] fetch retry` ×3 后 Load failed；站端日志为空——客机根本没连站）。修复：改为 `if (force_name && force_name[0]) return false;`（只拒 `<a download>` 强制下载路径；导航 force_name 为 NULL 照常走 `net_h2c_get`）。证据 `results/o210-run2-boot1-serial.log`。

### B6 harness 断言口径修正（run3，仅测 harness，不动产品）

`[BROWSE] status C8 bytes=0x233A8`（144,296）＝站端发送字节数＝`[H2] data total` 最大值，三者一致——传输完整字节精确（BIG_FILL 实为 144,000 字符，非 150,000）。beacon `BAD_len=220` 是已知 DOM 文本封顶（`els[].text` 约 224 B，o209 biggz 同款）：`document.body.innerHTML` 被截到约 220 字符，两个标记不可能同时出现在截断文本里，故 JS 判 BAD；但 beacon 已触发（页面已渲染、JS 已跑）。口径改为：beacon“已触发即过”，尺寸证明为 `[H2] data total` 最大值 == 站端发送字节数（且 >100000），与 o209 做法一致。

## 4. 冒烟 :21004 定案（测试站 bug，产品代码未动）

冒烟脚本的 read-until-close 循环在 :21004（TLS ALPN http/1.1 回退页）恒 10 s 超时，而站端日志每次都证实响应已发出（`"200 sent"`），且 `ss.pending()==0`、select 不可读、两端 TCP 队列恒 0/0、连接 ESTAB。定罪关键实验：把 :21004 读法由循环改单次 recv 即一次取到 342 字节（两遍全过），而原版循环三遍全败、复现脚本（单次 recv）三遍全过——循环版 100% 失败、非间歇。

根因在站端：`tls_listener` 的 finally 只关 `raw`，而 `wrap_socket` 后 `raw` 已 detach（fd=-1），关它是 no-op；真正持有 socket 的 SSLSocket `conn` 从未关闭，故客户端永远等不到 FIN。修复：finally 改关 `conn`（wrap 失败时 `conn` 未定义、NameError 被捕获，再关 `raw` 兜底）。重启站后原版冒烟脚本三连 **SMOKE: ALL PASS（16/16，每轮 ~0.8 s）**。另：站端还修过 hpack Decoder 返回 str 元组（`_s()` 兼容）与 RST-on-close（`serve_h2` 关前 `drain_client_frames`，budget 0.5 s）。

## 5. install 流程验收（`tools/qemu_o177_install_test.py`）

**17/17 PASS**。本世代宿主束 131,407 B（`cabnd.build_bundle()` 实测），原版脚本直接可用；o209 的 install 证据已先备份至 `o177-install-state-o209`。P0 11 项＋B 卷 6 项全绿：cabnd/font 双签 ok、播种 sha512 与宿主束／字体一致、无 fault 行；B 卷独立启动后浏览器打开 cjk.html、运行时 CJK 自播种 /FONT 加载成功。证据 `~/workspace/.scratch-o61/o177-install-state/`（RESULT.txt＋serial.log＋serial-PB.log）。

## 6. 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`）

状态目录 `~/workspace/.scratch-o61/o210-gates-state/`，19:07–19:50 UTC，**56/56**：

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

六个 `.pass` 标记齐全；chain.log 无 halt/fault 行。o163/o164 在门禁内重跑，覆盖“o210 动 TLS ClientHello 后须重跑 TLS 套件”的评估稿要求。

## 7. 20 站小样本探路（o204 §6 要求）

h1 harness 副本（`tools/qemu_o173_sites_test_h1_o210sample.py`，仅改 BASE 与 SITES），4 站：t01 百度 **A**（730,302 B、208 boxes）、t04 B站 **B**（28,587 B）、t05 知乎 **A**（46,039 B、98 boxes）、t10 抖音 **B**（2,397 B）。四站全部加载成功，**A2/B2，halt-sentinels 空**。证据 `~/workspace/.scratch-o61/o210-sites-sample-state/`。

## 8. 同族 halt 第 23 例（run5 boot5，不阻塞）

run5（58/62）B5 的 4 项失败全系同一原因：boot5 在两次 h2 导航成功后（`[TLS] handshake ok … alpn=h2` 两次：21003 TLS 1.3 与 21005 TLS 1.2）死机——5× `[SMP-DIAG] park-offstack`（fa=0x3FE66300，o152 定案签名地址逐字一致；rip=0x333B6205／0x332AAC92）→ `[SFRAME] bad-faddr tid=0x43 faddr=0x47DCE60 rip=0x332AAC92` → `[SFRAME] halting`（串口末行 1890）；随后 21004 导航两次 loaded=False、beacon tls11 否、alpn=http/1.1 计数 0、halt 签名 9。证据 `results/o210-run5-boot5-halt-serial.log`（121,549 B，1890 行，[FAULT] 计数 0）。run6 同轮重跑即全绿。按既定口径：如实记录、不阻塞、不改产品代码。

## 9. 已知边界（本步新立＋沿用）

- h2c 下载与 h2c 书签不在 o210 范围：`browser_download`（`<a download>`）与 `bkm_add` 仍只认 http/https；`fetch_once` 的 h2c 分支遇强制下载（force_name 非空）诚实返回 false。
- h2 响应不发压缩：站端 h2 响应为 identity；gzip over h2 留后续步骤（o211/o215 注记）。
- B6 beacon 的 `BAD_len=220` 是 DOM 文本封顶（约 224 B），非产品故障（见 §3）。
- o208 新立的两项产品差距未动（按任务范围留给后续步骤）：`browser_dl_settle()` 成功加载页分支缺 `wm_redraw()`；install.c 的 sha512 hex 打印逐字节输出非原子。
- HPACK 动态表 4096 B／64 条、头块上限 32 条、名 256 B／值 1024 B、帧上限 16384 B、头块累积 16384 B；h2 同步单流（多路复用与流优先级为 o211）；https 连接不复用（o207 定版）；h2c 下载不支持。

## 10. 工程经过（换代两次，均已恢复）

- run4 期间 VM 换代（18:07 UTC，run4 在 boot3 开始时被 SIGTERM 中断；B1/B2 已过，状态目录保留为断点证据）；另一次换代在 fix1 构建后（16:27 UTC，签名槽重推导中途被打断）。两次均按既定模板跑 `recover_o183.sh`（RECOVER/RUNTIME/DEV_RC 全 0），恢复是否成功一律以独立核验为准（which 八项、pkg-config 基准 3.24.41/2.42.10/6.4.2/1.6.0、/tmp 探针 60 个、wlkeymap 64755 B、OVMF 在位）。
- 签名槽随每次布局变更重推导：fix1 后（构建 2d7acc5c…→map 重建 7618b368…前）与 fix2 后（构建 095a7ca5…→map 重建 7618b368…）各三法验证一致（fresh map RVA 0x5c5090/0x5c5110；节表 .data VA 0x5c5000／RAWPTR 0x5c3200 算术得 0x5c3290/0x5c3310；marker 搜索同值）；cabnd.h 两次均无需改动。构建不可字节复现（同树连建仅差 PE 时间戳），终版以源码状态＋尺寸＋本轮实测哈希为准。
- 草稿卫生：各轮大盘镜像已清（17.5G→约 22M，只留 serial.log 与裁决文件）；QEMU 零残留。

## 11. 证据清单

- 主验收：`~/workspace/.scratch-o61/o210-run6-state/`（RESULT.txt 62/62＋6 boot serial.log＋requests-boot*.log＋harness.log＋server.log）；run1/run2/run3/run5 状态目录同级保留；run4 为换代中断的断点证据
- 故障串口存档：`~/workspace/longos-419/results/o210-run1-boot1-serial.log`（fix1 证据）、`o210-run2-boot1-serial.log`（fix2 证据）、`o210-run5-boot5-halt-serial.log`（同族 halt 第 23 例）
- install：`~/workspace/.scratch-o61/o177-install-state/`（17/17）
- 门禁：`~/workspace/.scratch-o61/o210-gates-state/`（56/56，六个 .pass）
- 20 站小样本：`~/workspace/.scratch-o61/o210-sites-sample-state/`（A2/B2）
- 测试站：`~/workspace/.scratch-o61/o210-site/server.py`（5 口）；宿主单测：`~/workspace/.scratch-o61/o210/hpack_host_test.c`（20/20）；冒烟：`~/workspace/.scratch-o61/o210/smoke_station.py`（16/16）；检查点：`~/workspace/.scratch-o61/o210/checkpoint.md`
- harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o210_test.py`；20 站样本副本：`tools/qemu_o173_sites_test_h1_o210sample.py`

## 12. 下一步

o211（HTTP/2 多路复用＋流优先级＋服务器推送，见 o204 评估稿）：多流并发、流依赖与权重、PUSH_PROMISE 接纳／RST 拒绝取舍；其后 o212 TLS 会话恢复、o213 P-384＋OCSP＋HSTS、o214 fetch/XHR 现代化、o215 流式 body 与断点续传、o216 Cookie 与缓存现代化、o217 WebSocket 余项、o218 段收官回归。
