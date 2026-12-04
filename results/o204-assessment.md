# o204 网络现代化评估：HTTP/2、连接复用、TLS 纵深、fetch/XHR 现代化

- 日期：2026-11-14
- 定位：**评估稿**（只读侦察，未改产品代码，未跑 QEMU）
- 基线构建：`6c710b6d54503f6352edd396b1f53db4327a6492a35e9cf173501a0559d88c9b`（5,997,056 B，o203 收官构建；开工已核对树内 `build/BOOTX64.EFI` sha256 一致）
- 前置定案：results/o203-report.md（2026-11-14）——外壳段（o196–o203）收官，六步复核 219/219、门禁 56/56、20 站 A7/B12/C1、install 17/17；results/o180-assessment.md:547 已把 HTTP/2、HTTP/3 划归“P11 网络现代化段”，本段只做 HTTP/1.x 的异步化与缓存——本评估即兑现该划分。

## §0 结论（先说）

网络现代化可做，分十三步实现（o205–o217）＋一段收官回归（o218），**除 HTTP/3/QUIC 外全部可在本地验收**，无 NAS 依赖。现状是一句话：**浏览器说的是 HTTP/1.0、每请求一根新 TCP、整栈单线串行、窗口写死 8 KiB、没有复用、没有压缩、没有 IPv6、TLS 没有 ALPN**——传输层停在 1996 年的 HTTP/1.0，密码学却已是 2018 年的 TLS 1.3，两头拼合、中间是空的。

- 最深的一处结构债：**`net_busy` 单线串行化**（`src/net.h` 注释原话“only one exchange is in flight at a time”）——同步 HTTP、异步引擎、WS 泵、媒体泵、下载泵五路泵全靠 `net_busy` 原子 try-take 轮流上同一条“线”，任何时候只有一个传输在推进。HTTP/2 多路复用、连接池、并发下载提速，都要先动这条线；不动它，o207 之后的上层全是假复用。
- 最便宜的三块：①WS 泵两处 consume 补发 ACK（o193 已记账，媒体泵同款修法现成，net.c:5057/5152）；②DNS 缓存（`dns_resolve_locked` 本身已是完整 A 记录解析器，只缺一张表）；③gzip/deflate 解码（已有 chunked 增量解码器 `chunk_feed` 的同款骨架，解码器是新写但接线点现成）。
- 最难的两块：①HTTP/2（HPACK＋帧层＋流状态机＋ALPN 协商，四件全是新写，且要骑在 TLS 1.3 会话上，与 o188 的每会话 TLS 状态机 `tls_sess_t` 缝合）；②P-384 锚定（要新写 P-384 曲线算术，`x509.c` 目前只认 prime256v1，见 §1.4）。
- 诚实边界：宿主沙箱封 UDP（本机任何 UDP sendto 都 EPERM，QEMU slirp 的 UDP NAT 随之回 ICMP net-unreachable）——**HTTP/3/QUIC 在本环境验不了**，直接列入 §5 不做，不先写代码再发现没法验；TCG 下速率数字无意义，验收只看功能与字节正确性。

## §1 现状逐项表

### 1.1 传输层 TCP：能通，但无任何现代 TCP 机制

- 模型：8 个槽（`src/net.c:693` `TCP_SLOTS 8`，slot 0 为浏览器/TLS/IMAP 的 legacy 单例，slots 1..7 归异步/WS/媒体/下载泵与 LX 套接字）；每槽 `rxbuf[16384]` 线性缓冲（非环形，`net_tcp_read` net.c:917-947 读空才复位、满时 memmove 压缩）。
- **无 TCP 选项**：`tcp_send`（net.c:730）段头固定 20 字节（`seg[12] = 5 << 4`），SYN 不带 MSS、不带窗口缩放、不带 SACK——对端只能按默认 MSS 536 回包，协商不到任何能力。
- **窗口写死 8 KiB**：`put16(seg + 14, 8192)`（net.c:746），且与接收缓冲占用无关——rxbuf 满时照样报 8192，对端继续发、超量段被丢、靠对端重传。`tcp_input_body`（net.c:815）收到每段立即回 ACK（无延迟 ACK），失序段只重发 ACK、不缓存（`else tcp_send(TF_ACK, 0, 0); /* out of order: re-ACK, drop */`，net.c:854）。
- **无拥塞控制、无 RTO、无快速重传**：全树 `cwnd`/`congestion`/`RTO`/`SACK`/`wscale` **0 命中**。可靠性只剩“固定等待＋重发一次”：SYN 3 次 ×250 tick（net.c:880-890）；数据段 ≤1400 B 一块、等 ACK 200 tick、超时重发一次、再超时即失败（`net_tcp_send` net.c:892-916；HTTP 请求行同款，net.c:1833/2785/3451/3535）。`net_tcp_read` 读不到数据只按调用方给的 timeout 返回 0，不做重传计时。
- **ISN 可预测**：`iss = 0x2B7E1516u ^ (sched_ticks_count() * 2654435761u)`（net.c:884），同一 tick 起始的连接 ISN 相同——不是随机数，是常量异或 tick；本地测试站无所谓，公网是可预测序列号（记账，不在本段修，见 §4 取舍 5）。
- 缺口清单：SYN 带 MSS＋窗口缩放选项、通告窗口按 rxbuf 空闲动态算、RTO 自适应估计（SRTT/RTTVAR）、快速重传（3 个重复 ACK）、SACK 接收、延迟 ACK、consume 后窗口更新 ACK（见 §1.10 的 WS 两处）。

### 1.2 连接模型：`net_busy` 单线串行，没有连接池、没有复用

