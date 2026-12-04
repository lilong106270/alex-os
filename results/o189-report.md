# o189 覆盖小项报告

**结论：收官。** 任务书 1–5 项全部落地：相对 URL 解析、HTTP 请求行上限抬高、满罐 Cookie 头截断修、畸形 URL 冻结定向复现（未复现，假说降级为未证实）、getResponseHeader＋URL/URLSearchParams；主线追加的销账清单逐项处置（sessionStorage／Expires／chunked／Origin 已修并验收，Vary／IDB Blob·多 store／WS 二进制 >0x7F 记为已知边界并写清理由）。主验收 34/34、硬门禁六套全绿、20 站静态抽测校正后 A8/B11/C0/未判 1；全轮零 halt 签名、零传输损坏。验收中还抓到并修掉一个真产品 bug：o182 异步引擎激活饿死（P18），run6 24/34 → run7 34/34。

- 终版构建：`8ee2100004f6d2fd8becafe00ca082595a8fb8c6e64e776585287fccce885872`（5,898,752 B；o188 终版 5,871,104 B，+27,648 B）
- 基线：o188 终版 `9b79572be8b86cc998432eb724ad97bb8390ff16ed7d4805b52073cd5550ac96`（5,871,104 B）
- 工作树：`~/workspace/longos-419/fix/longos419/`（改 `src/browser.c`、`src/jsdom.c`、`src/net.c`；harness `tools/qemu_o189_test.py`）
- 报告日期：2026-11-11（UTC）

---

## 1. 必做五项（逐项证据）

### 1.1 相对 URL 解析（P1/P2/P12）

- `resolve_url` 重写（browser.c）：绝对 ws:// / wss:// 直通；`?query` 保留 base 路径换查询；`#fragment` 返回去 fragment 的 base；相对路径合并后经 `remove_dot_segments`（RFC 3986 §5.2.4）归一化；`split_url` path cap 300→2048。
- 新增 `browser_resolve_ws`：相对 WS 按当前页面解析，再翻 scheme http→ws / https→wss；jsdom.c 的 ws ctor 改走它。
- P12 修 `new URL()` 丢 fragment：`js_url_ctor` 在 `browser_resolve` 后把输入的 `#fragment` 补回（`url_restore_fragment`；导航仍丢 fragment，`new URL()` 保留）。
- 证据（run7）：R1 `/echo`、R2 `echo`、R3 `../echo` 三形态相对 WS 全通；R4 相对 fetch（`sub/page.txt`、`../up.txt`、`/abs.txt?x=1`）全通；U1–U4 URL/URLSearchParams 全通。绝对 ws/wss/http(s) 行为不变（o182/o188 门禁全绿为证）。

### 1.2 HTTP 请求行 376 字节上限抬高（P3/P4）

- net.c 四处 `rn < 380` 互相咬合处全套重排：新增 `req_app*` 助手与 `NET_REQ_PATH_CAP 1024`、`NET_REQ_COOKIE_CAP 2048`；net_http_get req 512→2048、net_https_get 768→2048、net_http_req_cb req 2048→8192、anet_build_req 重写、三处调用点 req 2048→8192。URL 承载缓冲 512→2048（browser.c cur_url/cur×4、jsdom.c nav_req/abs_url/xhr_t url/ajob_t url、net.c anet_rec_t url/req_path）。
- 核实：`rn < 380` 残留 0 处、`char ck[512]` 残留 0 处。
- 证据（run7）：L1 850 字节路径往返通过；服务端 `LONG-REQ pathlen=850 reqlinelen=863`（863 = `GET ` 4 + 850 + ` HTTP/1.0` 9，逐字对上）。旧短 URL 回归不受影响（门禁六套全绿）。

### 1.3 满罐 Cookie 头 512B 截断修（P3）

- `net_cookie_header` 改为整条跳过装不下的 cookie（不再半条截断）；ws_build_hs 的 ck 512→2048。
- 证据（run7）：C1 满罐 128 条回发通过，服务端 `COOKIE-COUNT n=128` 与 jar 内一致；`[NET] cookie send n=00000080 cl=000004AA`（128 条、0x4AA=1194 B 完整发出）；满罐后 WS 握手 `WS-HS cookies=128`。

### 1.4 畸形 URL 冻结定向复现（未复现，假说降级）

