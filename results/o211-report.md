# o211 收官报告：HTTP/2 多路复用＋流优先级＋服务器推送

**结论：收官。主验收 103/103 PASS；门禁六套 56/56；install 17/17；20 站小样本 A2/B2、halt 0。**

- 终版构建：`c37c49cbb70e1110722f3920833dec7c97507018dee66eaa937720760b8d6f5c`（6,085,120 B）
- 签名槽：CABND `0x5ca090` / FONT `0x5ca110`（RVA 0x5cc090/0x5cc110；fresh map＋节表算术＋marker 搜索三法一致，与 o211 原值相同、布局未移位，cabnd.h 无需改动）
- o200 settle 重跑 24/33（两次一致），系下载进度/取消 UI 的既存时序问题、与 o211 改动无机制关联，下载本体正确，不阻塞收官（见 §7）；同族 halt 新增 0 例，仍为 23 例

## 1. 实现内容

按 o204 评估稿 o211 节定版（评估稿为准；o212 TLS 会话恢复、o213 P-384/OCSP/HSTS、o208 两项产品差距、gzip over h2 均不在 o211 范围）。

- **多路会话 `h2m_`（`src/h2.c/h`）**：`h2m_sess_t`（io、共用 `hpack_dec_t`、next_id 奇数自 1、peer_max_conc 默认 100、open_count、goaway/settings_seen、streams[8]、on_push_complete 回调＋ctx、deadline、头块重组状态）；`h2m_open`（前言＋SETTINGS，读到对端 SETTINGS 回 ACK，记 MAX_CONCURRENT_STREAMS 0x3）；`h2m_request`（HEADERS 带 PRIORITY 标志 0x20＋5 字节优先级，权重 CSS 220/JS 200/IMG 100/其他 80；返回 0/-1/-2）；`h2m_drive`（按流 ID 分发 DATA/HEADERS/CONT/PUSH_PROMISE，每 chunk 消费后发连接＋流两级 WINDOW_UPDATE，GOAWAY 不再开新流、RST 标记失败，PUSH_PROMISE 解 promised 头重建 URL 注册 promised 流）；`h2m_stream_state` / `h2m_release` / `h2m_mark_dead`。`h2m_stream_t` 新增 cc_max_age/cc_has_max_age（`h2m_parse_cc` 在 HEADERS 解码时从 cache-control 填，no-store→不存、无 max-age→不存）；on_push_complete 回调带 (max_age, has_max_age)。`h2m_drive` 增加推送宽限：目标流完成后，若仍有推送流未完成，继续驱动至推送流全部完成或宽限 200 tick（2 s）到期。诊断行 `[H2M] open/stream done/push promised/push stored/goaway/rst`。自修 bug 一则：`h2m_finish_hblk` 曾先清零 hb_len 再传给 hpack_decode（传 0 长度），已改为先取 blen 再清零。
- **TLS（`src/tls.c/h`）**：新增 `tls_sess_alpn(int idx)`（读池会话 ALPN，空串表示未协商）。
- **持久 h2 连接 `h2conn`（`src/net.c/h`）**：单连接、一次一个 origin；记录 valid/is_tls/host[96]/port/ip/tcp_slot（1..7）/tls_idx/h2m_sess_t/last_used/magic（H2CONN_MAGIC 0x4832434E，防 .bss 脏）；叶子锁 h2conn_lock（volatile int＋__sync_lock_test_and_set，同 dns_lock 款，只包纯内存操作，I/O 关闭在标记失效后锁外做）；查找 host+port+scheme 匹配＋存活（slot active 且 !rst_got 且 !fin_got，TLS 另查 tls_sess_open）＋空闲 TTL 6000 tick；io 适配器 h2m_tcp_send/recv（net_tcp_conn_send/read，-1 且 slot 存活时 recv 返回 0 作瞬时争用）与 h2m_tls_send/recv（每次调用先 lx_net_lock 再 net_rx_lock，tls_sess_write 按 4096 分块，recv 返回 0 且会话已关时返回 -1）；h2conn_tls_hs（每步包锁、need-more 时 sleep 1 tick＋net_poll，30 s 截止）；h2conn_open（dns→slot alloc→TCP connect→tls_store_ensure→tls_sess_alloc→tls_sess_begin(idx,host,slot)→hs 循环→查 tls_sess_alpn；ALPN 非 h2 时关池会话＋slot、返回 -2；h2m_open 失败则关连接返回 -1）；h2_push_store 回调（status 200 且有 max-age>0 时 cache_store，URL 由 :scheme://:authority+path 重建）。
- **noh2 否定缓存（net.c 新增）**：origin 未协商 h2 时记 4 条／60 s TTL（noh2_known/noh2_remember，h2conn_lock 保护），避免每个非 h2 源每次取回都多一次 TLS 握手。
- **`net_http_cache_lookup`（公开，net.h 已声明）**：net_http_get_cb 同款新鲜命中语义（!no_cache && expires_tick && now<expires_tick；命中拷 body、cache_hits++、g_http_status=200；miss/stale 计 miss），返回 len 或 -1。
- **`h2conn_fetch`（单 URL）**：查 conn→开流（-2 时先驱动最早已开流腾位再重试一次）→驱动→读状态/cc→释放→status 200 时按 max-age 存缓存；err_label：noh2/goaway/protocol/timeout/tcp/busy。
- **`net_h2_multi_fetch`（公开，net.h 已声明）**：同源 URL 组（超 8 截断；混 origin 的跳过；解析失败的跳过）→先探缓存（已 fresh 命中则计入 stored、跳过流）→同一 h2conn 上全开流（按类设权重）→-2 时驱动最早已开流腾位重试→round-robin 驱动至全部完成；每流体 kmalloc 缓冲上限 CACHE_ENTRY_CAP（256 KiB，超限流 RST、留给后续 fetch_binary 正常重试）；完成且 status 200 时按 max-age 存缓存；失败流跳过；服务器不协商 h2 时逐 URL 走既有 net_https_get/net_h2c_get 顺序取回存缓存（静态 512 KiB 回退缓冲）；GOAWAY 后不再开新流、跑完在途流后关连接；返回存入缓存数（0..n），-1 表示 origin 完全不可达。
- **net_https_get / net_h2c_get 改接**：解析后先试 h2conn_fetch（noh2_known 跳过时直接走 legacy；DNS 先解）；成功返回；err noh2→记否定缓存后回落 legacy；tcp→回落 legacy（slot 0 仍可能连通）；其余失败（goaway/protocol/timeout/busy）诚实返回 -1 并置 https_err_label；成功时 https_unpinned_flag=false。legacy 路径（tls_connect＋o210 h2_get 单流＋HTTP/1.0）原样保留。net_h2c_get 同样先试 h2conn_fetch；goaway→返回 -2（调用方降级 http://，o210 口径）；tcp→回落 legacy slot 0 路径；其余失败返回 -1。
- **浏览器层真并发（`src/browser.c`）**：子资源取法分三阶段——CSS 在 css_prescan 的原始文本扫描里立即取，图在解析/渲染后取，脚本在 layout 后 run_page_scripts 取；fetch_binary 是逐个串行调用，单改 net 层给不出并发。唯一的统一批次点是 css_prescan：其内先做预取批——原始文本扫描收集同源 h2 子资源（`<link rel=stylesheet>` href、`<img src>`、`<script src>`，跳过已在缓存中的），调新增 `net_h2_multi_fetch(urls, n)` 批量取回进缓存；随后既有的各取点经 fetch_binary 缓存先查命中。页面本体流（stream 1）仍由 fetch_url 先取；批内 4 流并发开。fetch_binary 对 https:// 与 h2c:// 先查缓存（命中直接返回；http:// 保持 _nc 口径）；新增 h2c:// 分支→net_h2c_get（GOAWAY 时改写成 http:// 重试一次）。
- **本步修掉的真产品 bug（§3，o211-fix）**：`h2m_tls_recv` 在 TLS 池读返回 0（无数据）时不泵网络，致 h2m_open/drive 偶发 15 秒超时断连；修为无数据时先泵一次 `net_poll()` 再返回（锁已释放，无嵌套）。