- `src/net.h` 头注释定性：“a single-connection TCP client … guarded by a single-operation lock so only one exchange is in flight at a time”。每条 HTTP 流（`net_http_get` net.c:1792、`net_http_req_cb` net.c:2808、`net_https_get` net.c:1952、异步引擎 `net_async_pump` net.c:3403、WS 泵 net.c:4302、媒体泵 net.c:5004、下载泵 net.c:约 5250 起）开头都抢 `net_busy`，抢不到就跳过本拍或失败返回。
- **每次请求一根新 TCP**：`net_http_get` 与 `net_http_req_cb` 每次 `kmemset(&tc, 0, ...)` 后重新 SYN（net.c:1811/2867），响应收完即 FIN，没有任何“同一 host:port 复用连接”的代码。`net_tcp_connect`（O32）同款单次会话。
- **“keep-alive”只剩一个字符串**：全树 `keep-alive`/`Keep-Alive` 各 1 命中，且都在 MJPEG 媒体泵的请求头里（net.c:5111 `Connection: keep-alive`）——那是一条长流式响应，根本不复用；同步/异步 HTTP 请求头里**没有 Connection 头**（HTTPS 反而显式发 `Connection: close`，net.c:1990）。
- **无管线化**：请求是严格的一问一答；`net_http_req_cb` 的 drain 循环（net.c:2971）120 s 总帽＋6 s 停滞断开，响应未收完不能发下一请求。
- 并发上限是槽位数的算术和：异步 1 活动＋3 排队（`NET_ASYNC_MAX 4`，net.h:160；o189 后为真 FIFO）、WS 4（`WS_MAX 4`）、媒体 2（`MED_MAX 2`，net.c:4534）、下载 4（`DLP_MAX 4`，net.c:2203）、TLS 会话 4（`TLS_SESS_MAX 4`）——但同一时刻只有一个泵持有 `net_busy` 在推进，其余全在等拍。
- 缺口清单：per-origin 连接池（复用已建立的 TCP＋TLS 会话）、keep-alive 语义（读 `Connection: close` 才关、否则留池）、请求排队到池连接而非全局 `net_busy`、池满/半关闭/对端 FIN 后的驱逐。

### 1.3 HTTP/1.0 请求面：请求行是 1.0，响应解析是手写扫描器

- 请求版本：**全部是 `HTTP/1.0`**——`net_http_get`（net.c:1824）、`net_http_req_cb`（net.c:2895）、`net_https_get`（net.c:1985）、异步 `anet_build_req`（net.c:3178）。唯一例外是 WS 握手发 `HTTP/1.1`（`ws_build_hs` net.c:3918）。
- 每请求固定头：`Host:`、`Cookie:`（见 §1.7）、`User-Agent: AlexOS/6.9`、`Accept: text/html,application/xhtml+xml,*/*`、`Accept-Language: zh-CN,zh;q=0.9,en;q=0.7`；POST 另加 `Content-Type: application/x-www-form-urlencoded`＋`Content-Length:`，或 multipart（o186）。XHR 的 `setRequestHeader` 经 `extra_headers` 原样拼入（net.c:2901）。
- **从不发的头**：`Accept-Encoding`（全树 `gzip`/`deflate`/`br,` **0 命中**——不声明压缩，服务器只能回明文）、`Referer`（0 命中）、HTTP 请求的 `Origin`（只在 WS 握手发，net.c:3934-3947）、`Connection`（见 §1.2）。
- 响应解析：`http_drain`（net.c:2425）手写行锚定扫描——Location、charset、ETag、Last-Modified、Cache-Control、Date/Expires、Set-Cookie、Content-Disposition、Transfer-Encoding: chunked（增量解码 `chunk_feed`）、Content-Length；原始响应头截取前 1023 B 供 XHR `getResponseHeader`（o189）。**不解析的头**：`Content-Encoding`、`Vary`、`Strict-Transport-Security`、`Access-Control-*`、`WWW-Authenticate`、`Retry-After`、`Allow`。
- 重定向：页面导航 `fetch_url` 最多 7 跳、每跳最多 3 次重试（browser.c:380-410）；fetch/XHR 最多 5 跳（jsdom.c:2120/2767）；重定向后方法一律改 GET（jsdom.c:2779 `ls_copy(x->method, "GET", 16)`）——307/308 应保留方法，此处与规范不符（记账，见 §4 取舍 6）。
- 请求行上限 1024 B（`NET_REQ_PATH_CAP`，net.c:1776；o189 抬过）、Cookie 头上限 2048 B（`NET_REQ_COOKIE_CAP`，net.c:1777）、请求缓冲 8192 B（`req[8192]`，net.c:2889）。URL 绝对形式、相对解析、ws/wss 相对解析已做（o189）。
- 缺口清单：HTTP/1.1（持久连接＋chunked 请求体＋100-continue）、`Accept-Encoding`＋解码、307/308 方法保留、响应头 `Content-Encoding`/`Vary`/`HSTS` 的解析与执行、请求头 `Referer`/`Origin`（fetch 侧）。

### 1.4 HTTPS / TLS：1.3 已做，但协商面停在 2016 年