- 方法：每轮 boot1 内三轮（M1–M3）键入 `http://htp:/10.0.2.2:18901/helo.txt`、等 15 秒、重载 o189b.html 验存活＋liveness beacon。
- 结果：run2、run3、run4、run6、run7 共 **5 轮 × 3 = 15 次试验全部存活**（qemu alive + s1b liveness beacon pass）。run1 的 M1–M3 harness 判失败，但事后串口显示每次均重载成功，属 harness 侧误判（当时 harness 用墙钟计时、mon 通道失联误报）。
- 定级：**o187 的「畸形 URL 致全局冻结」假说至今未复现，降级为未证实记账**；本步不硬修。o187 的两起静默冻结仍立档（见 §8）。

### 1.5 getResponseHeader＋URL/URLSearchParams（P5/P6/P7/P12/P15）

- 响应头捕获（net.c）：http_drain_t 加 `hdr_out[1024]`；全局 `g_http_headers[1024]`＋`net_http_last_headers()`；`net_async_take_done` 加 `headers_out` 出参。
- XHR（jsdom.c）：xhr_t 加 `resp_headers[1024]`；`xhr_find_header`（大小写不敏感）、`xhr_getResponseHeader`（缺失回 null）、`xhr_getAllResponseHeaders`（跳过状态行）；已注册进 xhr_proto_funcs。
- URL/URLSearchParams（jsdom.c＋browser.c）：WHATWG 子集——url_parse、percent 编解码、searchParams live 视图、getters（href/protocol/host/hostname/port/pathname/search/hash/origin/searchParams）＋toString；jsdom_begin_page 注册两类、全局安装 `URL`、`URLSearchParams`。href 只读。
- 证据（run7）：G1 同步 XHR（alpha=hello-189、beta=42、缺失=null、status=200）、G2 异步 XHR、U1–U4 全通。
- P15（run3 定案的产品 bug）：同步 drain 初始化从未给 `d.rec_mode` 赋值，`http_drain` 的 `if (!d->rec_mode)` 守卫读栈残留，非零即跳过 `g_http_status` 写入——头对、状态 0。单行修（net.c:2877 `d.rec_mode = false;`）。run4 起 G1 通过。

---

## 2. 追加销账清单（主线补充要求，逐项处置）

| 遗留 | 处置 | 证据／理由 |
|---|---|---|
| o181 sessionStorage 未实现 | **已修（P8）** | 克隆 localStorage 接线：同 origin 作用域、同 caps、同 JS 面；内存态、无落盘、无 load/save；magic cookie `SS_MAGIC` 惰性初始化；单 tab 单表，重启清空。证据：S1（基本操作＋跨导航标记＋localStorage 隔离值）、S1B（跨导航读回 pass）、S2（重启后为空 pass） |
| o183 Expires 不解析 | **已修（P9）** | HTTP-date 解析器（RFC 1123，civil 算法转纪元秒）＋Date/Expires 行扫描；无 Cache-Control max-age 时以 Expires−Date 回填 `rec_maxage`（u32 钳制）；无 Date 头时忽略 Expires。同步＋异步共用同一 drain。证据：E1（二次取回命中缓存，/exp-count=1）、`[CACHE] store+hit /exp-test` |
| o183 chunked 不存 | **已修（P10）** | chunk_feed 经 `cap_sink_cb` 包装 sink（解码字节先拷进 cap_buf、再转发原 sink）；同步 req_cb 与异步 pump 两处 cache_store 门控去掉 `!d.chunked`。证据：H1（二次取回命中缓存，/chunked-count=1）、`[CACHE] store+hit /chunked-test` |
| o184 Origin 不发 | **已修（P11）** | ws_build_hs 在 Host 后加 `Origin: <页面 origin>`（browser_cur_url 的 scheme://host[:port]，未加载页面时不发）。附带修 WS Cookie 双前缀既有 bug（曾发成 `Cookie: Cookie:…`）；握手 req 缓冲 2048→4096。证据：服务端 `WS-HS origin=http://10.0.2.2:18901`（run3/run4/run6/run7） |
| o183 Vary 忽略 | **已知边界** | 需缓存按 URL＋请求头变体分条、lookup 按变体匹配，属 cache_find/cache_store 重构。现缓存只按 URL 建键：把带 Vary 的响应存进 URL 单键，会错误地发给请求头取值不同的后续请求。做对需分条存储＋变体匹配，不是小补丁，留后续 |
| o185 IDB Blob/ArrayBuffer 值与多 store | **已知边界** | Blob/ArrayBuffer 真值需文件格式加类型标记的二进制记录编码＋格式版本迁移；多 store 需每 store 分表＋文件分段。两者都是 IDB 落盘格式级重设计，留后续。单 store JSON 值路径不受影响（o185 门禁 10/10＋8/8＋7/7 全绿） |
| o184 二进制 WS 消息限 0x01–0x7F | **已知边界** | 二进制消息以 JS 字符串交付，QuickJS UTF-8 归一化改写 >0x7F 字节。真修需 ArrayBuffer/TypedArray 值从 WS 消息路径贯通，与 IDB Blob 同依赖，留后续。文本帧／分片／ping-pong 不受影响（o184 门禁 16/16 全绿） |

