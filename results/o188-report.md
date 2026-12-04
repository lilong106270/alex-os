# o188 WebSocket wss:// — 收官报告

- **终版构建**：`9b79572be8b86cc998432eb724ad97bb8390ff16ed7d4805b52073cd5550ac96`，5,871,104 B（o187 终版 `6d416ce9…` 5,849,600 B，+21,504 B）
- **日期**：2026-11-11
- **主验收**：run4 **22/22 PASS**（harness `tools/qemu_o188_test.py`，测试站 `~/workspace/.scratch-o61/o188-site/`，四端口 18801–18804）
- **门禁六套**：六套全绿（见 §5），.pass 6 个
- **全轮零 halt 签名**；[STK] hwm tid1 max 0xC900、tid2 max 0xF528，均未越 96 KiB 上限（0x18000）

## §1 目标与范围

wss:// 绝对 URL：TLS 握手（复用 1.2/1.3 栈，SNI 与证书验链按既有口径）→ WebSocket 握手（验 101＋Sec-WebSocket-Accept）→ 帧收发复用 o184 的 wsframe/pump（文本/二进制、分片重组上限 128 KiB、ping 自动回 pong、close 握手、事件 open/message/error/close、readyState 四态、多连接上限 4）。

- ws:// 明文路径保持原样，未动。
- 相对 URL 的 ws/wss 解析仍留 o189（本步只做绝对 wss://）。
- 不做：o189 覆盖小项、下载/上传改动。

关键约束（o180 §1）：wss 不能走 `net_https_get` 的一次性 512 KiB 静态缓冲；TLS 记录层必须流式化（增量握手＋非阻塞收发），否则大帧/长连接走不通。本步按此约束实现，未做假通。

## §2 设计定案：方案 B——会话化＋增量握手＋slot 非阻塞传输

### 2.1 会话化（TLS 单例 → 每会话）

o187 的 TLS 是单例：`tls_connect`/`tls_read`/`tls_write`/`tls_close` 走 slot 0 的 `net_tcp_*`（`net_busy` 守护），静态状态约 40 个变量；`net_https_get` 是"一次握手＋同步收发＋关"模式。wss 要 4 并发，必须把 TLS 状态改成每会话。

- 新头 `src/tls_sess.h` 定义 `struct tls_sess`，含 tls.c＋tls13.c 全部每连接状态；**不含共享的 512KB 根束**（`store_buf/store_ok/store_len` 保持全局，`load_store` 的 `store_ok` 时直接返回幂等 guard）。
- `sniff_copy/sniff_len` 是死字段（只写不读，grep 实证），已删。
- tls.c/tls13.c 的静态变量移入结构体后用 `#define name (tls_cur_sess->name)` 别名使既有逻辑行零改动；唯一全局当前指针 `tls_sess_t *tls_cur_sess`（tls.c 定义，tls13.c extern），与 `tc_cur` 同款模式。每个 TLS 入口先设指针：legacy 路径指向文件静态 `tls_legacy`；wss 路径指向 `tls_pool[idx]`。串行化靠 net_busy（legacy 与 WS pump 互斥）＋pump 单线程。
- 结构体内的指针（如 certs 指向 hs_buf/t13_hs）永远指向同一会话的缓冲，无 swap/memcpy，不存在悬空。
- `#define` 别名与 `s->字段` 冲突的坑：预处理器按 token 展开，`s->hs_len` 也会被展开成非法形式。修法：新代码里凡字段名是宏名的，一律用**裸名**（调用点已保证 `tls_cur_sess == s`，裸名即会话字段）；`tls_sess_reset` 入口先置 `tls_cur_sess = s` 再用裸名。

### 2.2 增量握手（pump 每 beat 推进）

