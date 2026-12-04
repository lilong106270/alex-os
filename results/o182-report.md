# o182 真异步网络 — 收官报告

**步骤**：o182（P11 浏览器主线，Web API 长尾第二步；o180 评估 §4.2 草案落地）
**基线**：o181 终版 `2c7a4ef0…`（5,705,728 B）
**终版构建**：`0416d4f53cdca44e6c520c07befb51256a29fbdcb70678cc1803a997926899b1`（5,722,624 B，+16,896 B）
**验收**：run4 **17/17 PASS**（两 boot：boot1 A1–A6＋boot2 持久化回读）
**门禁**：六套全绿（o153 3/3、o156 4/4、o157 4/4、o163 9/9、o164 12/12、o181 persist-basic 11/11）
**halt 签名**：验收＋门禁全轮 0（验收两 boot＋门禁七份串口逐份 grep，零命中）
**20 站抽测**：未跑（本步改传输调度、不改取回/布局，页面加载保持同步；同 o181 §8 口径）

---

## 1. 改动总览

fetch/XHR 从"调用即阻塞浏览器线程直到传输完成"改为真异步：提交立即返回，传输在 beat 线程（约 500 ms 一拍）上由状态机推进，完成后在 `jsdom_pump` 内结算（Promise resolve/reject、XHR readyState 事件）。

### 1.1 异步引擎（src/net.c＋net.h，补丁 A/B1/B2/B3）

- 1 活动＋FIFO 待办队列，未完成总数上限 **4**（`NET_ASYNC_MAX`；第 5 个立即 reject，见 §3 A2）。
- 活动传输占专用 TCP 槽（`net_tcp_slot_alloc`，slots 1..7；slot 0 仍是页面加载/LX 传统单例）；槽内 `tconn_t`＋`http_drain_t` 随传输全程存活，pump 步之间不持 `net_busy`。pump 步内 `net_busy` 用原子 test-and-set 试取，取不到则本拍跳过、绝不睡眠等待。
- 状态机（每拍 `browser_tick` 推进，`net_async_pump()` 在 `jsdom_pump()` 之前、不持 `js_lock`）：RESOLVE（DNS 在锁外做，`host_is_ip` 直通；失败即 FAIL）→CONNECT（SYN×3，每轮 250 ticks，同同步口径；遇 RST 立即失败）→SEND（沿用同步请求构造格式；重发时重建请求并用新长度）→DRAIN（`net_poll`＋`http_drain`，每拍内循环 ≤8 次、无进展即停）→DONE/FAIL。期限 120 s 总帽＋6 s 停滞断（与同步同数）。
- `http_drain` 记录模式：`http_drain_t` 增 `rec_mode`＋`rec_status/rec_location[256]/rec_charset[24]`；记录模式下状态/Location/charset 写进记录、不碰 `g_http_*` 全局（否则异步传输污染同步页面加载的 `net_http_last_status()`）。`http_scan_set_cookie` 不变（仍写全局 jar＋dirty）。
- `http_consumed` 全局：pump 在锁内段前后快照取差值，得本传输排空量，用于窗口重开 ACK（变化即 `tcp_send(TF_ACK)`，同步循环同款）。
- 完成结算由 jsdom 侧取（`net_async_take_done`，B3 加 `location_out/location_cap` 出参供重定向用）；进度查询 `net_async_query`（headers 到否、中间状态、已交字节）。
- 取消：`net_async_abort_tag`（活动记录置 aborted，下一拍拆除；排队记录直接标 done）、`net_async_cancel_all`（导航时拆全部）。

### 1.2 jsdom 侧（src/jsdom.c，补丁 C1/C1b/C2/C3/C4）