---

## 3. 验收中新发现并修掉的产品 bug：异步引擎激活饿死（P18）

- **现象**：run6 24/34（构建 b7d9c25f…）。u3/u4/l1/w1c/g1 missing、r4/c1 fail_err、服务端 long-req/cookie-count/ws-cookies 全 False；o189done T13。
- **根因（串口 ANET 日志铁证）**：页面突发提交 u1–u4 四个 beacon 占满 4 槽（tag 0–3）；泵激活选「最低槽号 QUEUED」，提交复用「最低空闲槽」——新任务不断重占 0/1 号槽，u3/u4（2/3 号槽）永不被激活，导航时 cancel-all 以 fail=2 取消（`take tag=2/3 status=0 fail=2`）。饿死的 2 槽把队列堵死，后续取回/beacon 提交被拒（r4/c1 fail_err、l1/w1c/g1 beacon 丢失；T13 证明其中 2 项页内已 pass、beacon 被拒）。G1 同步 XHR 本身成功（`[NET] http 200 bytes=6`），beacon 同样被拒丢。net.c 注释明写「One active transfer + FIFO queue」，激活扫描却是最低槽号——**与设计不符的真 bug**，只在宿主够快、页面提交快过泵时暴露（run3/run4 宿主慢、泵跟得上，故未现）。
- **修复（P18，net.c）**：提交序 qseq（单调计数器，anet_ensure 显式归零；net_async_submit 与 net_async_submit_mp 两入口各盖戳）＋泵激活改取最小 qseq 的 QUEUED 记录（真 FIFO）。take_done 不动（只回已完成项，jsdom_pump 每拍全取，无饿死）。
- **验证**：run7 34/34；ANET take 前四为 tag 0,1,2,3 顺序投递（run6 是 u3/u4 永不被取）。NET_ASYNC_MAX=4 的并发上限不变（第 5 个并发 fetch 仍立即 reject "fetch: too many requests"，o182 设计行为；测试页 bc() 已加重试）。

---

## 4. 主验收轮次

harness `tools/qemu_o189_test.py`＋测试站 `~/workspace/.scratch-o61/o189-site/`（:18901）。16 项检查：U1–U4（URL/URLSearchParams）、S1（sessionStorage）、R1–R3（相对 WS）、R4（相对 fetch）、L1（850B 长 URL）、C1（满罐 128 条）、W1C（满罐后 WS）、G1（同步 XHR 响应头）、G2（异步 XHR 响应头）、E1（Expires 缓存）、H1（chunked 缓存）；另 o189done、服务端五项、S1B、M1–M3、S2、两 boot 零 halt；共 34 项。

| 轮次 | 构建 | 时间（UTC） | 结果 | 关键事实 |
|---|---|---|---|---|
| run1 | bc53fe37…（5,898,240 B） | 11-11 11:25–11:46 | 29/37 | u1 fragment 缺失（P12 修）；w1c/e1/h1 未定案；M 轮/S2 存疑；随后 VM 换代，RESULT.txt 未落盘 |
| run2 | 30ea1477…（5,898,752 B） | 11-11 12:00–12:28 | 16/34 | P12 生效（u1–u4 过）；s1 beacon 丢（队列满，第 5 个并发 fetch 被拒）；JS 栈溢出（同步 next() 链，P14 修）；B1 [STK] 0x1dc80 |
| run3 | 30ea1477… | 11-11 12:34–13:03 | 32/34 | P14 生效；仅 g1（status=0，P15 修）与 o189done（P16 修）失败；B1 [STK] 0x1a2f0 |
| run4 | b7d9c25f…（5,898,752 B） | 11-11 13:10–13:29 | 33/34 | g1 与 o189done 均通过；唯 h1 判 missing——事后证实为 harness 读时序假阴性（h1 beacon 在 o189done 后 1.7 秒才到，P17 修） |
| run5 | b7d9c25f… | 11-11 13:52–14:07 | **被换代杀在 M3，无 verdict** | 874 秒后 SIGTERM；harness.log 停在 M3，无 RESULT.txt。同一会话曾先回传一份 34/34 输出，与盘上状态矛盾，**以盘为准，不采信** |
| run6 | b7d9c25f… | 11-11 13:52–14:09 | 24/34 | 异步引擎激活饿死（§3，P18 修）；B1 [STK] 0x1a2f0 |
| run7 | 8ee21000…（5,898,752 B） | 11-11 14:15–14:35 | **34/34 PASS** | P18 生效；RESULT.txt 落盘并重读核验 |

