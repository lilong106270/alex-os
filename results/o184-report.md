# o184 WebSocket ws:// — 收官报告

**结论：收官。** 主验收 run5 **16/16 PASS**；硬门禁七套全绿；验收＋门禁全轮零 halt 签名。终版构建 `47e402e1fdd8d4f0feed2818957837fd9bf936e8b8d5ed4ae3651551cb7f64a9`（5,771,776 B）。

| 检查项 | 结果 |
|---|---|
| 主验收 run5（`tools/qemu_o184_test.py`） | **RESULT: 16/16 PASS**（494s） |
| 宿主单测 test_sha1_b64 / test_wsframe | 24 项 / 22 项 ALL PASS（收官前复核重跑亦 ALL PASS） |
| 硬门禁 o153 / o156 / o157 / o181 / o182 / o163 / o164 | 3/3、4/4、4/4、11/11、17/17、9/9、12/12 全绿 |
| halt 签名（验收 run5＋门禁全轮串口） | 0 |
| [STK] hwm max（run5） | 0xc770，未越 96 KiB 上限 |

工作笔记：`~/workspace/.scratch-o61/o184/checkpoint.md`（B1–B16）。测试站：`~/workspace/.scratch-o61/o184-site/server.py`（:18400）。Harness：`tools/qemu_o184_test.py`。

## 1. 实现（o180 分步序之 o184）

新增 `src/sha1.c/h`、`src/b64.c/h`、`src/wsframe.c/h`（已入 `tools/build.py` 清单）；`net.c` 增加 WS 引擎（`ws_rec_t` 表 WS_MAX 4，`net_ws_pump()` 三段式：RESOLVE→CONNECT→HS_SEND→HS_READ→OPEN→CLOSING）；`jsdom.c` 增加 WebSocket 类（`AlexWebSocket`）＋`ws_pump_settle`＋`ws_close_all`；`browser_tick` 接线（`!net_ws_pending()` 守卫，`net_ws_pump()` 在 `net_async_pump()` 之后）。

语义（已验收）：仅 `ws://` 明文（`wss://` 是 o188，不做）；握手验 101＋`Sec-WebSocket-Accept`；文本/二进制帧、分片重组（上限 128 KiB，超限 close 1009）、ping 自动回 pong、close 握手；事件 open/message/error/close；readyState 四态；`send()` 文本＋`sendBinary(str)` 临时二进制口；多连接上限 4，超限构造器抛错；不走 HTTP 缓存、不写 /WEBDATA/；锁纪律 option B（pump 持 `js_lock`，ARP/DNS 锁外，帧缓冲栈上 ≤1400 B）。

握手原语对拍：SHA-1（RFC 3174）＋Base64（RFC 4648）＋RFC 6455 §1.3 官方向量（`dGhlIHNhbXBsZSBub25jZQ==` → `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=`），宿主单测全过。

## 2. 验收历程（run1→run5，诚实记录）

### run1：2/16 PASS（构建 7e919323…）
两故障＋一例 halt（串口存档 `results/o184-run1-serial.log`，685,236 行，76MB）：

- **故障 1（产品真 bug，已修，见 §3）**：W1 beacon `ctorerr:TypeError:_WebSocket:_only_ws://_in_this_build_(wss://_is_a_later_step)`。测试页用绝对 `ws://10.0.2.2:18400/echo`，构造器却误判为非 ws://。
- **故障 2（nav 死亡）**：W2/W3/W3ping/W4/W4b 的 nav 均为 loaded=False fetched=False；服务器 requests.log 只见 /notws、/w1.html、/beacon?w1，w2+ 从未被请求。串口：[BROWSE] 止于 955，[USB KEY] 止于 956，[USB MOUSE] 止于 431，[WM] 止于 410；其后 325 行 [VGPU] flush（beat 仍活）直至 1281，期间 5 次 nav 尝试零输入行。**定性为同族调度器故障的非停机楔死变体，非 WS/nav bug**：输入在 w1 之后即不再到达客机，浏览器/壳线程先楔死，beat 随后停；判别式是 run2 起 nav 全部恢复——若为 nav/WS 代码 bug 应稳定复现，实则只在 run1 出现一次。
- **同族 halt 第 11 例（非致命，o174 口径 B）**：串口 line 1282 一条 park-offstack：me=2、tidx=0x43（AP idle CPU 2，rip=0x3374CB73）、fa=0x467FF10、sb=0x4618000（AP2 栈基）；fa 落在 AP3 栈区 [0x4650000,0x4680000) 内——跨线程帧家错位。park-x（1283）：aux=2、lap=2、cs=8、rsp=0x467FFC8、curhome=1——aux==me、LAPIC==me，**S1（cpu_index 误读）排除**。无 bad-faddr、无 [FAULT]、无 halting，机器未停机。其后 SWHIST 洪水 683,954 行（占全串口 99.8%，仅 8 种 distinct 行，cpu=0 占 683,950）：SWHIST 环 dump 无速率限制的仪表债（o177 run1 同款：park=1、SWHIST=520,348）。洪水中 tid 2（beat）零出现、to=01 出现 42,746 次而 from=01 为 0——切换记账与实际执行脱节（S2 族特征）。