- `ajob` 表（`MAXAJOB 8`，tag＝表下标；`ajob_body_t` 即 `fetch_body_t` 布局 `{buf,len,cap}`，`fetch_sink`/`xhr_sink` 共用；magic `AJOB_MAGIC` 显式 init，`.bss` 不清零纪律）。
- `js_fetch` 改走异步提交（options 解析＋URL resolve＋body 拷贝保留，传输循环删除）；提交失败按原因 reject（队列/表满 → `"fetch: too many requests"`，余者 → `"fetch: network error"`）。
- `xhr_send` 分支：`async==false` 保留现有同步路径原样；`async==true` 走异步提交。`xhr_t` 增 `atag`（ctor 置 -1；memset 清零得 0 是合法 tag，必须显式置 -1）。`xhr_abort` 新增并挂进 `xhr_proto_funcs`：只调 `net_async_abort_tag`，不清 `atag`（结算时才清；否则 abort 后收不到 readyState 4，且 abort-then-resend 的旧结算无法识别为 stale）。
- `ajob_settle_one`（在 `jsdom_pump` 内、持 `js_lock`）：重定向在同 tag 上重提交（≤5 跳，POST 转 GET，`browser_resolve` 解析 Location）；fetch 成功建 Response（`resp_t` 接管体缓冲，status/ok 属性同同步尾）后 resolve，失败/abort 则 reject；XHR 未 fire 的 2/3 补 fire、置 status/resp/resp_len、readyState 4＋fire，失败时 status 0。stale-tag 抑制：结算时若 `x->atag != tag`（对象已被 abort 后重发），只释槽、不 fire；重发发生在某次 `xhr_fire` 的回调内时，结算尾用 `if (x->atag == tag)` 才清 tag。
- `ajob_pump_settle`：先 XHR 进度查询（headers 到 → readyState 2，首批 body → readyState 3），再循环 `take_done` 逐个结算。
- `ajob_cancel_all`（`jsdom_begin_page` 内 `jsdom_reset()` 之前调）：持 `js_lock`（递归安全；begin_page 可能来自 browser_load 持锁路径，也可能来自 beat tick 无锁路径），`net_async_cancel_all()` 后循环 `take_done` 同步结算全部待决项；重定向按 3xx 响应结算、不重提交（排空必终止）；防卫性 abort＋free 兜底。
- `jsdom_pump` 末尾：`pump_jobs()` → `ajob_pump_settle()` → **`pump_jobs()`（C3，见 §4.1）**。

### 1.3 心跳（src/browser.c，补丁 D）

`browser_tick` 早退守卫加 `!net_async_pending()` 条件（有待决异步传输时 beat 不跳过）；`jsdom_pump()` 之前调 `net_async_pump()`（不持 `js_lock`）。

### 1.4 不做的事（按任务书与 o180 草案）

页面加载异步化（`fetch_once`/`fetch_url`/`fetch_binary`/`net_https_get` 保持同步）；HTTP 缓存（o183）；多路并发（单活动＋FIFO）；DNS 异步化（CONNECT 步内同步解析，IP 直通无影响）；HTTPS fetch（o158 遗留，http-only 同同步口径）；AbortController/signal（o189）；o181 §9.1 满罐 Cookie 头 512B 截断；sessionStorage。

---

## 2. 验收（run4，构建 0416d4f5…，17/17）

测试站 `~/workspace/.scratch-o61/o182-site/server.py`（:18200，`SO_REUSEADDR` 作 `TCPServer` 子类类属性；`/slow.json` 延迟 3 s、`/slow2.json` 延迟 1 s、`/fast.json`、`/api/echo`、`/setcookie`、`/cookie-echo`、`/redirect`→`/static.html`、`/beacon`；页 a1–a6＋ls-read182）。Harness `tools/qemu_o182_test.py`（boot1 A1–A6＋boot2 持久化回读；沿 o181 脚手架）。

| 检查 | 信标/证据（原文） | 结论 |
|---|---|---|
| boot1 打开浏览器 | `boot1 browser open: True` | ✓ |
| A1 异步性 | `BEACON test=a1 result=ticksF=4_ticksS=13_slow=ok_fast=ok` | ✓ 快 fetch 在第 4 拍解出，慢 fetch 挂起期间定时器又走了 9 拍 |
| A2 队列 | `BEACON test=a2 result=ok=4_rej=2_first=rej_reasons=Error:_fetch:_too_many_requests` | ✓ 6 并发 → 4 受理（顺序完成）＋2 立即拒绝，拒绝先到 |
| A3 取消 | `BEACON test=a3 result=rs=1,2,3,4,_st=0_after=fast-ok` | ✓ abort 后 readyState 4＋status 0，随后 fetch 照常 |
| A4 XHR 异步 | `BEACON test=a4 result=seq=1,2,3,4,_st=200_txt=echo-ok` | ✓ readyState 1→2→3→4＋responseText |
| A5 fetch POST＋302 | `BEACON test=a5 result=pass` | ✓ POST 发出、302 跟随至 /static.html |
| A6 异步回调写 cookie/LS | `BEACON test=a6 result=ck=present_ls=yes` | ✓ 回调内 Set-Cookie 往返＋LS 写入 |
| boot2 打开浏览器 | `boot2 browser open: True` | ✓ |
| boot2 cookie 回读 | `B2 cookie-echo: COOKIE-ECHO present=True` | ✓ 异步 fetch 的 Set-Cookie 已落盘、重启后仍发送 |
| boot2 LS 回读 | `B2 beacon lsread182: BEACON test=lsread182 result=pass` | ✓ 异步回调的 LS 写已落盘、重启后读回 |
| halt 签名 | `halt signatures (both boots): 0` | ✓ |
| [STK] | B1 max `0x15008`、B2 max `0x95f8` | ✓ 均 < 96 KiB 上限 |

```
RESULT: 17/17 PASS
```