run7 明细（RESULT.txt 在盘）：u1–u4、s1、r1–r4、l1、c1、w1c、g1、g2、e1、h1 全 pass；o189done T16；服务端五项全 True（LONG-REQ pathlen=850 reqlinelen=863、COOKIE-COUNT n=128、WS-HS origin=http://10.0.2.2:18901、WS-HS cookies=128、WS-CLOSE /echo code=1000）；S1B、M1–M3、S2 全过；两 boot 零 halt。B1 [STK] 0x1a2f0、B2 0x5d48。

### 4.1 harness 与测试页修（P13/P14/P16/P17）

- **P13**（harness 加固）：time.monotonic() 计时；Tee stdout→`<state>/harness.log`；server stdout+stderr→`<state>/server.log`；每 boot 后快照 requests-\<boot\>.log；Mon.cmd 失败计数（cmd_fail）；nav() 一次重试＋打印 mon_fail；RESULT.txt fsync＋size＋重读核验。
- **P14**（测试页修，无产品改动）：(a) bc() 失败重试（最多 6 次、间隔 700ms）；(b) next() 改走 setTimeout(0)，每步在新栈上跑（修 run2 的 JS 栈溢出与 beacon 丢失）。
- **P16**（测试页修）：finish() 改同步 XHR 发 o189done beacon（绕过异步队列、阻塞至 GET 送达；状态值无关），导航延时 2000ms 不变。
- **P17**（harness 读时序修）：o189done 等到后 sleep 8 秒再读各检查 beacon（run4 的 h1 beacon 在 o189done 后 1.7 秒才到——finish() 的同步 XHR 占住 beat 线程，拖慢异步泵投递刚提交的 h1 beacon 数拍）。

---

## 5. 回归门禁六套

`~/workspace/.scratch-o61/run-chain.sh`，状态目录 `~/workspace/.scratch-o61/o189-gates-state/`，`CHAIN_EXTRA_TOOLS="go rustc"`，顺序 o153→o157→o181→o182→o163→o164（沿用 o188 链）。新构建故六套全重跑（.pass 仅供链内断点续跑）。

| 门禁 | 结果 | 用时 |
|---|---|---|
| o153 | 3/3 PASS | 约 4.6 分钟 |
| o157 | 4/4 PASS | 约 4.6 分钟 |
| o181 persist-basic | 11/11 PASS | 约 8 分钟 |
| o182 | 17/17 PASS | 约 13.4 分钟 |
| o163 | 9/9 PASS | 约 4.7 分钟 |
| o164 | 12/12 PASS | 约 5.2 分钟 |

CHAIN_EXIT=0，`.pass` 6/6 在盘；门禁日志 halt 扫描 0。install 未跑（播种路径未动，见任务书）。

---

## 6. 20 站静态抽测（本地镜像口径）

`tools/qemu_o173_sites_test.py`，:18093，日志 `~/workspace/.scratch-o61/o189-sites-run.log`，串口 `~/workspace/.scratch-o61/o173-sites-state/serial.log`（328,936 B），约 44.5 分钟，SITES_RC=0。

### 6.1 原始与校正

harness 原始 **A8/B11/C1**，SITES-DONE halt-sentinels []。逐站原始：t01 baidu.com 730,302 B layout=(107210, 208) A；t02 taobao.com 93,007 B A；t03 jd.com 548 B B；t04 bilibili.com 28,587 B B；t05 zhihu.com 46,039 B A；t06 weibo.com 9,486 B B；t07 qq.com 126,610 B A；t08 alipay.com 6,770 B B；t09 12306.cn 1,480 B B；t10 douyin.com 2,397 B B；t11 google.com 222,096 B fdeg=8 B；t12 mail.google.com 1,150,000 B A；t13 github.com 107 B B；t14 youtube.com 966,039 B A；t15 wikipedia.org 122,421 B A；t16 stackoverflow.com 5,624 B B；t17 goofish.com 11,255 B B；t18 aliyun.com 156,172 B layout=(87630, 305) A；t19 sanmina.com bytes=0 layout=None C；t20 oracle.com bytes=541,175 layout=(343000, 799) B。