- 记录读取改两段式：staging（`rec_got/rec_want`、`t13_rec_got/t13_rec_want` 新字段）＋解密（从 `read_record`/`t13_read_record` 原样抽出为 `read_record_decrypt`/`t13_read_record_decrypt`，legacy 阻塞路径行为不变）。
- 传输原语（tls.c，slot 感知，`tls_cur_sess->slot` 分支）：`tls_send_bytes`（slot≤0 → `net_tcp_send`；slot>0 → `net_tcp_slot_send_nb`）；`tls_recv_avail`（nb drain，只在 slot>0 时用）。
- 新 API（tls.h）：`tls_sess_alloc/free`、`tls_sess_begin(idx, host, slot)`（重置会话态＋存 host/slot）、`tls_sess_hs_step(idx)`（0=open / 1=need more / -1=fail，`tls_sess_err` 取标签）、`tls_sess_read(idx, out, cap)`（>0 字节 / 0 暂无 / -1 错）、`tls_sess_write(idx, data, len)`（单次一条 ≤4096 记录）、`tls_sess_close(idx)`（尽力发 close_notify 再 FIN）、`tls_sess_open(idx)`、`tls_store_ensure()`（Part A 无锁段加载 /CA.BND，不在持 net_rx_lock 的 Part B 内做 VFS 读）。
- 握手驱动（新代码，显式 `s->` 访问）：1.2：TLS12_SEND_CH（建 CH＋hs_send）→ TLS12_WAIT（`hs_next_nb` 循环，SH/Cert/SKE/SHD 与现行 `tls_connect` 同款处理；SH 遇 1.3 → 移交 1.3 驱动，带 SH 消息＋CH 快照＋ks_x_priv/ks_ec_priv＋CA 锚；降级哨兵检查保留）→ 链验＋发 CKE/CCS/Finished → TLS12_WAIT_FIN（读 CCS＋Finished 验签）→ DONE。1.3：TLS13_WAIT_FLIGHT（`t13_hs_next_nb` 循环，EE/Cert/CV/Finished 同款处理；got_fin → 链验 → master/app epoch → 发 client Finished）→ DONE。持久状态（transcript `t13_transcript_t`、epoch rd/wr、c_hs/s_hs、hs_secret、su、sel_group/share、cert 状态、got_* 标志）移入会话字段（`hs13_*` 前缀；`t13_transcript_t`/`t13_epoch_t` 定义从 tls13.c 移到 tls13.h）。`hs_next_nb`/`t13_hs_next_nb`：NEED_MORE 用新哨兵 -3；缺字节时本 beat 返回，下一 beat 继续。
- 数据路径：`tls_sess_read` 先服务 app_buf/d_app 暂存；再 `read_record_nb` 一次：NEED_MORE → 0；错 → -1；alert → 0（关）；type 23 → 暂存后服务；type 22（1.3 post-hs）→ 处理后有界重试（≤4 次，禁无界递归）。
- 每 slot rxbuf 16 KiB < TLS 记录最大 18,437 B：增量 staging 用会话侧 rec_buf/t13_rec（rec_got/rec_want 跟踪），不只靠 peek rxbuf。
- `tls13_hs_step` 是 `while (!got_fin)` 循环整段消费 flight（非逐消息每拍一步）；pump 每拍对每记录调一次 `tls_sess_hs_step`。

### 2.3 WS 引擎集成（net.c）

- `ws_rec_t` 加 `int tls_idx`（-1=明文）；新阶段 `WS_ST_TLS_HS = 7`（CONNECT 之后、HS_SEND 之前）。
- wss 记录在 HS_SEND/HS_READ/OPEN 各阶段改走 TLS 加解密；teardown 尽力发 close_notify 再 FIN 并释放会话（`tls_sess_close` 不关 TCP slot——WS 引擎负责 teardown；`tls_sess_fail` 只置 hs_err/hs_phase/is_open）。
- Part A（锁外）：解析出 `wss://` 时调 `tls_store_ensure()`（根束加载）；分配 TLS 会话（失败 → error+close 1006）；`tls_sess_begin(idx, host, slot)`。Part B：TLS_HS 阶段调 `tls_sess_hs_step`（每 beat 一次）；OPEN 阶段：写帧前 `tls_sess_write` 加密（帧先在栈上拼好，≤1400 B 一段发；大帧分段时每段单独加密成一条 TLS 记录），读帧前 `tls_sess_read` 解密进 `rxb[4096]`。
- 锁纪律：pump 持 js_lock；`tls_sess_read/write` 与 `net_tcp_slot_*_nb` 均不睡眠、不跨等待持有（o179 option B）。`tls_sess_*` 只在 pump Part B（持 net_rx_lock）内调用；legacy `tls_connect/read/write` 保持原样（slot 0）。
- `net_tcp_slot_read_nb`/`net_tcp_slot_send_nb`（net.c 新增）：read_nb 用 ws_consume_slot 式前向 memmove 消费（不用 `net_tcp_read` 的 rdpos 游标，因 pump 直接读 tcp_rxlen）；send_nb 直接 tcp_send、≤1400 分块、不等 ACK，tc_cur 自行保存/恢复。