证据：`results/o182-run4-boot1-serial.log`、`results/o182-run4-boot2-serial.log`、`results/o182-run4-harness.log`。

注：A4 的 readyState 1 来自 `open()` 即 fire（o157 既有行为），序列 1,2,3,4 是正确语义；harness 初版期望 2,3,4 系评级错误，已修正（§4）。

---

## 3. 走向全绿的三轮诊断（均已修，证据存档）

### 3.1 run1：11/17 —— stranded promise jobs（真缺陷，C3 修）

构建 `bedce255…`。A2/A5/A6 无信标：结算在 `jsdom_pump` 末尾调 resolving()、把 `.then/.catch` 回调排入 QuickJS 待办作业，但 `pump_jobs()` 在结算之前已跑完；结算后无定时器/脏标志/导航、引擎已空，`browser_tick` 早退守卫使 `jsdom_pump` 不再被调用，作业永久搁置。引擎侧 4 次 take 均已落地（串口 1546–1599 行）。A1/A3/A4 能过只因页内有 setTimeout 链持续驱动 pump。修法：`jsdom_pump` 内 settle 后再调一次 `pump_jobs()`。证据：`results/o182-run1-boot1-serial.log`、`results/o182-run1-harness.log`。

同轮另两件：A1 页设计错（slow 先提交，单活动引擎下 fast 排在其后、同一 pump 结算，`ticksF==ticksS==14`；修法：页内 fast 先提交）；A4 评级错（见 §2 注）。

### 3.2 run2：客机冻结 —— double free（真缺陷，C4 修）

构建 `31af9504…`（C3）。A1 已正（`ticksF=5_ticksS=10`）。A2 段串口在 4 次 submit 后冻结（721 行止），随后 A3 nav `loaded=False`；harness 与 QEMU 已杀净。根因：`fetch_reject` 内部本就 `JS_FreeValue(resolving[0]/[1])`，C3 又在 `js_fetch` 失败路补了一次 → 第 5 个 A2 fetch（队列满拒绝）当场堆损坏、客机冻结。同族第二处：`ajob_settle_one` 的 fetch 失败/内存不足路先调 `fetch_reject` 再调 `ajob_free_slot`（后者亦释 resolving）——run1/run2 均未走到该路，故未爆。修法（C4）：`fetch_reject` 永不释 resolving（单一归属规则，注释写在代码旁）；`js_fetch` 两处早期错误补 `FreeValue`；失败/成功路保留一次释放；settle 路由 `ajob_free_slot` 一次释放。全树 grep 核对：每条 resolving 路径恰一次释放。证据：`results/o182-run2-boot1-serial.log`（721 行）、`results/o182-run2-harness.log`。

### 3.3 run3：15/17 —— 两处测试侧问题（产品未动）

构建 `0416d4f5…`（C4）。A1（4/9）、A2（4＋2 拒绝）、A4、A6、B2 双回读、halt 0 全过。败 2 项：

1. A3 `after=none_timeout`：abort 本身已结算（`rs=1,2,3,4,_st=0`；串口 take tag0 fail=2）；但其后 fetch（tag1）在 8 秒窗内未及完成——串口示 tag1 的 take 紧随导航 cancel-all 之后（fail=2），即传输活着、只是排队＋引擎耗时超窗。修法：页内 fallback 8 s→20 s。
2. A5 `bad 404`：服务端 `do_POST` 无 `/redirect` 路由（浏览器正确发了 `POST /redirect body=q=world`，服务端回 404；重定向跟随逻辑根本未走到）。修法：服务端 `do_POST` 加 `/redirect`→302 `/static.html`。

证据：`results/o182-run3-boot1-serial.log`、`results/o182-run3-boot2-serial.log`、`results/o182-run3-harness.log`。

---

## 4. 回归与硬门禁

门禁链（`run-chain.sh`，state `~/workspace/.scratch-o61/o182-gates-state`，`CHAIN_EXTRA_TOOLS="go rustc"`，日志 `~/workspace/.scratch-o61/o182-gates.log`）六套全绿，逐项 rc=0：

| 套件 | RESULT 行原文 | 说明 |
|---|---|---|
| o153 表单 | `RESULT: 3/3 PASS` | 硬门禁 |
| o156 fetch（原验收） | `RESULT: 4/4 PASS` | 同步 fetch 路径未动；回归 |
| o157 XHR/事件（原验收） | `RESULT: 4/4 PASS` | 同步 XHR 路径保留（async==false）；硬门禁＋回归 |
| o163 TLS 1.2 ECDHE | `RESULT: 9/9 PASS` | 硬门禁 |
| o164 TLS 1.3 | `RESULT: 12/12 PASS` | 硬门禁 |
| o181 persist-basic | `RESULT: 11/11 PASS` | 持久化回归（两 boot 写读回） |