- 套件：1.2 为 0xC02F/0xC02B（ECDHE＋AES-128-GCM）＋0x003C（RSA-AES128-CBC-SHA256 回退）；1.3 为 0x1301/0x1302（`tls12_send_ch` net.c:715-796，ClientHello 静态 512 B 缓冲）。
- ClientHello 扩展（tls.c:715-796，全是手写字节）：server_name（SNI）、signature_algorithms（13：sha256/sha512/sha1＋rsa、ecdsa P-256 sha256/sha384）、supported_groups（10：**只有 x25519 与 secp256r1**）、ec_point_formats（11）、renegotiation_info（FF01）、supported_versions（43：1.3＋1.2）、key_share（51：x25519＋secp256r1 各一份）。
- **没有 ALPN（16）**：全树 `ALPN`/`alpn` **0 命中**——服务器无法得知客户端会 HTTP/2，**HTTP/2 的协商入口今天不存在**，o210 必须先补 ALPN。同样没有：session_ticket/PSK 扩展、status_request（OCSP，5）、signed_certificate_timestamp（SCT，18）、early_data 指示；会话 ID 字段固定为空（tls.c:724 `session id: empty`）。
- **无会话恢复、无 0-RTT**：tls13.c:13 原文注释“no PSK/0-RTT/resumption/client certs/HRR”；`NewSessionTicket` 收到即忽略（tls13.c:443 `[TLS] 1.3 NewSessionTicket ignored (no resumption)`）。每次 wss/HTTPS 都是完整握手（wss 单路约 5–10 s，o188 已知边界；o188 还记 4 路并行握手疑似串行化未定案）。
- **P-384 锚不上**：`x509.c:308-309` 只认 prime256v1 曲线 OID，其余曲线直接拒绝；o166 定案 36 张 P-384 根“可解析不可锚”。另：ECDSA 验证只做到 P-256（`ec_p256_point_on_curve`，x509.c:321）；SHA-384 签名算法本身已支持（RSA/ECDSA SHA-384，x509.c:247-262）。
- **RSA 上限已不是 2560 位**：`rsa_pub_init`（rsa.c:6-14）拒 `n_len > BN_LIMBS * 4`；`BN_LIMBS` 现为 128（bignum.h:11，注释“O166 — RSA-4096 roots”），即上限 **4096 位**——o166 时代的“RSA-3072 进不了 2560 位上限”已是旧世代口径，**现行代码下 RSA-3072 可进**，评估以现行代码为准，不沿用旧注记。
- **KeyUpdate 已实现、未实测触发**：tls13.c:418-458（收到 KeyUpdate 滚读 epoch、update_requested 时回发 KeyUpdate 滚写 epoch）；o164 记账“修复未经实测触发”仍有效。
- HTTPS 取回路径是单行道：`net_https_get`（net.c:1952）静态 `rb[524288]`（512 KiB）、**不带 Cookie、不走缓存、不支持下载、不做 Content-Length 校验**；`fetch_binary`/HTTPS 不走缓存（o183 已知边界）；TLS 记录上限 18432 B（`TLS_REC_MAX`，tls_sess.h:44；o188 由 8192 扩过）。
- 缺口清单：ALPN（`h2`＋`http/1.1`）、会话票据＋PSK 恢复、0-RTT（仅 GET 幂等）、P-384 曲线算术＋锚定、OCSP 装订验证、SCT/CT 执行、证书透明度策略、HSTS 存储与强制升级。

### 1.5 DNS：A 记录解析器，无缓存、无预解析、无 IPv6

- 解析器：`dns_resolve_locked`（net.c:627）手写 DNS 查询——固定事务 ID 0xD001、只问 A 记录（type 1）、2 次尝试 ×300 tick、响应 1024 B 静态缓冲；同包内 CNAME 后跟 A 时能顺到（逐条跳过 rdlen），跨包 CNAME 链不追。
- **无缓存**：全树 `dns_cache` **0 命中**——每次导航、每次 fetch、每次 WS/媒体/下载泵都重新问 DNS；同一 host 在 20 站轮里被反复解析。无 TTL 解析（不读 answer 的 TTL 字段）、无负缓存、无预解析（`prefetch` 0 命中）、无 DNS-over-TLS/HTTPS。
- 服务器：默认 10.0.2.3（QEMU user-net DNS，net.c:172），`/NET.CFG` 可改；解析失败即整单失败（`net_busy` 释放后 return -1）。
- 缺口清单：DNS 缓存表（host→IP＋TTL，到期失效）、负缓存、预解析（`<link rel=dns-prefetch>` 与导航前解析）、CNAME 链追踪、AAAA（依赖 IPv6，见 §1.12）。

### 1.6 HTTP 缓存：内存缓存可用，但键与覆盖面都窄

- 现状（o183＋o189）：32 条／4 MiB／单条 256 KiB（net.c:1375-1378 `CACHE_N 32`、`CACHE_BYTES_MAX 4 MiB`、`CACHE_ENTRY_CAP 256 KiB`）、LRU 驱逐、max-age／ETag 304 回填／Expires（Date 差值换算，无墙钟）／chunked 可存；304 时刷新 stored entry 的 max-age/ETag/Last-Modified。
- **键只有 URL 字符串**：`cache_find`（net.c:1424）按 URL 全等匹配——**`Vary` 被忽略**（全树 1 命中，仅为 o189 的已知边界注记），同一 URL 不同 `Accept-Encoding`/`Accept-Language` 的响应会互相污染；o189/o190 已定为已知边界。
- **不存的**：重定向响应、带 `Set-Cookie` 的响应、`no-store`、单条 >256 KiB、HTTPS（`net_https_get` 不走缓存）、`fetch_binary`（字体/图片/脚本走 `net_http_get_cb_nc` 绕过）、POST。
- **不落盘**：`/CACHE/` 未做（o183 已知边界）；重启即空。缓存统计 `[CACHE] hits/miss/store/evict/bytes` 常驻串口。
- 缺口清单：Vary 键化（URL＋请求头子集）、HTTPS 缓存（须先过 TLS 侧的信任口径）、重定向缓存、落盘缓存 `/CACHE/`（webdata 口径，magic＋版本＋SHA-256）、缓存容量策略（按类型分档）。

### 1.7 Cookie：存取可用，属性基本不执行

