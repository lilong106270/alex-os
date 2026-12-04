# o217 WebSocket 余项 — 收官报告

- 日期：2026-11-17（CST）
- 工作树：`~/workspace/longos-419/fix/longos419/`（原版树 `longos-419/source/` 不动）
- **终版构建：`683ca847e80ddb78d9e6d3678a64fe7855c5f2b808d9805ed4eb95a74d3af79b`，6,248,960 B**
- 签名槽：CABND **0x5f1e90**（RVA 0x5f3090）/ FONT **0x5f1f10**（RVA 0x5f3110），`src/cabnd.h` 已同步（marker 搜索各恰 1 次＋新鲜 PE `.data` 节头算术；`build/cur.map` 与 `build/BOOTX64.map` 陈旧禁用）
- 检查点：`~/workspace/.scratch-o61/o217/checkpoint.md`
- 测试站：`~/workspace/.scratch-o61/o217-site/`（server.py＋probe.py＋leaf256*）
- 主验收 harness：`tools/qemu_o217_test.py`（28 项）；聚焦调试 harness：`tools/qemu_o217_dbg.py`

## 验收总分（全部在终版构建上跑）

| 口径 | 结果 |
|---|---|
| 主验收 | **28/28 PASS**（run5，2026-11-17 05:33–05:43） |
| 门禁六套 | **56/56**（o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12） |
| install | **17/17 PASS**（CA 束口径 131,849 B，见下） |
| 20 站小样本 | **4/4 字节命中基线**（第 2 轮；第 1 轮遇 SFRAME halt，见 halt 节） |
| halt 扫描 | 主验收 0、install 0、样本第 2 轮 0；新增候选 #38、#39（同族现 39 例，不阻塞） |

## 主范围（三项，o204 评估稿第 155 行）

### 1. 二进制 ArrayBuffer 贯通 — 完成
- `send(ArrayBuffer/TypedArray/Blob/File)` → 二进制帧；`onmessage.data` 按 `binaryType` 给 ArrayBuffer 或 Blob；上限提至 262,144 B（`WS_MSG_CAP` 移入 net.h）。
- 验收：200 KiB ArrayBuffer 往返逐字对（b1=ok）、200 KiB 以 `binaryType='blob'` 往返逐字对（b2=ok，`Blob.arrayBuffer()` 读回校验）、64 KiB `send(Blob)`（b3=ok）、256 B 全值字节（b4=ok）、close 1000 clean（rs=3）。
- 与 IDB Blob 依赖一并销账（`blob_data_of`／`blob_view_bytes`／`blob_from_bytes` 复用 o186）。

### 2. 子协议协商 — 完成
- 构造器第 2 参数（string｜string[]，token 校验＋去重）→ `Sec-WebSocket-Protocol` 往返；服务端选首个 offer（s1=ok）、多 offer 选其一（s2=ok）、协商失败按规范关闭（s3err=yes，`hs reject` code 1006 侧关）、无 offer 时服务端不选（s4=ok）、构造器后 `protocol` 属性可读（s5=ok）。

### 3. permessage-deflate — 完成
- 复用 o209 解压（`img_raw_inflate_seed`＋`inflate_blocks`）。客机 offer `permessage-deflate; client_no_context_takeover; server_no_context_takeover`；服务端 101 选扩展后客机校验扩展名与参数。
- 上下文接管口径：**双 no_context_takeover**（每消息独立上下文；服务端 `?ext=deflate-ctx` 持久上下文对照同样通过，客机按无接管方处理）。
- 验收：200 KiB 文本 deflate 往返逐字对（d1=ok）、200 KiB 二进制 deflate 往返（d1b=ok）、分片压缩帧重组后解压（d2=ok）、上下文接管 2×64 KiB（d3a/d3b=ok）、未 offer 扩展协商失败关闭（d4err=yes）、坏参数协商失败关闭（d5err=yes）。服务端日志证实 `ext_sel=permessage-deflate; server_no_context_takeover; client_no_context_takeover`。