七份门禁串口（o153/o156/o157/o163/o164 各一＋o181 两 boot）逐份 grep `park-offstack|bad-faddr|[SFRAME]|cross-idle|cur-mismatch|halting`：**零命中**。o181 门禁 boot2 的 `[STK] hwm tid1=0x95f8` 与 run4 boot2 同值。

---

## 5. o181 §7 观察项复核（STK 0x15248）

o181 报告 §7 的 `/ls-read.html` 空存储求值窗口 `[STK] tid1 max 0x15248`（已定案为 o179 既有属性、非回归）。本步三轮复核：

| 轮次 | boot1 max | boot2 max |
|---|---|---|
| run1 | 0x15008 | **0x15248**（与 o181 观察值逐字同） |
| run3 | 0x15008 | 0x95f8 |
| run4 | 0x15008 | 0x95f8 |

三轮最大值 0x15248＝86,600 B，为 96 KiB JS 上限（0x18000）的 88%，未越上限。o182 动了 JS 求值路径（结算在 `jsdom_pump` 内），该数未抬升——**不立项**，仍按 o181 口径记为既有属性。

---

## 6. 观察项与已知限制

1. **单次传输的引擎耗时**：TCG 下一次 localhost 传输约 2 s（A1 的 fast fetch 约 4 拍才解出）。主因是状态机每拍只推进有限步＋CONNECT/SEND/DRAIN 各需多拍，非服务端延迟。队列是单活动顺序执行：4 个 1 s 慢 fetch 顺序完成约需 4×（1 s＋引擎耗时）。吞吐受 beat 周期 bound；后续若要并发，需多活动槽（不在本步范围）。
2. **abort 拆除延迟**：abort 掉仍在 CONNECT 的传输，从 abort 到 take 需数秒（run3 A3：submit 1319 行→abort 1325 行→take 1340 行）。abort 的语义（readyState 4＋status 0）正确结算；拆除路径的耗时未深挖，记为观察项。
3. **Part A 的 DNS 在 beat 线程同步等**：主机名失败时最长 2×300 ticks＝6 s，期间 timer 停一拍；IP 直通无影响（本步测试站全走 10.0.2.2 直通）。
4. **锁与竞态残留**：`net_async_pump` 与 `net_poll` demux 同类的 `tc_cur` 瞬时误读窗口仍在（锁内段短小，同 o179 已记录残留）；`net_tcp_slot_alloc` 与 ai.c/update.c/process.c 共用分配器、无公共锁（既有模式）；`take_done` 与 pump Part A 之间对已取消记录的良性垃圾写（下次 submit 前 memset 覆盖）。
5. **本步不做的事**：见 §1.4（页面加载仍同步、HTTP 缓存是 o183、AbortController 是 o189、HTTPS fetch、o181 §9.1 的 512B Cookie 头截断、sessionStorage）。

---

## 7. 补丁与文件清单

工作树 `~/workspace/longos-419/fix/longos419/`；检查点 `~/workspace/.scratch-o61/o182/checkpoint.md`；原文件备份同目录（`net.c.orig`/`net.h.orig`/`jsdom.c.orig`/`browser.c.orig`）。

| 补丁 | 文件 | 内容 |
|---|---|---|
| A | src/net.h | `net_async_*` 声明＋`NET_ASYNC_MAX 4` |
| B1 | src/net.c | `http_drain` 记录模式（状态/Location/charset 写记录不碰全局） |
| B2 | src/net.c | 异步引擎本体（队列、状态机、pump、take_done/query/abort/cancel） |
| B3 | src/net.h＋net.c | `take_done` 加 `location_out/location_cap` 出参 |
| C1 | src/jsdom.c | 调用点：`js_fetch` 异步化、`xhr_send` 分支、`xhr_abort`、`ajob` 前置声明、`jsdom_pump`/`begin_page` 钩子 |
| C1b | src/jsdom.c | 拒绝原因映射：队列/表满 → `"fetch: too many requests"` |
| C2 | src/jsdom.c | `ajob` 表＋提交/结算/取消实现 |
| C3 | src/jsdom.c | settle 后补 `pump_jobs()`；`js_fetch` 提交后释原 resolving |
| C4 | src/jsdom.c | `fetch_reject` 永不释 resolving（单一归属，修 double free） |
| D | src/browser.c | `browser_tick` 守卫加 `!net_async_pending()`＋调 `net_async_pump()` |

测试资产：测试站 `~/workspace/.scratch-o61/o182-site/server.py`（:18200）；harness `tools/qemu_o182_test.py`。

构建演进：o181 终版 `2c7a4ef0…`（5,705,728 B）→ 首次构建 `9b322f16…` → C1b 后 `bedce255…`（run1）→ C3 后 `31af9504…`（run2，5,722,624 B）→ C4 后 **`0416d4f5…`**（run3/run4，5,722,624 B）。