### 2.4 jsdom.c

`js_ws_ctor` 对 `wss://` 绝对 URL 放行（o184-fix 同款：先判原始 URL 前缀；`resolve_url` 只直通 http(s)://）。`ws_parse_url` 扩展认 `wss://`、默认端口 443；Host 头 `:port` 省略条件按 scheme 默认端口处理。

## §3 实现清单

| 文件 | 改动 |
|---|---|
| `src/tls_sess.h`（新建，4,699 B） | `struct tls_sess`（1.2＋1.3 全部每连接状态）＋阶段常量＋TLS_NEED_MORE (-3)＋TLS_REC_MAX 18432 |
| `src/tls.h` | o188 API：TLS_SESS_MAX 4；`tls_sess_alloc/free/begin/hs_step/err/read/write/close/open`；`tls_store_ensure()`；`tls_send_bytes`；`tls_recv_avail`；`tls_sess_fail` |
| `src/tls.c` | 补丁 1–6b：`#include "tls_sess.h"`；删每连接静态变量，改 `tls_cur_sess`＋`tls_pool[4]`＋`tls_legacy`＋51 条别名；`tls_send_bytes`/`tls_recv_avail`；`tls_sess_ensure_init`（magic cookie 惰性初始化，o165 同款）／`tls_sess_reset`／`tls_sess_alloc/free/begin/err/open`；`tls_store_ensure`；`read_record_decrypt`＋`read_record_nb`＋`hs_next_nb`；`tls12_send_ch` helper（ClientHello 构建抽取）；`tls12_send_cke` helper（链验＋CKE/CCS/Finished 抽取）；`tls12_hs_step`／`tls_sess_hs_step`／`tls12_read_nb`／`tls_sess_read/write/close`；legacy 入口（`tls_connect/read/write/close/unpinned/peer_fingerprint`）先设 `tls_cur_sess = &tls_legacy` |
| `src/tls13.h` | `#include sha256.h/sha512.h/gcm.h`；`t13_epoch_t`／`t13_transcript_t` 移入（置于 `t13_suite_t` 定义之后）；声明 `tls13_hs_begin`／`tls13_hs_step`／`tls13_read_nb` |
| `src/tls13.c` | 补丁 A–F：`#include "tls_sess.h"`；删本地 typedef 与 `static x509_cert_t t13_certs[4]`；`extern tls_cur_sess`＋15 条别名；`t13_write_record` 两处 `net_tcp_send` 改 `tls_send_bytes`；`t13_read_record_decrypt`＋`t13_read_record_nb`（dummy CCS 外层 20 型单字节 0x01 同款处理）；`t13_hs_next_nb`；`tls13_read_nb`（post-hs 消息内联处理，有界循环 ≤4 轮代替尾递归）；`tls13_hs_begin`（解析 SH：suite/sel_group/sel_share；共享密钥 x25519 或 P-256 ECDH，用 `s->ks_x_priv/ks_ec_priv`；transcript 以 `s->ch_snap`＋sh_msg 初始化；key schedule 到 handshake epoch）与 `tls13_hs_step`（EE/Cert/CV/Finished 循环，got_fin 后链验→master 推导→client Finished 发送→handover）；legacy `tls13_handshake` 保持原样 |
| `src/net.h`／`src/net.c` | 声明＋实现 `net_tcp_slot_read_nb`／`net_tcp_slot_send_nb`；WS_ST_TLS_HS=7；`ws_rec_t` 加 `is_tls`／`tls_idx`；`ws_teardown_locked` 先 `tls_sess_close`＋`tls_sess_free` 再发 FIN；`ws_parse_url` 加 `is_tls_out`；`ws_build_hs` 的 Host `:port` 省略条件按 scheme 默认端口；pump Part A 调 `tls_store_ensure`；RESOLVE→CONNECT 后 wss 分配会话＋`tls_sess_begin`（失败 → 1006 "no tls"）；CONNECT 完成时 wss 进 TLS_HS；HS_SEND/HS_READ/OPEN/CLOSING 各阶段 wss 走 `tls_sess_write/read` |
| `src/jsdom.c` | `js_ws_ctor` 删 wss:// 抛错分支，绝对 ws:// 与 wss:// 均原样拷贝；末尾前缀检查同时接受两种（`url must be ws:// or wss://`） |
| `tools/qemu_o188_test.py`（新建，22 项） | 复用 o184 harness 结构；B1=https://10.0.2.2:18801、B4=https://10.0.2.2:18804；nav() 用 urlparse 取 path；W2 beacon 超时放宽到 180s |
| `~/workspace/.scratch-o61/o188-site/server.py` | 复用 o184 站（323 行）＋ssl.wrap_socket；四监听端口：18801 好链 TLS 1.3、18802 stranger、18803 wrongname、18804 好链 TLS 1.2-only；端点 /echo /frag /ping /notws 同 o184；probe.py 宿主探活四端口全 PASS |