## 次要核对项（o184/o188/o189 遗留，逐项核实）

| 项 | 结论 |
|---|---|
| Origin 头 | o189 P11 已修；o217 回归验证：服务端收到 `Origin: http://10.0.2.2:21700`（明文）与 `https://10.0.2.2:21701`（wss，A6） |
| 二进制限 0x01–0x7F | 由主范围第 1 项取代，200 KiB 全字节逐字对 |
| TLS 1.2 P-256 组 | 补测通过：wss 1.2-only P-256 叶子（ECDSA P-256＋SHA384 签发，SAN IP 10.0.2.2），握手＋文本＋200 KiB 二进制＋close（A5，hs≈3.0–3.35s） |
| 4 路并行 wss 握手 | **非串行化**：服务端 HS-OK 间隔约 0.5s、TLS accept 各约 500ms（第 4 路 134ms）；客机展开 1540–1560ms。并行提交，每路成本为 TCG 密码学开销 |
| wss 单路握手 5–10s | 已大幅改善：wss 1.3 为 1520–2860ms、P-256 wss 1.2 为 3000–3350ms（轮次间波动为 TCG 负载）；余量为 TCG 密码学成本，记已知边界＋数字 |
| o193 记账 WS 泵 consume 不发 ACK | **已核实已修**（o205 纪律）：net.c 三处 consume 后均发 `TF_ACK`；A6 以 70 KiB 回显回归验证通过 |
| 相对 URL / Vary / IDB 多 store / 畸形 URL 冻结 | 相对 URL 为 o189 已修；其余为已知边界，不动（见 o217 派工单） |

## 补丁沿革（P1–P8，全部 python replace＋assert 落盘）

- **P1**：wsframe.h/c 加 `rsv1` 字段、放行 RSV1；宿主单测更新（RSV1 解析＋RSV2 拒），ALL PASS。
- **P2＋P4**：net.h：`WS_MSG_CAP`=262144、`net_ws_submit` 加 protocols 参数、`net_ws_get_protocol` 声明；img.c：`inflate_blocks` 加初始 op 参数、`img_raw_inflate_seed` 新函数。
- **P3**：net.c——cap 262144；`ws_rec_t` 加 proto[128]／sel_proto[64]／deflate／deflate_noctx／msg_rsv1／msg_deflated／def_win[32768]／def_win_len；`ws_build_hs` 发 Protocol/Extensions；`ws_check_hs` 加协议／扩展校验；`ws_parse_frames` 加 RSV1 策略＋FIN 时整包 inflate（超限→1002）；`net_ws_submit(url, tag, protocols)` 存 offer；新增 `net_ws_get_protocol`。
- **P5**：jsdom.c——`ws_t` 加 `binary_type`／`protocol[64]`；`ws_parse_protocols`；ctor 第 2 参数传引擎；`send()` 分发 string→TEXT、ArrayBuffer/TypedArray/Blob/File→BIN，其余→TypeError；`ws_send_impl` 上限改 `WS_MSG_CAP`；`binaryType`／`protocol` 属性；settle 时按 opcode/binaryType 给 ArrayBuffer 或 Blob。
- **P6**：`ws_build_hs` 去掉 Protocol/Extensions 行的前导 `\r\n`（根因：Version 行已以 `\r\n` 结尾，前导 `\r\n` 拼出空行，服务端头解析提前终止，剩余字节被当帧读 op=3/len=101）。构建 `66902b9a…`。
- **P7**：P7a jsdom.c `char protos[128] = {0}`（无第 2 参数时栈垃圾被当 offer 发出）；P7c net.c deflate 解压补 9 字节尾（Z_SYNC_FLUSH 流以非终结空 stored 块收尾，`inflate_blocks` 只认 BFINAL）；P7d jsdom.c `ws_pump_settle` CLOSE 分支释槽（槽泄漏致第 5 路 `connect failed`）；测试站超时 30→180s、a1/a3/a5 JS 校验改 256 查表、dbg 页加 4 KiB deflate 小阶段。构建 `855e1b40…`。
- **P8**：jsdom.c 给 10 个全局构造器（XMLHttpRequest/WebSocket/AbortSignal/AbortController/EventSource/URL/URLSearchParams/Blob/File/FormData）挂 `prototype = JS_GetClassProto(...)`（根因：`JS_SetClassProto` 只设定实例原型，C 函数构造器本身无 `prototype` 属性，`x instanceof Blob` 抛错）；harness `nav()` 查日志重试 3 次；dbg 页加 Blob instanceof 直验阶段。构建 **`683ca847…`**（终版）。