- 现状（o181＋o189）：128 条（`MAXCOOKIE 128`）、落盘 `/WEBDATA/COOKIE.JAR`（`CKJ1`，损坏回退空态）、Path 前缀匹配（`net_cookie_header` net.c:1266）、满罐时整条跳过不截断（o189 修）、WS 握手带 Cookie（o189）。
- **属性只存不执行**：`http_scan_set_cookie`（net.c:1311）把 Domain/Expires/Max-Age 原样存进记录，o181 注释原话“stored, never enforced”——**过期 cookie 永不失效**（`net_cookie_header` 里无任何过期判断）；Domain 后缀匹配不做（发送时 `ck_streq(c->host, host)` 精确相等，子域拿不到父域 cookie）。
- **三项全无**：`Secure`、`HttpOnly`、`SameSite` 全树 **0 命中**——Secure cookie 会经明文 http 发出（`net_https_get` 根本不带 Cookie，见 §1.4，http 路径则照发）；HttpOnly 无 JS 隔离可言（`document.cookie` 本来就不存在，见 §1.8）；SameSite 无跨站概念（没有站点概念，只有 host 字符串比对）。
- 无分区、无 `__Secure-`/`__Host-` 前缀校验、无 Cookie 逐出策略之外的优先级。
- 缺口清单：Expires/Max-Age 强制过期（按 tick 换算，无墙钟）、Domain 后缀匹配（`.example.com` 含子域）、Secure（仅 https 发送）、SameSite=Lax/Strict（需“站点”定义：scheme＋可注册域）、HttpOnly（为 `document.cookie` 若将来落地时预留）。

### 1.8 fetch / XHR：异步化已做，API 面停在 2015 年

- 传输底座（o182＋o189）：真异步（beat 线程状态机＋`jsdom_pump` 结算）、1 活动＋FIFO 待办（`NET_ASYNC_MAX 4`，o189 P18 修为真 FIFO）、重定向 ≤5 跳、`abort()`（异步路径）、`setRequestHeader` 真发送、`getResponseHeader`/`getAllResponseHeaders`（o189，原始头截取 1023 B）。
- **fetch 选项只读 `{method, body}`**：`js_fetch`（jsdom.c:2133）不读 `headers`、`mode`、`credentials`、`signal`、`redirect`、`keepalive`、`referrer`——自定义头只能走 XHR；跨站请求无任何 CORS 预检（全树 `CORS`/`Access-Control` **0 命中**，任意 origin 的 fetch 都直发）；凭据无模式区分（Cookie 总是带，见 §1.7）。
- **body 上限 2048 B**：字符串/Blob 体进 `body_buf[2048]`（jsdom.c:2147-2168），超限 reject（“Blob body too large”）；FormData 走 multipart 流式（o186，总量 64 MiB）。响应体上限 512 KiB（`FETCH_CAP`/`XHR_CAP`，jsdom.c:2111/2634）——`fetch_sink` 超限返回 false，drain 判 bad，整单失败；**无流式 body**（`ReadableStream` 0 命中，响应必须整包攒满才结算）。
- **Response 只有 `status`/`ok` 属性＋`text()`/`json()`**（jsdom.c:3842-3847、resp_proto_funcs jsdom.c:2108-2110）：无 `arrayBuffer()`、`blob()`、`formData()`、`headers`、`url`、`redirected`、`type`。
- **XHR 无 `responseType`、无 `timeout`、无 `withCredentials`**（三者全树 0 命中）；`response` 只有 `responseText`（字符串）；`send()` 的同步路径仍在（`async=false` 时走同步 `net_http_xhr_cb`，jsdom.c:2763）；`abort()` 只清异步 tag。
- 缺口清单：fetch `headers` 选项、CORS 预检（OPTIONS＋`Access-Control-*` 执行）、`mode`/`credentials` 语义、AbortSignal、`timeout`、流式响应体（ReadableStream）、Response `arrayBuffer`/`blob`/`headers`、XHR `responseType`/`timeout`、上传进度事件（目前只有完成/失败）。

### 1.9 WebSocket：ws/wss 可用，二进制与扩展面是半成品

- 现状（o184＋o188＋o189）：ws/wss 握手（101＋Accept 校验）、分片重组上限 128 KiB（`WS_MSG_CAP`，net.c:3701）、ping→pong、close 握手、4 并发（`WS_MAX 4`）、相对 URL 解析、Origin＋Cookie（o189）、TLS 每会话（`tls_sess.h`，`TLS_SESS_MAX 4`）、增量握手。
- **帧层只认文本与二进制两种数据帧**（op 0x1/0x2，net.c:4082），控制帧 ping/pong/close 俱全；掩码帧直接 1002 拒绝；超限帧 1009。
- **JS 层二进制是字符串**：`send()` 只接受字符串（jsdom.c:3430 `WebSocket: send() takes a string in this build`）；`onmessage` 的 `data` 恒为 `JS_NewStringLen`（jsdom.c:3601）——二进制消息限 0x01–0x7F（o189/o190 已定为已知边界，需 ArrayBuffer/TypedArray 值贯通，与 IDB Blob 同依赖）。
- **无子协议、无扩展**：`ws_build_hs`（net.c:3918）不发 `Sec-WebSocket-Protocol`，不发 `permessage-deflate`（全树 0 命中）；`Sec-WebSocket-Extensions` 不解析。
- **WS 泵两处 consume 不发 ACK（o193 已记账，仍未修）**：net.c:4429（握手读阶段）与 net.c:4476（OPEN 阶段）调 `ws_consume_slot`（net.c:3853，只做 rxbuf 前移）后不发窗口更新 ACK；媒体泵同款位置已修（net.c:5057/5152，o193-fix2 注释“QEMU slirp sends no persist probes”）。触发条件与媒体泵同病：窗口写死 8 KiB＋slirp 无 persist 探针。
- 缺口清单：二进制 ArrayBuffer 贯通（收发双向）、子协议协商、`permessage-deflate`（依赖 §1.11 的解压）、consume-ACK 纪律（并入 o205）、wss 握手提速（依赖 o212 会话恢复）。

### 1.10 媒体与下载泵：各走专用槽，速率是每拍一块