串口校正后 **A8/B11/C0/未判1**（与 o183 校正后计数相同）：

| 站 | 原始 | 校正 | 依据（串口原文） |
|---|---|---|---|
| t19 sanmina.com | C | **B** | 第 4344 行 `[BROWSE] open …/t19/`、CSS s1／s2／s3 均取回、第 4600 行 `[BROWSE] loaded bytes=000841F7`（0x841F7 = 541,175 B）== t19/index.html；第 4386 行 `[LAYOUT] ms=00053BD8 boxes=0000031F`（343,000 ms、799 盒）＋第 4387 行 grid degraded=6（grid=5、grid-part=2）→ B。C 系 harness 归属错位：布局 343,000 ms 超 150 秒预算 ×2 轮，加载行在段关闭后才到（与 o183 同形） |
| t20 oracle.com | B | **未判** | 全串口 0 次 t20 open；其 SITE 数字（541,175 B／(343000, 799)／gdeg=6）实为 t19 的迟到完成行误归属。t20 从未真正导航 |

校正后 A＝t01、t02、t05、t07、t12、t14、t15、t18（8）；B＝t03、t04、t06、t08、t09、t10、t11、t13、t16、t17、t19（11）；C＝0；未判＝t20（1）。

### 6.2 本轮缓存账（串口原文逐项对上）

`[CACHE] stats` 终态：`hits=00000001 miss=00000019 store=0000000F evict=00000000 bytes=000CB457`（hits=1、miss=25、store=15、evict=0、bytes=832,599）。

- **store 15 条**（t02–t11、t13、t15–t18），len 与各站 bytes 逐字同；bytes=832,599 与 15 条 len 之和逐字同；与 o183 的 15 条存储集与字节总数完全相同。
- **未存 4 站皆超 256 KiB 单条上限**：t01 730,302、t12 1,150,000、t14 966,039、t19 541,175。
- **miss 25 条**：19 次页面取回＋6 次打字丢字误导航重试（`http://t01/`、`http://.2:18093/t02/` 各含 fetch 重试，每次重试都是一次缓存查表；t01／t02 各一次误导航，o183 同款）。
- **hit 1**：仅见于 stats 计数器，串口里无存活的 `[CACHE] hit` 打印行（串口行被吞的已知 artifact）；最可能来源是 t05 的第二次 open（0xB3D7 加载行出现两次，第二次由缓存服务）。计数器与重复加载行一致，不影响 store/miss 账。
- **evict 0**（15 < 32 槽）。

### 6.3 传输完整性

- `http 000` 0 次。
- 19/19 已载页面字节与镜像 `index.html` 逐字同（bytes-differ 0；唯二不符是 t19／t20 的 harness 归属互换，见 §6.1）。
- `[FAULT]` 0、`[NETRX]` 0、halt 签名 0。
- `[STK]` tid1 峰值 0x1B300（111,616 B；与 o183 轮 0x1B170 同量级，t12 1.5 MB 页布局路径，非本步引入）。
- 本轮传输零 Type I 损坏（与 o179／o183 20 站轮同口径：http 000 0、bytes-differ 0）。Type I 本身仍未正式定案关闭（见 §8）。

---

## 7. 栈水位与 halt 扫描

- 主验收 run7：boot1 `[STK]` tid1 max 0x1a2f0（107,760 B）、boot2 0x5d48；全程无 JS 栈溢出异常、页面跑完。**口径**：0x1a2f0 是线程 C 栈高水位（上限 192 KiB），含 JS_Eval 入口以下的浏览器 C 帧（WS 泵＋128 条 Cookie 头组装＋同步 XHR 深调用链）；QuickJS 的 96 KiB 是从 JS_Eval 入口起算的解释器用量，未触发。run2 的溢出是同步 next() 链的 JS 递归（已由 P14 消除），与此不同。不要把 [STK] 数值直接等同于 JS 栈用量。
- **全轮零 halt 签名**：主验收 run1–run7、门禁六套、20 站，park-offstack／bad-faddr／cross-idle／cur-mismatch／cpu_index-miss／halting 全 0。o189 各轮迄今零 halt 签名。
- 20 站 `[STK]` tid1 峰值 0x1B300（见 §6.3）。