## 验收轮次

- **run1**：约 34 分钟时被 VM 换代 SIGTERM 杀掉；暴露 P6 根因（握手缺头、畸形帧 op=3/len=101）。
- **dbg（P6 前）**：原始字节取证定 P6 根因。**dbg2（P6 后）**：全绿。
- **run2**：6/28——暴露 P7a/P7c/P7d 三根因；a3 期间命中 SFRAME halt（候选 **#38**，串口存档 `results/o217-run2-serial-sframe.log`）。
- **dbg3（P7 后）**：全绿（含 deflate 4 KiB 回显）。**dbg4（P8 后）**：全绿，`blobinst=ok`，第三路复用 tag=0（P7d 释槽如设计）。
- **run3**：24/28——A2/A3/A4/A5/A6 全过；a1 剩 `instanceof Blob` 错（P8 根因）、a4 nav harness 竞态。
- **run4**：被换代 SIGTERM 杀于约 14.5 分钟；已得 A2/A3 全过；a1 定性为纯耗时超限（首帧 39s、第二帧间隔 157s，页面 240s 超时先触发）——测试侧修复：a1 页加分段计时、页超时 240→900s、harness 等待 300→600s，无产品代码改动。
- **run5（终版）**：**28/28 PASS**。a1 分段计时（页内 ms）：open=2760、echo1=35740、check1=36420、echo2=69380、check2=70070——每 200 KiB 往返约 33s，JS 逐字节校验仅 0.68s/次，耗时全在 TCG 收发。

## 时序数字（TCG 实测）

- 200 KiB WS 往返：约 33s/路（收＋发各约半）；JS 逐字节校验 200 KiB：0.68s/次。
- wss 单路握手：1.3 为 1520–2860ms；P-256 wss 1.2 为 3000–3350ms（轮次波动为 TCG 负载）。
- 4 路并行 wss：服务端 HS-OK 间隔约 0.5s，TLS accept 522/526/525/134ms，客机展开 1540–1560ms。
- 宿主探针（probe.py）：7/7 PASS（明文回显、协议选择、deflate 选择、wss 1.3、wss 1.2 RSA、wss 1.2 P-256）。

## 门禁六套 56/56

- 链（2026-11-17 05:43–06:23）：o153 3/3、o181 11/11、o182 17/17、o163 9/9、o164 12/12；o157 链内 3/4（D2 domclick beacon 未到）。
- o157 单跑复核：**4/4 PASS**。定性：原生鼠标点按落点/时序抖动，非 o217 回归（o217 不碰鼠标/DOM 点击路径；链内 X1 xhr2 已过亦证 P8 构造器改动无害）。标记已补入 `o217-gate-state/done/`。

## install 17/17