- 媒体泵（o192/o193）：专用槽＋multipart 边界解析器＋256 KiB 帧缓冲（`MED_SBUF_CAP`/`MED_FRAME_CAP`，net.c:4544-4545）；`Connection: keep-alive` 只出现在它的请求头（见 §1.2）；暂停期缓存帧、恢复刷新 stall 时钟；http only（`med_parse_url` 注释“http only in o192 (https deferred)”）。
- 下载泵（o200）：4 并行（`DLP_MAX 4`）、复用 o187 的 drain＋落盘机械、取消删半成品、记录表 32 条落盘 `/WEBDATA/DL.DB`；但**无 Range、无续传**（见 §1.11），取消即丢弃已下字节。
- **速率瓶颈在发送侧**：上传 multipart 按 ≤1400 B 一块、每块等 ACK（`http_send_mp_stream`，net.c:2788；o186 实测约 2.8 KB/s）；下载侧每拍一块、窗口 8 KiB（见 §1.1）。
- 缺口清单：媒体 https（`med_parse_url` 的 https deferred）、下载断点续传（依赖 Range，见 §1.11）、上传窗口化（多块在途）。

### 1.11 压缩 / Range / HSTS / SSE / Beacon：五项全是零

- **压缩**：请求不发 `Accept-Encoding`、响应不认 `Content-Encoding`、无 gzip/deflate/br 解码器（全树 0 命中）。chunked 解码是唯一的传输编码处理。
- **Range**：请求不发 `Range:`、响应不认 `206`/`Content-Range`（全树 `206`/`Content-Range` **0 命中**）；下载取消即删半成品（o200），无续传接口；媒体 seek 不支持（jsdom.c:645 `seek is not supported in this build`）。
- **HSTS**：`Strict-Transport-Security` 全树 0 命中——不解析、不存储、不强制 http→https 升级；`http://` 导航永远走明文。
- **SSE/EventSource**：0 命中；`text/event-stream` 会被当成普通文档取回、无事件流解析。
- **Beacon**：`sendBeacon` 0 命中（测试站的 `/beacon` 回传是 harness 自用的 HTTP GET，不是产品 API）；页面卸载时无可靠小数据发送通道。
- 缺口清单：gzip/deflate 解码＋`Accept-Encoding`、Range 请求＋206 处理＋断点续传、HSTS 存储与强制升级、EventSource（`text/event-stream` 流式解析）、`navigator.sendBeacon`。

### 1.12 IPv6 / UDP / QUIC：协议栈在 IPv4 处截断

- **IPv6 为零**：全树 `ipv6`/`IPv6` **0 命中**；`handle_packet`（net.c:400-404）只分发 0x0806（ARP）与 0x0800（IPv4），0x86DD 无分支；DNS 只问 A 记录；地址全是 `u32` 单栈。
- **UDP 存在但只服务 DNS 与 LX 套接字**：`udp_send`/`udp_exchange`（net.c:539-557，DNS 用）、`net_udp_sock_*`（O44，LX 进程用）；无 UDP 校验和验证之外的传输语义、无拥塞控制。
- **QUIC 验证边界（硬约束）**：宿主沙箱封 UDP（本机任何 UDP sendto 都 EPERM，QEMU slirp 的 UDP NAT 随之回 ICMP net-unreachable；AGENTS.md 已记）——**QUIC 在本环境验不了**，不是“难验”，是“无验证路径”；另 QUIC 需整套新协议（连接迁移、0-RTT、丢包恢复、流复用）＋与 TLS 1.3 密钥编排缝合，工作量与 HTTP/2 不在一个量级。
- 缺口清单：IPv6（整栈：ND/ICMPv6/地址配置/DNS AAAA——属平台段，不在本段）、QUIC（见 §5 不做）。

## §2 网络相关资产盘点

| 资产 | 位置 | 网络段复用点 |
|---|---|---|
| TCP 层 | net.c:693-960（槽表、`tcp_send`、`tcp_input_body`、`net_tcp_*`） | o205/o206 的改动本体；槽表 8 槽是并发上限的硬约束，改动须先数槽 |
| HTTP 层 | net.c:1792-3070（`net_http_get`/`net_https_get`/`net_http_req_cb`/`http_drain`/`chunk_feed`） | o207/o209/o210 的改动本体；`http_drain` 的扫描器是加新头的唯一入口 |
| 异步引擎 | net.c:3141-3470（`anet_*`、`net_async_*`，1 活动＋FIFO 4） | o207 连接池的排队模型参照；o214 流式 body 的结算点 |
| TLS 层 | tls.c（1.2＋ClientHello）、tls13.c（1.3＋KeyUpdate）、x509.c（验链）、tls_sess.h（每会话状态，`TLS_SESS_MAX 4`） | o210 ALPN、o212 会话恢复、o213 P-384/OCSP 的改动本体；ClientHello 是手写字节，扩扩展须逐字节数 `ext_len`（tls.c:745 注释有血泪教训） |
| 缓存 | net.c:1375-1568（32 条／4 MiB／256 KiB，LRU） | o216 的 Vary 键化与落盘缓存接线点 |
| Cookie | net.c:1186-1394（128 条，`/WEBDATA/COOKIE.JAR`） | o216 的属性执行接线点；`webdata_save/load` 口径复用 |
| WS 引擎 | net.c:3701-4300（`ws_*`，4 并发，128 KiB） | o217 的二进制贯通与子协议接线点；o205 修 consume-ACK |
| 媒体/下载泵 | net.c:4534-5250（MED）、5253 起（DLP，4 并行） | o210/o211 的多路复用受益方（媒体流与下载可共享一条 HTTP/2 连接）；o215 的续传接线点 |
| fetch/XHR JS 面 | jsdom.c:2060-2180（fetch）、2627-2900（XHR）、3655 起（ajob 表） | o214 的改动本体；`FETCH_CAP`/`XHR_CAP` 512 KiB 是流式化的上限约束 |
| 锁纪律 | `net_rx_lock`（自旋锁，永不跨等待持有，o179 option B）、`net_busy`（单线串行）、`js_lock`（泵结算） | 任何新泵/新锁必须先过 o179 的锁纪律：锁内只组包发送、不跨 ARP/DNS/睡眠；o205–o211 的连接池设计必须先写清锁域 |
| 测试站与 harness | `~/workspace/.scratch-o61/o18X-site/`（:18X01，beacon 机制）、o192-site（:19201）、o194-site（:19401）、o187-site（:18701，大文件＋CD 头） | 网络段验收复用同一批站＋同款 beacon；HTTP/2 验收需一个支持 h2c/h2 的本地测试站（新建，见 §3 o210 行）；压缩验收需站端 gzip 响应（新建端点） |