### run2（部分）：W1 全绿，W2 失败，运行中途被换代杀掉
run2 只跑 5.2 分钟即被 SIGTERM 杀掉（VM 换代；事后核查 qemu/go/rustc 均 MISSING、/tmp 探针库空）。已见部分：W1 beacon `open=yes_text=ok_bin=ok_close=1000_clean=true_rs=3`（ctor 修复实证）；W2 `err:fin`。换代后按既定模板重跑恢复（recover_o183.sh，内容复核无变化，RECOVER_EXIT=0；which＋pkg-config＋wlkeymap 64755 全过）。

### run2 全轮：15/16 PASS（600s）
仅 W2 失败。服务器仪器日志（当轮新加 `WS-PART`/`WS-HDR`）显示 `WS-PART got=0 want=2`——握手后 15s 内零字节到达。根因已查：**测试页产物，非产品发送路径 bug**——w2.html 的 onopen 用 `for (i<70000) s += 'A'` 逐字拼接 70,000 字符，O(n²) 累计拷贝约 2.45 GB；JS 跑在 beat 线程上（browser_tick 内 pump→jsdom_pump 顺序执行），拼接期间 pump 完全停转，服务器 15s 读超时先关连接，客机随后才建完串、send 入队、下一拍 pump 见 FIN 判 1006 "fin"。佐证：open→fail 之间串口仅 5 行（1 次 VGPU flush），而正常 beat 节律下 15s 应有上百行——beat 线程被 JS 堵住；发送链逐段已验无尺寸问题（ws_build_hdr 64 位长度分支正确、WS_OUT_CAP 131,072 够、vnet_tx 无 submit timeout、eth_send 1514 上限够 1440B 段）。修法（测试侧）：w2.html 改倍增拼接（`s='A'; while(s.length<70000) s+=s; s=s.slice(0,70000)`，17 次拼接、毫秒级）。

### run3：harness 判 10/16，盘上证据实为 16/16
我给 server.py `log()` 加的时间戳是**前缀**，harness 的 `beacons()` 用 `l.startswith("BEACON")` 匹配，6 条 beacon 检查全判 none；通过的 10 项是 open_browser＋6 次 nav＋PONG-OK＋halt==0＋CLOSE-1000（与 10/16 逐项对上）。盘上 requests.log 逐项全绿，尤以 W2 `len=70000_sum=4550000_ticks=22_rs=1`（70000×65=4,550,000 逐字对）＋`WS-FRAME len=70000`、HS-OK→帧头仅 1.0s——**倍增修法实证有效，70 KiB 真发送路径打通**。修法：时间戳改后缀（`f"{line} @{time:.1f}"`），行首前缀恢复原样，harness 不动。

### run4：13/16 PASS（500s）——W1/W2 页内超时，产品路径全通
服务器时间戳逐项对上：W1 文本帧 HS-OK 后 5.9s 到、64B 二进制帧 11.7s 到，客机串口亦有两条 [WS] msg（len=8、len=0x40）——双向回显都到了，只是多拍 close 握手没赶上页内 20s 计时器；W2 70KB 帧 HS-OK 后 5.9s 到达服务器，客机侧 70KB 回显接收是 beat 节律（rxb 4KB/拍，≥18 拍）＋JS 70,000 字求和，60s 页计时器先到（ticks=21，约 2.8s/拍）。定性：**测试计时器口径问题，非产品故障**。修法（测试侧）：w1.html 20s→60s、w2.html 60s→180s；产品不动。

### run5：16/16 PASS（494s）
- W1 `open=yes_text=ok_bin=ok_close=1000_clean=true_rs=3`
- W2 `len=70000_sum=4550000_ticks=23_rs=1`
- W3 `frag=ok_echo=ok_rs=1`
- W3ping `echo=ok_rs=1`（服务器 PONG-OK True）
- W4 `open=1_open=2_open=3_open=4_throw=yes`
- W4b `err=yes_close=1006_rs=3`
- STK max 0xc770；halt signatures 0；服务器 CLOSE-1000 True；串口 1,888 行，park/bad-faddr/halting/[FAULT] 全 0；唯一 [WS] fail 是预期的 W4b `hs reject`。