## 2. 主验收（`tools/qemu_o211_test.py`，6 boot，103 项）

测试站 `~/workspace/.scratch-o61/o211-site/server.py`（venv python 常驻；hpack 4.2.0）：21101 h2c＋HTTP/1.1（beacon）同口、21102 控制、21103 TLS h2（ALPN h2,http/1.1）、21104 TLS 仅 http/1.1。真多路复用服务器：每连接一线程，select＋50 ms pump 帧循环；按流 ID 分发；响应 HEADERS 立即发，DATA 按权重轮询（每轮每流 max(1, weight//100) 个 4 KiB 块）；SETTINGS 回 ACK、PING 回 ACK、WINDOW_UPDATE 读掉；连接保持开放供复用（600 s）。页面：/multi.html（＋/a.css、/b.js、/c.png、/d.png）、/pri.html（＋/pri.css 20 KiB、/pri.js 20 KiB、/pri1.png、/pri2.png 约 100 KiB 有效 PNG）、/push.html（＋/push.css、/push.js，cache-control: max-age=60；收到 /push.html HEADERS 后先发 PUSH_PROMISE（promised id 2/4）再发页面响应）。控制端：/count、/reset、/reqlog、/stats（JSON：accepts、h2c_accepts、counts、weights、stream_done、maxconc、bodies、mode）、/mode?maxconc=N、/mode?rstimg=1、/mode?normal。

| 轮 | 结果 | 要点 |
|---|---|---|
| run1 | B1 失败后停 | 预取批并发正确，但子资源无 max-age 致缓存永不新鲜、常规取回重取（§3） |
| run2 | 93/102 | B2/B4/B6 全过；B1 peak 量具错、B3 站计数错、B5 h2m 超时（§3） |
| run3 | B1 复现后停 | B1 复现 h2m_open 15 秒超时，定案 net_poll 缺失的产品 bug（§3） |
| run4 | 85/100 | B1/B3/B5/B6 全过；B2 QEMU 中途死亡、B4 被 run3 残留 QEMU 污染站计数（§3） |
| **run5** | **103/103** | **全绿，halt 0** |

run5 明细（`~/workspace/.scratch-o61/o211-run5-state/RESULT.txt`）：B1 done=5、h2c_accepts=1、depth=4、计数全 1、体精确（379/32/28/67/67）；B2 done=5、css_tick=[7797]、js_tick=[7807]、img_tick=[7925, 7929]、权重 220/200/100/100、体精确（20480/20480/99632/99632）；B3 push-stored=2、两次导航后 /push.css、/push.js 计数均为 0、体精确（344/40/31）；B4 done=5、depth=2、peak=1≤2、计数全 1；B5 done=5、rst=1、/c.png=2、其余全 1；B6 done=5、h2c_accepts=1、计数全 1、体精确。STK max：tid1 ≤ 0xF608（62,984）、tid2 ≤ 0x79A8、tid3 ≤ 0x1258，均 < 192 KiB。全轮 halt 签名 0。QEMU 零残留（仅僵尸进程，无存活）。

并发度量口径：站端 open peak 是服务端假象（客机 TLS 帧分批到达、站每读一 HEADERS 就 pump，小资源当轮即完成，站报 peak=1），故 B1/B4 的并发断言改用客户端串口的最大同时开流深度（open 行增、done 行减）：B1 depth=4、B4 depth=2（恰为 maxconc 上限）。站端 peak 只记录、不作断言。

## 3. run1–run4 的问题与修复

### run1：子资源无 max-age 致缓存永不新鲜（测试站问题，不改产品）

run1 B1：beacon ok、STK 正常、halt 0，但 done=9（应 5）、各子资源计数 2。串口定性：预取批本身并发正确（4 流齐开 id 3/5/7/9、tick 7991–7993 齐完成、各存缓存），但随后常规取回报 `[CACHE] stale` 又重取——测试子资源无 `Cache-Control: max-age`，存进缓存的条目 expires=0 永不新鲜（o183 既定语义：无 max-age 的条目不新鲜，非产品回归）。修复（测试侧）：站 META 给全部 multi/pri 子资源加 `max-age=60`（push 资源已有）。

### run2：三处测试侧问题（均不改产品）

- **B1 peak=1**：站的帧循环每读一 HEADERS 就 pump 一次，小资源当轮即完成，下一 HEADERS 到时前一流已 done。站改 drain-then-pump（读完 socket 里现成全部帧再 pump 一次），宿主冒烟 peak 由 1→4；但客机 TLS 帧分批到达，站侧 peak 仍为 1，故 harness 最终改用客户端侧最大开流深度断言（见 §2）。
- **B3 站计数错**：站 `_push` 把推送也计入 `_counts`，致 /push.css、/push.js 计数为 1/2（客户端实际一次都没请求，全是 `[CACHE] hit`）。修复：`_push` 不再计 `_counts`（推送投递记在 `_stream_done`）。另 `/mode?normal` 没生效（`parse_qs` 丢无值键；好在每 boot 前 `/reset` 会复位 mode），改为查原始 query 串。
- **B5 h2m 超时**：见下 o211-fix（run3 定案）。

### o211-fix：`h2m_tls_recv` 不泵网络致 h2m_open 偶发 15 秒超时（真产品 bug，已修复并验证）

run2 B5 与 run3 B1 同形：页面 h2 取回卡在 FAST-RTX（25 字节重传）后 `[H2M] conn closed`、回落 legacy；预取批 0/4 存入；随后每次取回各开一条新 TLS+h2 连接，其中 3 条在 h2m_open 等服务端 SETTINGS 处 15 秒超时（`H2_FRAME_TICKS=1500`）空关；STK tid1 一度 143,768（仍 < 192 KiB 上限）。服务端每次都立即收到 preface 并发出 SETTINGS，客户端却 15 秒读不到——legacy h2_get 却能读到。

定罪链：net.c 是 polling-only（中断全屏蔽、一切接收靠 `net_poll()` 收割，见 net.c 头注），而池 TLS 读链（`tls_sess_read` → `tls13_read_nb` → `tls_recv_avail` → `net_tcp_slot_read_nb` 只拷 slot rxbuf）全程不泵，`h2_recv_exact` 只睡 1 tick 干等，全靠 beat 线程偶然泵到；beat 一时没泵到，`h2m_open` 就在 15 秒帧 deadline 超时。legacy 能走因 `net_tcp_read` 等待循环里泵 `net_poll()`；h2c 经 `net_tcp_conn_read` 也泵。唯独 h2m TLS 池读不泵。`h2m_drive` 的 RST 只坏该流、`h2conn_fetch` 单流 RST 不关连接——RST 处理本身无 bug，B5 的 RST 只是让已抖动的连接雪上加霜。

修复（`src/net.c` 的 `h2m_tls_recv`，仅此一处）：TLS 池读返回 0（无数据）时先泵一次 `net_poll()` 再返回（锁已释放，无嵌套；与各 blocking helper 同款口径；lx_net_lock 争用返回 0 的路径同样先泵）。验证：修复后 run4 B1 首试即加载成功（done=5、h2c=1、depth=4、STK 回落 62136），run5 103/103 全绿；B5 两次均 rst=1 且重试成功。

### run4 的两项非产品失败（均已在 run5 干净重跑中消除）

- **B2 QEMU 中途死亡**：boot2 的 QEMU 进程死亡（mon_fail 100），整 boot 全空。基础设施偶发，非产品问题。
- **B4 被 run3 残留 QEMU 污染**：停 run3 时杀错了 QEMU PID（杀了僵尸 15206，漏了存活的 boot2 QEMU），致 run3 boot5 QEMU（pid 19928，旧构建、无修复）残留存活、持续向站发请求，污染了 run4 B4 的站计数（/multi.html=2；run4 客机 50ms 内做完取页，站侧两次取页隔 43 秒、不可能同源）。残留客机已按精确 PID 杀掉。教训：杀 QEMU 必须按 `ps aux` 的 live 进程核对、不能只凭 pgrep（僵尸也匹配）。

## 4. 测试站冒烟与站 bug

宿主侧冒烟 `~/workspace/.scratch-o61/o211-site/smoke_h2c.py` **PASS**：1 根 h2c 连接开 4 流，status 全 200、体字节精确（32/28/67/67）、权重记录 220/200/100/100；修复后复验 peak=4、h2c_accepts=1。

站里修掉的真 bug 一则：`/push.html` 的预解码让同一 HPACK 块被解两次（动态表状态错乱），改为 `_handle_frame` 返回 path 再决定推送。另：冒烟客户端的 `send_frame` 漏发 payload 本体、status 键 bytes/str 错配（均系冒烟客户端 bug，站无辜）；`ThreadingTCPServer` 加 `allow_reuse_address`（TIME_WAIT 挡重绑）。

## 5. install 流程验收（`tools/qemu_o177_install_test.py`，原版）

**17/17 PASS**。P0 cabnd sig ok、cabnd 播种 sha512==宿主束、font sig ok、font 播种 sha512==宿主字体、P0 无 fault 行；B 卷独立启动 READY、解锁、浏览器开、cjk.html 加载、运行时 CJK 自播种 /FONT 加载成功、B 无 fault 行。证据 `~/workspace/.scratch-o61/o177-install-state/`（RESULT.txt＋serial.log＋serial-PB.log）。

注：本世代宿主 PEM 束 181,489 B，但 `cabnd.build_bundle()` 输出的 DER 拼合束仍是 131,407 B（与原版常量一致），故用原版测试；此前误建的 o211 副本（把 PEM 长度当成了 DER 束长度）已删除。签名槽 CABND 0x5ca090 / FONT 0x5ca110 在 install 流程中验证通过（cabnd/font 双签 ok）。

## 6. 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`）

状态目录 `~/workspace/.scratch-o61/o211-gates-state/`（六套）与 `~/workspace/.scratch-o61/o211-gate2-state/`（o157 重跑＋o197/o199/o200），**56/56**：

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS（首轮 3/4，domclick 原生点击未命中；重跑 4/4，确认点击抖动、非回归） |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

o163/o164 在门禁内重跑，覆盖“o211 动 TLS 握手后须重跑 TLS 套件”的评估稿要求。六个 `.pass` 标记齐全。

## 7. o197/o199/o200 settle 重跑

| 套件 | 结果 |
|---|---|
| o197（历史持久化） | 60/60 PASS |
| o199（多标签） | 30/30 PASS |
| o200（下载管理） | 24/33 PASS（两次一致） |

o200 的 9 项失败集中在下载进度显示/取消 UI 时序：sweep 检测到 120 秒无 `[DL]` 进展（WEDGE-DETECTED）、cancel 导航未命中（`[DL] cancel idx=` False ×2、cancelled idx=None）。下载本体正确：big.bin 3,145,728 B 与 plain.bin 1,024 B 落盘、哈希对、DL.DB 解析对、跨 boot 持久化对（boot2 读回 3 条 done 记录）、损坏 DB 识别对。

与 o211 无机制关联：o200 站页面无 `<link>`/`<img>`/`<script>`（预取批采到 0 个 URL、零干扰）；下载走 `net_dl_submit`／http（不走 h2）；o211 的改动只在 h2 TLS 读路径（`h2m_tls_recv` 的 net_poll）与 h2 会话/缓存接线。定为已知差距（下载泵/settle 时序，待后续步骤跟进），不阻塞 o211 收官。

## 8. 20 站小样本探路（o204 §6 要求）

h1 harness 副本（`tools/qemu_o173_sites_test_h1_o211sample.py`，仅改 BASE 与 SITES），4 站：t01 百度 **A**（730,302 B、208 boxes）、t04 B站 **B**（28,587 B）、t05 知乎 **A**（46,039 B、98 boxes）、t10 抖音 **B**（2,397 B）。四站全部加载成功，**A2/B2，halt-sentinels 空**，与 o210 样本逐字一致。证据 `~/workspace/.scratch-o61/o211-sites-sample-state/`。首跑被 02:08 换代杀在中途（2 页已加载）；恢复工具链后重跑完成。

## 9. 同族 halt

本步新增 0 例，仍为 23 例。run5 六 boot 全轮 halt 签名 0；门禁与 settle 各轮亦无 halt 行。o211 的 h2m 超时失败走诚实回落（legacy/重试），未引发 halt。

## 10. 已知边界（本步新立＋沿用）

- h2m 流上限 8、推送体上限 64 KiB（H2M_PUSH_CAP）、多流取回单流上限 256 KiB（CACHE_ENTRY_CAP，超限流 RST、由后续 fetch_binary 正常重试）；h2conn 空闲 TTL 6000 tick、noh2 否定缓存 4 条／60 s；HPACK 动态表 4096 B／64 条、头块上限 32 条、帧上限 16384 B（o210 沿用）。
- h2conn_fetch 直接写调用方缓冲、流上限即调用方 cap；体超 cap 时 RST 失败（o210 h2_get 是 512 KiB 静态缓冲后截断）；多流取回的超限体同样 RST、由后续 fetch_binary 正常重试。
- 预取扫描是原始文本扫描（与既有 prescan 同款），脚本体内的 `<img` 字面量可能误触发一次多余取回（失败即跳过）。
- 每 origin 仅一条 h2 连接（origin 切换即关闭重开，已知边界）；WS/媒体/下载泵不走 h2（泵不动）。
- o200 24/33（下载进度/取消 UI 时序，见 §7）；o208 两项产品差距未动（browser_dl_settle 缺 wm_redraw、install.c sha512 逐字节打印非原子）；gzip over h2 留 o211/o215 注记。
- h2c 下载与 h2c 书签不在范围（o210 沿用）。

## 11. 工程经过（换代三次，均已恢复）

- **换代 1**（o211 开工前，2026-11-15 约 04:12 UTC）：工具链全清。等 replay apt 归零后跑 `recover_o183.sh`，RECOVER/RUNTIME/DEV_RC 全 0；独立核验全过（which 六项、pkg-config 3.24.41/2.42.10/6.4.2/1.6.0、/tmp 探针 60 个、wlkeymap 64755 B、/tmp/gotest 在位、apt 源已还原、OVMF 在位）。
- **换代 2**（chain2 o157 重跑中，约 00:08 UTC，uptime 10 分钟）：chain2 与 QEMU 被杀。等 replay apt 归零（约 7.5 分钟）→ recover_o183.sh → 独立核验全过，续跑 chain2（o157 重跑 4/4、o197 60/60、o199 30/30、o200 24/33）。
- **换代 3**（20 站样本中，约 02:08 UTC，uptime 0 分钟）：样本测试被杀在中途（2 页已加载）。等 replay apt 归零 → recover_o183.sh → 独立核验全过，重跑样本完成 A2/B2。
- 签名槽随布局变更重推导：修复构建后三法验证一致（fresh map RVA 0x5cc090/0x5cc110；节表 .data VA 0x5cc000／RAW 0x5ca000 算术得文件偏移 0x5ca090/0x5ca110；marker 搜索同值各恰 1 次）；cabnd.h 与 o211 原值一致、无需改动。构建不可字节复现（同树连建仅差 PE 时间戳），终版以源码状态＋尺寸＋本轮实测哈希为准。
- 草稿卫生：各轮大盘镜像已清（run1–run5、门禁、install、样本各状态目录均只留 serial.log 与裁决文件）；QEMU 零残留（仅僵尸进程）。

## 12. 证据清单

- 主验收：`~/workspace/.scratch-o61/o211-run5-state/`（RESULT.txt 103/103＋6 boot serial.log＋requests-boot*.log＋harness.log＋server.log）；run1–run4 状态目录同级保留（run1 B1、run2 93/102、run3 B1、run4 85/100 的断点与定性证据）
- 测试站：`~/workspace/.scratch-o61/o211-site/server.py`（4 口）＋`smoke_h2c.py`（SMOKE PASS）；检查点：`~/workspace/.scratch-o61/o211/checkpoint.md`
- install：`~/workspace/.scratch-o61/o177-install-state/`（17/17）
- 门禁：`~/workspace/.scratch-o61/o211-gates-state/`（六套 56/56，六个 .pass）与 `~/workspace/.scratch-o61/o211-gate2-state/`（o157 4/4、o197 60/60、o199 30/30、o200 24/33×2）
- 20 站小样本：`~/workspace/.scratch-o61/o211-sites-sample-state/`（A2/B2）
- harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o211_test.py`；20 站样本副本：`tools/qemu_o173_sites_test_h1_o211sample.py`
- 恢复日志：`~/workspace/.scratch-o61/o211-recover.log`、`o211-recover2.log`、`o211-recover3.log`（三次换代恢复，RC 全 0）

## 13. 下一步

o212（TLS 会话恢复，见 o204 评估稿）：会话票据/ID 恢复、0-RTT 取舍；其后 o213 P-384＋OCSP＋HSTS、o214 fetch/XHR 现代化、o215 流式 body 与断点续传、o216 Cookie 与缓存现代化、o217 WebSocket 余项、o218 段收官回归。o200 的下载进度/取消时序差距随下载泵/settle 方向跟进。