## §3 分步序（o205 起）

| 步 | 内容 | 改动范围 | 验收口径 |
|---|---|---|---|
| **o205** | TCP 选项与窗口 | net.c：SYN 带 MSS（1460）＋窗口缩放（shift 2，即 32 KiB）；通告窗口按 `rxbuf 空闲` 动态算（下限 8192 保持兼容）；consume 后发窗口更新 ACK——WS 泵两处（net.c:4429/4476，o193 记账）与 `net_tcp_read` 读空复位点统一纪律；ISN 不动（见 §4 取舍 5） | 新 harness：对端抓包验 SYN 含 MSS＋WSS 选项；大文件下载中途窗口>8192 可见；WS 大消息流不再因窗口卡住（复现 o193-fix2 的暂停-恢复场景，WS 侧）；halt 扫描；门禁六套 |
| **o206** | TCP 可靠性 | net.c：RTO 自适应（SRTT/RTTVAR，初值 200 tick，上限沿用既有 200 tick 等待口径）；3 个重复 ACK 触发快速重传；SACK 接收（记分板＋重发缺失段）；延迟 ACK（每 2 段或 50 tick 一 ACK，仍立即 ACK 失序段）；保留“重发一次即失败”的调用方语义不变 | 验收：注入丢包（站端按序丢 1 段）→快速重传恢复、无整段 200 tick 空等；乱序段不再整段丢弃（SACK 记分板有命中）；halt 扫描；门禁六套 |
| **o207** | 连接复用与 HTTP/1.1 持久连接 | net.c＋net.h：per-origin 连接池（host:port→slot＋TLS 会话，池上限 6，复用前验 FIN/RST）；请求头改 `HTTP/1.1`＋`Connection: keep-alive`（https 路径的 `Connection: close` 改为按池走）；`net_busy` 从“全局单线”改为“每连接一把线锁＋池锁”，泵按连接取锁；响应 `Connection: close` 时驱逐；池满时最久未用先关 | 验收：同一 origin 连发 10 请求→抓包只见 1–2 根 TCP（SYN 计数）；第二请求无 DNS、无 SYN、无 TLS 握手；池满驱逐后新请求能建新连接；halt 扫描；门禁六套 |
| **o208** | DNS 缓存与预解析 | net.c：DNS 缓存表（16 条，host→IP＋TTL tick，到期失效；负缓存 30 s）；`dns_resolve_locked` 先查表；`<link rel=dns-prefetch>` 解析时预填表；CNAME 链追踪（同包多跳＋跨包一跳） | 验收：同一 host 连查 3 次→站端 DNS 只收到 1 次查询；TTL 过期后重新查询；坏域名负缓存期内不再发包；halt 扫描；门禁六套 |
| **o209** | HTTP 压缩 | net.c＋jsdom.c：请求加 `Accept-Encoding: gzip, deflate`；gzip/deflate 增量解码器（仿 `chunk_feed` 的流式骨架，接在 `http_drain` 的 sink 之前）；`Content-Encoding` 解析；解码后缓存键不变（Vary 在 o216） | 验收：站端 gzip 响应→页面字节与明文逐字同、解码后 `Content-Length` 口径一致；deflate 同款；不带编码的响应行为不变；halt 扫描；门禁六套 |
| **o210** | ALPN ＋ HTTP/2 帧层与 HPACK | tls.c＋net.c：ClientHello 加 ALPN 扩展（`h2`＋`http/1.1`，注意 `ext_len` 逐字节计数）；服务端选 `h2` 时走新帧层：帧头解析（9 B）、HPACK 编解码（静态表＋动态表＋Huffman 解码）、SETTINGS/HEADERS/DATA/WINDOW_UPDATE/GOAWAY；h2c（明文 prior-knowledge）先行于本地站验证、再接 h2（TLS） | 验收：新建 h2c 本地站→SETTINGS 握手成功、单流 GET 字节逐字同；HPACK 静态表命中＋动态表复用；GOAWAY 后降级 http/1.1；halt 扫描；门禁六套 |
| **o211** | HTTP/2 多路复用＋流优先级＋服务器推送 | net.c：单连接多流（流 ID 分配、并发流上限按 SETTINGS、流状态机）、多路复用（页面＋子资源同连接并发）、流优先级（依赖树简化：按资源类型分档）、PUSH_PROMISE（收到即按普通流收，推送的资源进缓存；实现成本高时可降级为 RST 拒绝推送，验收口径写明取舍） | 验收：h2 站一页＋4 子资源→抓包只见 1 根 TCP、5 流并发完成；流优先级下 CSS/JS 先于图片完成；推送资源进缓存、二次导航零取回；halt 扫描；门禁六套 |
| **o212** | TLS 会话恢复与 0-RTT | tls.c＋tls13.c：会话票据（NewSessionTicket 解析＋存储，票据加密用本地固定密钥派生——写明票据仅本机有效）；PSK 恢复握手（1.2 session ID＋1.3 PSK）；0-RTT 仅 GET 幂等请求（early_data 扩展＋重放风险注记，默认关、可开）；恢复失败回落完整握手 | 验收：同一 host 两次 wss 握手→第二次无证书飞行（抓包无 Certificate）；0-RTT 的 GET 在首个飞行即发出；票据过期/服务器拒恢复时完整握手仍成功；halt 扫描；门禁六套 |
| **o213** | P-384 锚定＋OCSP 装订＋HSTS | x509.c＋tls.c＋net.c：P-384 曲线算术（`ec_p384_*`，仿 `ec_p256_*` 的接口形状）＋证书解析放行 P-384 公钥＋锚定；ClientHello 加 status_request（OCSP 装订，5），验签 OCSP 响应（签名＋有效期，不做在线 OCSP 查询）；HSTS 存储（host＋max-age＋includeSubDomains，`/WEBDATA/HSTS.DB`，webdata 口径）＋http→https 强制升级 | 验收：P-384 叶子＋P-384 根的本地站握手成功（此前 fail-closed）；OCSP 装订过期响应被拒；HSTS host 的 http 导航自动升 https；halt 扫描；门禁六套 |
| **o214** | fetch/XHR 现代化 | jsdom.c＋net.c：fetch 读 `headers` 选项（经 `extra_headers` 进 anet）、`mode`/`credentials`（same-origin/cors/include 三档，预检见下）、AbortSignal（`signal` 选项绑 `net_async_abort_tag`）、`timeout`（XHR `timeout` 属性＋fetch `signal.timeout` 口径二选一）；CORS 预检（跨站非简单请求先 OPTIONS，`Access-Control-Allow-*` 执行，失败 reject 不发主请求）；Response 加 `arrayBuffer()`/`blob()`/`headers`；XHR 加 `responseType`（`""`/`text`/`arraybuffer`/`blob`）＋`timeout`；EventSource（`text/event-stream` 流式解析，`onmessage` 事件） | 验收：fetch 自定义头真上行；跨站 POST 先 OPTIONS 再主请求、服务器拒 CORS 时主请求零发出；AbortSignal 中断后 promise reject 且泵无残留；`arrayBuffer` 字节逐字对；EventSource 三事件逐条到达；halt 扫描；门禁六套 |
| **o215** | 流式 body 与 Range/断点续传 | jsdom.c＋net.c：Response 体流式（ReadableStream 最小子集：`getReader().read()` 按块结算，不再等整包 512 KiB）；`Range:` 请求＋206 处理（`Content-Range` 解析、分片拼接）；下载泵断点续传（取消后保留半成品＋`Range: bytes=<已下>-` 续传，服务器不支持时从头下）；媒体 seek 走 Range（`currentTime = N` 发 Range 取对应字节段——与 o192 的名义时钟口径写清边界） | 验收：1 MiB 响应流式读→首块在整包到齐前到达；下载 3 MiB 中途取消→续传后 sha 逐字对；服务器无 Range 时回落整包下载；halt 扫描；门禁六套 |
| **o216** | Cookie 与缓存现代化 | net.c：Cookie 属性执行（Expires/Max-Age 按 tick 强制过期、Domain 后缀匹配、Secure 仅 https 发送、SameSite=Lax/Strict 按“站点＝scheme＋可注册域”执行、超限逐出按创建时间）；缓存 Vary 键化（URL＋`Accept-Encoding`/`Accept-Language` 子集）、HTTPS 缓存（仅 200 且无 Set-Cookie）、重定向缓存（301/308 按 max-age 存）、落盘缓存 `/CACHE/`（webdata 口径，magic `CHC1`，损坏回退空态） | 验收：过期 cookie 不再发出；父域 cookie 子域可用、反向不可；Secure cookie 明文不发；Vary 两版本各存各取；重启后落盘缓存命中；halt 扫描；门禁六套 |
| **o217** | WebSocket 余项 | jsdom.c＋net.c：二进制 ArrayBuffer 贯通（`send(ArrayBuffer/Blob)`＋`onmessage.data` 按 `binaryType` 给 ArrayBuffer 或 Blob，与 IDB Blob 依赖一并销账）；子协议协商（构造器第 2 参数＋`Sec-WebSocket-Protocol` 往返）；`permessage-deflate`（复用 o209 的解压，`Sec-WebSocket-Extensions` 协商、上下文接管口径写明） | 验收：二进制 200 KiB 往返逐字对（超 0x7F 字节在内）；子协议协商失败时按规范关闭；deflate 帧解压后字节逐字对；halt 扫描；门禁六套 |
| **o218** | 网络段收官回归 | 全量复核 o205–o217 主验收＋标准门禁六套＋20 站＋install 17/17；段总账（各步验收数、已知边界清单） | 报告 results/o218-report.md；全轮零 halt；段收官结论 |