补丁纪律：全部经 python 脚本＋assert 图案命中＋grep 逐锚点验证；多段补丁逐段单独落盘。构建期修过 5 类问题（typedef 顺序、#define 别名与 `s->字段` 冲突、注释内 `*/` 提前闭合、`T13_REC_MAX` 定义误删、`tls12_send_ch` 抽取多带一个 `{`），均见 checkpoint.md。

## §4 主验收四轮

终版构建 `9b79572b…`；run1 构建 `78bb52f8…`（5,871,104 B）。

### run1：18/22 PASS（构建 78bb52f8）

通过：W1（wss 1.3 握手＋文本/二进制回显＋close 1000）、W3（分片）、W3ping（ping/pong＋server PONG-OK）、W4b（非 WS 端点 `err=yes_close=1006_rs=3`）、W6（陌生根 `err=yes_close=1006_rs=3`）、W7（错名 `err=yes_close=1006_rs=3`）。STK max 0xc900；halt 签名 0。

失败 4 项＝3 根因（均已定案并修复）：

1. **W2 `err:tls`**：70KB 回显死在接收侧。服务器侧已收全 70KB 帧并回显；客机 TLS 握手 ok、WS open 后 `fail tag=00000000 code=000003EE tls`，TLS 层无诊断行。根因：1.2/1.3 四处同款检查 `rlen > sizeof(app_buf/d_app)`，两应用层暂存缓冲仅 8192 B，而 TLS 记录明文上限 16384 B（Python ssl 回显正是 16KB 记录）→ -1。TCP 层已排除（tcp_input_body 只收能装下的、未收的不 ACK 由发送方重传，无丢字节；`net_poll` 每拍上限 96 包亦非瓶颈）。**TLS 1.3 加密记录外层类型恒为 23**（内层才是 22/21），`t13_read_record_nb` 里 `if (hs13_hdr[0]!= 23 && e->on) return -1;` 是正确的，ticket 走内层 22——该怀疑已排除。
2. **W5 页加载失败（`[NET] https fail hostname`）**：legacy 1.2 握手主机名校验失败，服务器侧从未收到 /w5.html GET；21 次 "handshake ok" 全是 ver=1.3，零次 1.2 成功。根因：`tls_connect` 从未给 `tls_legacy.host` 赋值（`tls_sess_reset` 不碰 host、注释写明"留给调用方"），而 `tls12_send_cke` 用 `s->host` 验主机名；1.3 路径因 `tls13_handshake` 直接传 `host` 参数、wss 路径因 `tls_sess_begin` 设 host，均无事。
3. **W4 只开 3/4**（`open=1_open=2_open=3_open_timeout=3`）：4 个握手约 4.7s 等距完成，第 4 个在 20s 超时边缘才完成 TLS 握手、来不及走 WS 握手；无 fail 行，是卡住非失败。已排除：pump 每 beat 轮询全部记录、tcp_send 不等 ACK 不阻塞、net_poll 96 包上限、server 侧并行 0.02s。串行机制未完全定案（见 §8）。