---

## 8. 遗留与记账

- **畸形 URL 冻结假说降级为未证实**（§1.4）：o187 的两起静默冻结（run3 下载中途、run5 畸形 URL 后）仍立档；本步 15 次畸形 URL 试验全部存活，未复现。
- **Type I 接收路径竞态**（o178hunt 口径 B 未定案）：o179 已落 option B 锁＋头校验方向加固，o179／o183／o189 三轮 20 站均零损坏（http 000 0、bytes-differ 0），但 Type I 本身未正式定案关闭；后续项仍含 RX 验 TCP 校验和、流校验和仪表。
- **已知边界（本步定案，§2）**：Vary 忽略（缓存分条重构）；IDB Blob/ArrayBuffer 值与多 store（落盘格式级重设计）；WS 二进制消息限 0x01–0x7F（需 ArrayBuffer/TypedArray 值贯通，与 IDB Blob 同依赖）。
- **不做项（任务书原定，留后续）**：AbortController、Origin 头（HTTP 请求的 Origin 头，本步只做了 WS Origin）、POST 响应下载、HTTPS 下载、TLS 1.2 P-256 组单独覆盖、4 路并行握手疑似串行化（o188 §8 未定案项）。另：单条 >256 KiB 不存、fetch_binary／HTTPS 不走缓存（o183 遗留，缓存上限口径未变）；上传速率约 2.8 KB/s（o186 遗留，未复测）。
- **harness 债**（不阻塞，记档）：20 站 harness nav() 150 秒预算被超大页布局撑爆误报（t19 本轮实证，o183 同款）；20 站 harness 字节归属错位（t19／t20 本轮实证，判读以串口 `[BROWSE]` 原文为准）；PS/2 打字丢字致误导航（t01／t02 各一次，fetch 重试后由 harness 二次尝试纠正）。
- **环境插曲**：o189 期间三次 VM 换代（run1 后、run5 中段、20 站首轮中段）；均按既定模板恢复（recover.sh：清华源整行换源＋apt 补装＋还原源；dev 库 pkg-config 全过；libzstd1 先降 `1.5.5+dfsg2-2build1.1` 再装 dev 库；rebuild-probes PROBES-OK，`/tmp/p*bin` 全套），凭检查点断点续跑，无裁决损失。run5 的 34/34 通知与盘上状态矛盾，已按盘否决、不计分。
- **宿主墙钟不可靠**：server.log 时间戳只可信顺序、不可信间隔；harness 的超时一律用 monotonic（P13 已做）。
- **NET_ASYNC_MAX=4 时第 5 个并发 fetch 被拒是 o182 设计行为**（promise reject "fetch: too many requests"），测试页 beacon 已加重试；P18 只修激活顺序，不改上限。

---

## 9. 构建与文件清单

- 终版构建：`8ee2100004f6d2fd8becafe00ca082595a8fb8c6e64e776585287fccce885872`（5,898,752 B；`build/BOOTX64.EFI`）
- 补丁：P1–P11（产品，browser.c/jsdom.c/net.c）、P12（fragment 修）、P13（harness 加固）、P14（测试页异步链）、P15（rec_mode 产品修）、P16（finish 同步 beacon）、P17（harness 读时序）、P18（ANET FIFO 激活产品修）。补丁脚本 `~/workspace/.scratch-o61/o189/patch_*.py`（P1–P18）。
- 报告：`~/workspace/longos-419/results/o189-report.md`（本文件）
- 工作笔记：`~/workspace/.scratch-o61/o189/checkpoint.md`
- 主验收：harness `tools/qemu_o189_test.py`；测试站 `~/workspace/.scratch-o61/o189-site/server.py`（:18901）；状态目录 `~/workspace/.scratch-o61/o189-run7-state/`（RESULT.txt、harness.log、requests-boot1/boot2.log、boot1/boot2 serial.log；大盘已清）
- 门禁：状态目录 `~/workspace/.scratch-o61/o189-gates-state/`（chain.log、6 个 `.pass`、6 套日志）
- 20 站：日志 `~/workspace/.scratch-o61/o189-sites-run.log`；串口 `~/workspace/.scratch-o61/o173-sites-state/serial.log`（328,936 B；大盘已清）
- install 未跑（播种路径未动，见任务书）。