- 步号说明：o205–o217 各为一小步（一次一个改动、按序推进）；o218 为段收官回归（仿 o190/o195/o203）。
- 依赖链：**o205 是全段地基**（窗口＋ACK 纪律，o206/o207/o210 都依赖它）；o206 依赖 o205；**o207 依赖 o205＋o206**（池复用要在可靠传输上才成立）且是 o210/o211 的前提（多路复用要先有“连接”可复用）；o208 独立（可与 o205 并行思想，仍按序做）；o209 依赖 o207（压缩只在持久连接上有意义地摊薄握手成本，但技术上可独立——仍排 o207 之后）；**o210 依赖 o207＋o213 的 ALPN 部分**（ALPN 在 o210 内做，不另拆步）；o211 依赖 o210；o212 依赖 o210（PSK 恢复要过 1.3 握手状态机，与 h2 共用会话层）；o213 的 P-384 独立、OCSP 独立、HSTS 依赖 o216 的站点定义（先写 HSTS 存储、执行放 o216 之后——实施步内写清）；o214 依赖 o207（CORS 预检要发 OPTIONS，走池连接）；o215 依赖 o209（流式 body 与解压共用 drain 接线点）与 o207；o216 依赖 o214 的站点定义（SameSite 与 CORS 共用“站点”概念）；o217 依赖 o209（permessage-deflate）与 o214 的 ArrayBuffer 值贯通。
- 20 站与 install：o205–o217 动传输层与取回路径，**每步内须补跑受影响的门禁**（o153/o157 布局类、o181/o182 持久与异步、o163/o164 TLS）；20 站与 install 在 o218 段收官时统一跑（o210/o211 动 TLS 握手后，须在该步内先跑一轮 20 站小样本探路，不等段收官才发现回归）。

## §4 关键设计取舍（供实施步参考，不在本评估稿定案）