### 修复 A+B+C（run1 → run2）

- **修复 A**：`tls_sess.h` 里 `app_buf[8192]`→`app_buf[18432]`、`hs13_app[8192]`→`hs13_app[18432]`（18432＝T13_REC_MAX，覆盖法定最大记录明文；legacy 1.2/1.3 的同款检查一并受益）。
- **修复 B**：`tls_connect` 内补 `tls_legacy.slot = 0`＋按 `tls_sess_begin` 同款拷 host。
- **修复 C**：`tls12_hs_step` 的 1.3 移交处 `s->hs_phase = TLS_HS_13_WAIT; return 1;` → `return tls13_hs_step(s);`（`tls13_hs_begin` 自包含：SH 已哈希进 transcript，不留指针，立即接管安全；flight 已到即可当拍消费；每握手省一拍）。

重构建通过：`9b79572b…`，5,871,104 B（尺寸与 run1 构建相同——扩大的两缓冲在.bss，不占文件体积；哈希变是构建时变成分所致）。

### run2：被平台运行时重启打断（无效轮）

发车后约 8m51s，运行时重启杀死 harness（session proc_56a41694b798 无确认终态）；现场核实 QEMU/harness/server 全无残留；状态目录只有磁盘镜像，无 harness.log；串口存活于 boot1/serial.log（2457 行，已拷 `results/o188-run2-partial-serial.log` 存档）。

run2 串口证据（W1–W3ping 全过，W4 未裁决）：W1 `open=yes_text=ok_bin=ok_close=1000_clean=true_rs=3`；W2 `len=70000_sum=4550000_ticks=41_rs=1`（修复 A 生效）；W3 `frag=ok_echo=ok_rs=1`；W3ping `echo=ok_rs=1`（server PONG-OK）。W4：4× submit 后 20s 定时器触发，beacon `open_timeout=0`——opened=0（run1 为 opened=3）；串口显示 4 路 TLS 握手只完成 3 路，第 4 路未完成；`[WS] open tag=0` 已出现但 JS onopen 在定时器触发前未交付。同期平台正发生导致重启的事件，疑宿主争用拖慢客机/服务器双侧；不能据此判定修复 C 失效。随后 VM 换代：`which qemu-system-x86_64 clang ld.lld musl-gcc go rustc` 全空、/tmp 探针全清；按 o183 模板全套恢复（`o183/recover_o183.sh`：RECOVER_RC=0/RUNTIME_RC=0/DEV_RC=0；pkg-config gtk 3.24.41/gdk-pixbuf 2.42.10/Qt6Widgets 6.4.2/xkbcommon 1.6.0 全对基线；PROBES-OK，wlkeymap 64755，p*bin 60 个，手工七件齐，/tmp/gotest 在位）后重跑。

### run3：21/22 PASS（构建 9b79572b）

W1/W2（`len=70000_sum=4550000_ticks=40_rs=1`）/W3/W3ping/W4（`open=1_open=2_open=3_open=4_throw=yes`——修复 C 目标达成）/W5（`open=yes_text=ok_close=1000_clean=true_rs=3`，修复 B 生效）/W6/W7 全过；STK max 0xc900；halt 签名 0（串口 `results/o188-run3-serial.log`，4452 行，直接 grep 核实 park-offstack/bad-faddr/cross-idle/cur-mismatch 全 0、0x0D fault 0、TLS handshake ok 28 行）。