- 本世代宿主 CA 束实测 **131,849 B（0x20309）**，比 o216 的 131,848 多 1 字节（宿主证书库随换代变化；o216 报告里“是一回事”的说法是误记）。束在造盘时由 `make_uefi_disk.py` 用当前宿主束现嵌，P8 构建本身不受影响；只把 `qemu_o177_install_test.py` 的口径改成 131849/0x20309（6 处，含文档行）。
- 结果 17/17 PASS：cabnd 镜像捕获、安装 PASS、cabnd sig ok、播种 sha512＝宿主束、字体 sig ok、播种 sha512＝宿主字体（`e5058e83…`，与 o216 完全一致）、安装后卷启动＋CJK 加载。
- 字体：1,950,544 B，sha512 `e5058e837c9b09115645a20bb577412503d84d24d25789fcd2f8146db86983c331f8b62a6002a5b05d226e6b8918d2be210851871d63fc64b6b7a56ea7b80556`。

## 20 站小样本

- 第 2 轮 4/4：百度 **730,302**、B站 **28,587**、知乎 **46,039**、抖音 **2,397**——与 o210–o216 基线分毫不差；halt 哨兵为空。
- 第 1 轮 3/4：抖音 0 字节——非站点回归，客机在抖音导航期间 SFRAME halt（halt 前串口已有 `[NET] http 200 bytes=2397`，页本身已取到基线字节数）。

## halt 情况

- 同族 halt 现 **39 例**（原 37＋o217 新增 #38、#39），均未定案、不阻塞收官；#16 调度器 fault 待内核 hunt。
- **#38**（run2，a3 期间）：`[SFRAME] home-corrupt … faddr=0x450FF10 rip=0x332D3F33 [SFRAME] halting`，串口存档 `results/o217-run2-serial-sframe.log`。
- **#39**（样本第 1 轮，知乎后抖音导航期间）：`[SFRAME] home-corrupt tid=0 faddr=0x4196F10 rip=0x332D3FA3 … [SFRAME] halting`，与 #38 同一签名（同族调度器帧重放损坏，o152 同族），串口存档 `results/o217-sites-serial-sframe.log`。
- 其余各轮：主验收 run5 0、install 0、样本第 2 轮 0、门禁链 0。

## 已知边界（o217 口径）

- wss 单路握手 1.5–3.4s（TCG 密码学成本，见时序数字）。
- 200 KiB WS 往返约 33s/路（TCG 收发成本）；a1 页超时已放宽至 900s。
- permessage-deflate 按双 no_context_takeover 协商；服务端持久上下文对照同样通过，客机按无接管方处理。
- `file://` 绝对形式未修；o208 两项产品差距待修（异步加载后无输入不重绘、sha512 打印非原子）；#16 调度器 fault 待 hunt。

## 换代与恢复（本轮两次）

- run1 后、run4 后各一次 VM 换代（SIGTERM＋uptime 证实）。每次走 `~/workspace/.scratch-o61/o183/recover_o183.sh` 恢复并独立核验（工具 6/6、pkg-config 四库、OVMF、/tmp 探针 60＋手工 7 件、maker 库齐；脚本尾行 RECOVERY-ALL-DONE 不是门控）。第二次恢复时 `/tmp/gotest` 缺失（maker 守卫可选，o217 不用）。
- P8 构建在换代后哈希核对无误（`683ca847…`），未重建。

## 证据路径

- 报告：`~/workspace/longos-419/results/o217-report.md`
- 检查点：`~/workspace/.scratch-o61/o217/checkpoint.md`
- 主验收 run5 日志：`~/workspace/.scratch-o61/o217-run5-logs/harness.log`
- 门禁链态：`~/workspace/.scratch-o61/o217-gate-state/`（6 枚 .pass；链日志 `chain.log`）
- install 日志：`~/workspace/.scratch-o61/o217-install-logs/install.log`
- 样本日志：`~/workspace/.scratch-o61/o217-sites-logs/sample-run2.log`（第 1 轮 `sample.log`）
- halt 串口存档：`~/workspace/longos-419/results/o217-run2-serial-sframe.log`、`~/workspace/longos-419/results/o217-sites-serial-sframe.log`
- 测试站：`~/workspace/.scratch-o61/o217-site/`（server.py、probe.py、leaf256*.pem）