1. **连接池的锁域：每连接一把线锁＋池锁，还是保留全局 `net_busy`**。全局 `net_busy` 是 o179 死锁案的幸存者（锁永不跨等待持有），动它有风险；但 HTTP/2 多路复用要求“同一连接上多流并发推进”，全局单线与之直接冲突。建议 o207 把 `net_busy` 降级为“池管理锁”（只保护池表分配/驱逐，不跨等待），每连接一把自旋锁管自己的槽与发送；泵按连接取锁、按拍推进。验收必须包含“池锁＋连接锁双锁下的死锁探针”（两泵同时抢同一连接）。
2. **HTTP/2 先 h2c 还是先 h2**。h2c（明文 prior-knowledge）不用动 TLS，帧层与 HPACK 可先在本地站上验通；h2 要 ALPN＋TLS 会话缝合。建议 o210 先 h2c、再 h2，两轮验收分开写，不把 TLS 风险与帧层风险绑在同一轮。
3. **0-RTT 默认关**。0-RTT 有重放风险（RFC 8446 8.3），只放 GET 这类幂等请求、且默认关闭、由页面显式开启（`fetch` 选项或 `WebSocket` 构造参数二选一，实施步定）。评估稿不替实施步拍板开启方式，只定“默认关＋仅幂等”。
4. **P-384 算术：新写还是复用 P-256 的骨架**。`ec_p256_*` 是手写大数＋点运算，P-384 是同款更大字长（384 位＝12×32 位 limb）；建议仿接口形状新写 `ec_p384_*`（不要试图把 P-256 模板参数化，C 语言无模板、宏参数化会把调试拖垮）。工作量是本段第二大（仅次于 HTTP/2），o213 内可再拆两轮：先曲线算术＋解析放行、再锚定＋OCSP＋HSTS。
5. **ISN 可预测不修**。`0x2B7E1516u ^ tick*2654435761u` 是确定性序列号，公网可预测；但修它要接真随机源（`rng_bytes` 已有，TLS 在用），改动面极小——评估稿仍把它排在 §5 之外、记入 o205 的附带项：o205 顺手把 ISN 换成 `rng_bytes`，不另立步。
6. **307/308 方法保留**。`fetch_url` 与 XHR 重定向循环目前一律改 GET；规范要求 307/308 保留方法与 body。o214 修 fetch/XHR 时一并改（body 需重发，multipart 流不可重发时按规范降级为失败并写明），不另立步。
7. **压缩的 Vary 键化放 o216，不放 o209**。o209 先让 gzip 通路跑通（同一 URL 单版本缓存）；Vary 多版本是缓存键重构，留 o216 与 HTTPS 缓存、落盘缓存一起做，避免 o209 同时改解码与键。

## §5 明确不做的项

- **HTTP/3 / QUIC**：需整套新协议（UDP 传输＋连接迁移＋0-RTT＋丢包恢复＋流复用）且**本环境无验证路径**（宿主 UDP EPERM、slirp 回 ICMP，见 §1.12）；等真机 UDP 通路（Chromebook 3 实机批或外部测试机）后再评估，不先写代码。
- **WebRTC**：需 DTLS/SRTP/ICE/STUN 全套，与浏览器主线无关，o180 已定为不做。
- **WebTransport**：依赖 HTTP/3，见上。
- **Brotli（br）解码**：新解码器工作量与 gzip 相当，收益只在少数站；o209 只做 gzip/deflate，br 留后续（请求头不声明 br，服务器不会发）。
- **IPv6**：整栈工作（ND/ICMPv6/地址配置/DNS AAAA/双栈 Happy Eyeballs），属平台段，不在本段；本段内 IPv6 相关只记现状，不动手。
- **DNS-over-TLS / DNS-over-HTTPS**：无 TLS 侧的 DoT 端口与 DoH 的 HTTP 语义底座，且本地 DNS 是可信的 QEMU 侧地址；留后续。
- **Service Worker / Push API**：o180 已定为不做（需后台执行模型），与本段无关。
- **TLS 1.3 后量子密钥交换**（X25519MLKEM768 等）：无 PQ 密码学栈，标准与部署都在演进中；留后续。
- **证书透明度（SCT）执行**：o213 只做 OCSP 装订；SCT 需 CT 日志验证路径，留后续。
- **HTTP/2 服务器推送的强制实现**：o211 收到 PUSH_PROMISE 即按普通流收；若实现成本高，允许降级为 RST 拒绝推送（验收口径写明取舍，不做假推送）。

## §6 已知边界（进段收官时复核）

- `net_busy` 单线串行是 o207 之前所有网络验收的既有属性；o207 之前不要以“并发提速”验收任何一步。
- TCG 下速率数字无意义：上传 2.8 KB/s、wss 握手 5–10 s、页面加载秒级均为本环境属性，验收只看功能与字节正确性，不以速率裁决。
- 20 站轮的 t19（sanmina.com）完成口径问题（o203 §8：页面完成等待外网 https 子资源、无超时放行）仍在；o215 的流式 body 落地后，页面完成口径可能要重定——实施步内写明。
- 同族 halt 现 20 例（o203 §6，#18/#19/#20 未定案）；#16 调度器 fault（`sched_common+0x1746`）待内核 hunt；网络段验收每轮照例做 halt 八模式扫描。
- `file://` 绝对形式未修（o202 已知边界，沿用）；o203-F1/F2 的 settle 时序（o200 异步化引入）是网络段动泵时最容易碰到的回归点——o205–o211 每步改泵后须重跑 o197/o199/o200 的 settle 相关验收。
- o210/o211 动 TLS ClientHello（加 ALPN 扩展）后，o163/o164 的 TLS 套件验收须在该步内重跑，不等段收官。
- 宿主出网被出口代理中间人化（证书签发者 `CN=Hatch Sandbox Egress CA`）——宿主侧 TLS 握手结果不可信；网络段验收一律用本地测试站（回环对照），不用宿主出网验 TLS。