唯一失败 **W4b `timeout_rs=0`**（期望 `err=yes_close=1006_rs=3`）：产品侧行为正确——串口 3569 行 `[WS] fail tag=0 code=1006 hs reject`，非 101 响应被正确识别、记录以 1006 失败，仅比 beacon（3570 行）晚一拍，JS 的 onerror/onclose 没赶上页内 15s 定时器。时序证据（server requests.log，墙钟）：GET /w4b.html @1794391275.4 → GET /notws @1794391290.5（提交后约 10s 才到站）→ beacon @1794391295.6；页内定时器 eval+15s ≈ 1295.5，与 fail 几乎同时到期。W1/W5 单路握手亦约 5–10s（页取回→beacon 各 30s/28.6s），本环境 wss 握手本身就贵（TLS 握手 2 RTT × beat 节律），15s 预算对 wss 否定路径偏紧。定性：测试环境时序边际，非产品逻辑缺陷；原样重跑 run4 定性。

### run4：22/22 PASS ✅（构建 9b79572b，收官轮）

| 检查 | beacon / 证据 |
|---|---|
| W1 wss 1.3 握手＋文本/二进制回显＋close 1000 | `open=yes_text=ok_bin=ok_close=1000_clean=true_rs=3` |
| W2 70KB 回显逐字对 | `len=70000_sum=4550000_ticks=41_rs=1` |
| W3 分片重组 | `frag=ok_echo=ok_rs=1` |
| W3ping ping/pong | `echo=ok_rs=1`＋server PONG-OK True |
| W4 并发 4＋第 5 个抛错 | `open=1_open=2_open=3_open=4_throw=yes` |
| W4b 非 WS 端点 | `err=yes_close=1006_rs=3`（run3 边际未复现，确认为偶发） |
| W5 TLS 1.2 回显 | `open=yes_text=ok_close=1000_clean=true_rs=3` |
| W6 陌生根 fail-closed | `err=yes_close=1006_rs=3` |
| W7 错名 fail-closed | `err=yes_close=1006_rs=3` |
| server CLOSE-1000 | True |
| STK | hwm tid1 max 0xC900、tid2 max 0xF528（均 < 0x18000） |
| halt 签名 | 0（串口 `results/o188-run4-serial.log`，5787 行，直接 grep 核实） |

## §5 回归门禁六套（终版构建）