## 3. 修复：ctor 的 ws:// 绝对 URL 误判（唯一产品代码改动）

根因：`js_ws_ctor`（`src/jsdom.c`）先调 `browser_resolve` 再做 ws:// 前缀检查，而 `resolve_url`（`src/browser.c:163`）只对 `http://`/`https://` 绝对 URL 直通；`ws://` 绝对 URL 走相对解析路径，拼成 `http://10.0.2.2:18400/ws://10.0.2.2:18400/echo`，前缀检查失败（`browser.c:164` 行已核实）。

修法（补丁 `o184-fix`，python replace assert 唯一命中，grep 核对）：构造器先判原始 URL——以 `ws://` 开头直接用原值（跳过 `browser_resolve`），以 `wss://` 开头照旧抛错，相对 URL 再走 `browser_resolve`。相对 URL 的 ws 解析（http→ws 换 scheme）记 o189，不在本步扩范围。

构建：`47e402e1…`（5,771,776 B；与修复前构建同尺寸）。附带实证：**构建不可字节复现**——无改动连跑两次 `tools/build.py`，哈希分别为 c4c2aac6… 与 9f0f82f9…（尺寸相同），构建内嵌时变成分；哈希只可作“文件未动”的弱标识，报告以（源码状态＋尺寸＋本轮实测哈希）为准。

## 4. 门禁链（run-chain.sh，CHAIN_EXTRA_TOOLS="go rustc"）

状态目录 `~/workspace/.scratch-o61/o184-gate-state`，7 枚 .pass 齐，CHAIN_EXIT=0（约 46 分钟）：

| 套件 | RESULT |
|---|---|
| o153 表单提交 | 3/3 PASS |
| o156 fetch | 4/4 PASS |
| o157 JS DOM 事件＋XHR | 4/4 PASS |
| o181 cookie/localStorage 落盘 | 11/11 PASS |
| o182 真异步网络 | 17/17 PASS |
| o163 TLS 1.2 ECDHE | 9/9 PASS |
| o164 TLS 1.3 | 12/12 PASS |

门禁串口逐份扫描：park-offstack / bad-faddr / halting / [SFRAME] 全 0（o153/o156/o157/o163/o164 各 1 份、o181/o182 各 2 份，共 9 份）。

## 5. 遗留与记账（进 o185＋）

- WebSocket 相对 URL 解析（http→ws 换 scheme）留 o189（本步只修了绝对 URL 路径）。
- `Origin:` 头不发；二进制消息以 JS 字符串交付（测试载荷只用 0x01–0x7F 字节，避开 QuickJS UTF-8 归一化）。
- 70KB 回显接收是 beat 节律（WS_RXB_CAP 4KB/拍，≥18 拍）＋JS 求和——性能特征，非正确性问题；计时器口径已按最慢客机速度放宽（w1 60s、w2 180s）。
- `wss://` 是 o188；Type I 接收路径竞态仍未正式定案关闭（o178hunt 口径 B；本轮传输零损坏）。
- 同族 halt 第 11 例已记档（run1，§2）；仪表债重申：SWHIST 环 dump 无速率限制，单次 park 可淹串口（run1 实证 683,954 行占 99.8%）；park-offstack 本身无速率限制——洪水机制（1 次 park 打印何以对应 68 万行 dump）仍未从代码上完全解释，与 o177 run1 同款，留待 hunt 专步。
- 测试站改动（宿主侧，非产品）：w2.html 倍增拼接＋计时器放宽；server.py `WS-PART`/`WS-HDR` 仪器日志＋行尾时间戳（`@{epoch:.1f}` 后缀，不破 harness 解析）。

## 6. 证据

- 主验收：`~/workspace/.scratch-o61/o184-run5-harness.log`（RESULT: 16/16 PASS 原文）、`~/workspace/.scratch-o61/o184-run5-state/boot1/serial.log`、站点 `~/workspace/.scratch-o61/o184-site/requests.log`（行尾时间戳在案）。
- run1 故障串口：`~/workspace/longos-419/results/o184-run1-serial.log`（76MB）。
- 门禁链：`~/workspace/.scratch-o61/o184-gate-state/chain.log`＋`done/` 下 7 枚 .pass。
- 工作笔记：`~/workspace/.scratch-o61/o184/checkpoint.md`。