链 `o188-gates-state`（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`，裸文件名顺序 o153、o157、o181、o182、o163、o164；一发跑完，中途无中断，CHAIN-EXIT=0，耗时约 42 分钟）。

| 门禁 | RESULT | .pass |
|---|---|---|
| o153 | 3/3 PASS | ✓ |
| o157 | 4/4 PASS | ✓ |
| o181（persist-basic） | 11/11 PASS | ✓ |
| o182 | 17/17 PASS | ✓ |
| o163 | 9/9 PASS | ✓ |
| o164 | 12/12 PASS | ✓ |

六套全绿，.pass 6 个（各套 RESULT 行均与 `o188-gates-state/<test>.log` 末行一致，非旧段复用）。链日志：`o188-gates-state/chain.log`。



## §6 证书与锚定

- 测试证书复用 o166 资产 `~/workspace/.scratch-o61/o166-tls/`：好链 `chain_full.pem`（leaf SAN IP 10.0.2.2，2026-01-01 至 2028-01-01，interA 签发，rootA 已入 /CA.BND）＋`leaf1.key.pem`。生产路径走 /CA.BND 验链，**无测试旁路进终版**。
- 负向：`chain_stranger.pem`＋`leafB.key.pem`（rootB 不在盘内，应 "untrusted"，实测 W6 `err=yes_close=1006`）；`chain_wrongname.pem`＋`wrong.key.pem`（SAN 10.0.2.99，应 "hostname"，实测 W7 `err=yes_close=1006`）。
- 宿主探活（每轮发车前）：curl -k https://127.0.0.1:18801/notws 与 18804 的 /notws 均回 "plain http"；probe.py 四端口 ALL PASS（18801 TLS 1.3 验 rootA＋WS 回显；18802 以 rootA 验应拒 "self-signed certificate in certificate chain"；18803 以 rootA 验应拒 "IP address mismatch"；18804 TLS 1.2 验 rootA＋WS 回显）。
- 证书核实：chain_full.pem 2 张（leaf＋interA）、chain_stranger.pem 2 张（leaf 直签 rootB）、chain_wrongname.pem 2 张（leaf issuer interA、SAN 10.0.2.99）。

## §7 未跑项与理由

- **20 站未跑**：本步不改页面取回/布局（只改 WS 引擎＋TLS 会话化＋jsdom ctor 前缀检查），取回路径的回归由门禁 o163/o164（TLS）与 o182（异步取回）覆盖。
- **install 未跑**：播种路径未动（不进 install 播种：/WEBDATA/ 同款口径，TLS 会话化无新播种文件；签名偏移未变——未改 EFI 布局，构建尺寸变化来自.bss 与代码段，未动 CABND/FONT 槽位）。

## §8 遗留与差距

1. **相对 URL 解析仍留 o189**：`new WebSocket("/echo")` 等相对形式未做；`resolve_url` 只直通 http(s)://，ws/wss 相对解析与 o184 遗留一致。
2. **Origin: 不发**：握手请求无 Origin 头（o184 遗留）。
3. **二进制消息以 JS 字符串交付，载荷限 0x01–0x7F**（o184 遗留）：`sendBinary(str)` 临时口；真 ArrayBuffer/Blob 值未做（与 o185/o186 的 Blob 议题合并）。
4. **W4b 15s 页定时器边际**：run3 一次 `timeout_rs=0`（fail 比定时器晚一拍），run4 未复现、run1 曾通过。机制：本环境 wss 握手约 5–10s（TLS 2 RTT × beat 节律），15s 预算偏紧；产品侧 reject＋1006 逻辑本身正确。如后续再现同签，优先放宽页定时器（检查目的是 reject 语义而非 15s 预算），而非改产品。
5. **4 路并行握手疑似串行化（未定案）**：run1 的 4 路握手约 4.7s 等距完成、第 4 路卡在 20s 超时边缘；run3/run4 则在 20s 内全开。机制未完全定案——已排除 pump 轮询、tcp_send 阻塞、net_poll 96 包上限、server 侧并行（宿主实测 0.02s）；`tls13_hs_step` 是整段消费 flight 的 while 循环，逐消息序列化已排除。留待后续观察，不阻塞收官。
6. **TLS 1.2 覆盖窄**：W5 只覆盖 ECDHE-RSA-AES128-GCM（Python 默认 1.2 套件）；P-256 组（ECDSA SKE 路径）在 wss 下未单独覆盖。
7. **wss 握手延迟**：本环境单路 wss 握手约 5–10s 墙钟（vs ws:// 约 2–3s），主因 TLS 2 RTT × beat（~500ms）节律＋TCG 慢速；非功能缺陷，但交互体验上首连偏慢，留网络现代化步再议。
8. **TLS 会话池上限**：TLS_SESS_MAX 4，与 WS_MAX 4 对齐；第 5 个并发 wss 构造器抛错（W4 `throw=yes` 实测），属既定上限非缺陷。

## §9 证据清单

- 终版构建：`~/workspace/longos-419/fix/longos419/build/BOOTX64.EFI`（`9b79572b…`，5,871,104 B；构建时变成分所致，无改动重构建哈希亦不同，以源码状态＋尺寸＋本轮实测哈希为准）
- 主验收 harness：`tools/qemu_o188_test.py`；测试站：`~/workspace/.scratch-o61/o188-site/`（server.py＋probe.py）
- 串口存档：`results/o188-run2-partial-serial.log`（run2 被重启打断，2457 行）、`results/o188-run3-serial.log`（4452 行）、`results/o188-run4-serial.log`（5787 行）
- 工作笔记：`~/workspace/.scratch-o61/o188/checkpoint.md`
- 门禁链日志：`~/workspace/.scratch-o61/o188-gates-state/chain.log`（见 §5）
