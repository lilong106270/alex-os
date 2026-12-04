# o216 报告：Cookie 与缓存现代化、懒分配流槽

- 日期：2026-11-17
- 终版构建：`74622010f5c2fc81e59a77b5d221f806e2367c9e33a5de0a877e5095c7e6a7c5`（6,237,184 B）
- 签名槽：CABND 0x5ef090 / FONT 0x5ef110（RVA 0x5f1090 / 0x5f1110；较 o215 ＋0x4A00，F1–F4 均未再动）
- 主验收：run7 **80/80 PASS**（终版构建）
- 门禁六套：**56/56**（o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12）
- install：**17/17**（终版构建）
- 20 站小样本：一轮完成，四站与 o210–o215 基线分毫不差，无 halt

## 1. 实现要点（o204 评估稿定版；依赖 o214 的站点定义 src/urlutil.c/h）

### N1 Cookie 现代化（`src/net.c`，N1a–N1f）

`cookie_t` 追加 `secure` / `httponly`、`samesite`（0 未设＝Lax 默认，1 Lax，2 Strict，3 None）、`host_only`、`created_tick`、`expires_tick`（单调 tick，0＝会话 cookie）。

存储（共用解析函数）：Secure/HttpOnly 标志、SameSite 值、Domain（去前导点＋小写，须为响应 host 后缀否则拒存）、Path 缺省为请求路径目录、Max-Age≤0 即删、Expires 用 `http_parse_date` 与同头块 Date 差分得 `expires_tick`（Expires≤Date 即删；无 Date 则当会话 cookie）、SameSite=None 且无 Secure 拒存；同键＝（有效域，path，name）。

发送 `net_cookie_header(host, path, is_secure, site_host, method, is_top_level, out, cap)`：先清过期；域匹配（host_only 精确，否则 host==域或以 "."+域结尾）；Path 规则（相等，或前缀且 cookie path 以 '/' 结尾或请求下一字符为 '/'）；Secure 仅 https 发；SameSite 按 `url_reg_domain` 比较可注册域（本站全发；跨站 Lax 仅顶级 GET，Strict 不发，None 发）。满时先逐过期、再逐 `created_tick` 最小。

调用点：同步 `net_http_req_cb`（加 bool top_level 参数；包装 `net_http_get_cb`=true、`net_http_get_dl`=true、`net_http_get_cb_nc`=false、POST 类=false）、`anet_build_req`（is_secure=r->is_tls，site_host=browser_cur_url() 的 host，top_level=false）、WS（top_level=false）、DLP（top_level=true，GET）。`net_https_get` 旧路径加 Cookie（is_secure=true，top_level=true）＋扫 Set-Cookie＋缓存接线。附带修了 MED 的 "Cookie: " 双前缀 bug。结构体变大后 o215 时代旧 jar 因 webdata_load 总长校验失败干净回落为空。

持久化 expiry tick 为 boot-relative，重启后剩余 TTL 会高估（无墙钟，记为已知偏差）。

### N2 document.cookie（`src/jsdom.c`）

net.c 出口 `net_cookie_document(host,path,is_secure,out,cap)`（过滤 HttpOnly）与 `net_cookie_set_js(host,path,is_secure,cookie_str)`（HttpOnly 属性忽略；Secure 在 http 页拒存；默认 Path＝页路径目录）；doc_funcs 加 `JS_CGETSET_DEF("cookie",...)`；页 host/path/is_secure 取自 browser_cur_url()+url_parse（须去端口）。

### N3 缓存现代化（`src/net.c`，N3a–N3f）

`cache_ent` 追加 `vary[128]`、`vary_key[256]`、`vary_star`；新增 `http_scan_vary_to`；`cache_vary_key(req_hdrs, vary_names,...)` 按名取值拼串；`cache_find_vary(url, req_hdrs)`（vary 为空直接命中，有 vary 比对现算值，Vary:* 永不命中）；`cache_store` 新签名加 vary/vary_key（sync、anet、h2conn_fetch、mf_finish、h2_push_store 五处，后三者 vary 留空）；no-store 仍禁存，private/public 解析后仍可缓存（私有浏览器缓存口径）；no-cache 仍每次重验。

https 缓存：anet 去掉三处 `!r->is_tls` 门（RESOLVE 查表、DRAIN 存、304 刷新走 vary 口径）；`net_https_get` 旧路径加查表/条件头/存储；`net_http_cache_lookup` 只命中 vary 为空条目。容量口径不变：32 条 / 4 MiB 总量 / 256 KiB 单条，LRU。Expires 已有（o189：Expires−Date 作 max-age）；ETag/Last-Modified 条件请求与 304 复用已有（sync＋anet）。

Vary 键源：`cache_canon_hdrs(cookie, extra, cond,...)`（Cookie as-sent＋extra＋固定默认头；cond 排除在两侧之外以保证查表/存储一致）；sync 用提升到函数作用域的 `ck_sent`，anet 用 `vary_hdrs[768]` 快照（anet_build_req 内填）。

### N4 懒分配流槽（`src/jsdom.c`，N4a–N4d）

提交时不再 stream_alloc，sink 改跳板 `fetch_live_sink`（ctx 传 ajob；流已分配走 stream_sink，否则走 fetch_sink(&a->ab)）；preflight/redirect 重提交同理。`ajob_ensure_stream(a)`（alloc 失败则 GC 重试一次）只在三处调用：early-resolve 前、resp_get_body（live 时）、resp_maybe_drain（live 时）。Response.body 改 getter：fetch_build_response 不再置 body 数据属性；resp_t 加 `ajob_tag`（live 时为 ajob 下标，-1 已结算）、`live`、`body_obj`（已建流对象缓存）；getter 在 live 时调 ajob_ensure_stream，结算后在 resp body 上建已 done 流（alloc 失败抛 TypeError "too many streams"）；ajob 加 `early_resp_obj`（Dup，供 settle 分支更新 r->len，settle/free 时释）。early-resolve 不分配流。MAXSTREAM 保持 32。

关键判定：C4 用 40 次顺序 fetch、Response kept 在数组里、从不碰 body——旧代码提交即占槽、33 次后失败；新代码零槽占用。另加 1 MiB.body 流读验跳板。

## 2. 主验收（本地测试站 `~/workspace/.scratch-o61/o216-site/`，端口 21601/21602/21603）

测试站端点：`/c/set`（结构化 Set-Cookie 参数 n/v/ho/maxage/expires/path/domain/samesite/secure）、`/c/echo`（body "COOKIE:<头>"＋CORS）、`/c/clear`、`/cache/` 九种（maxage/etag/lastmod/vary/nostore/nocache/expires/private/public，body 带服务端命中计数 #N；etag/lastmod/nocache 带验证器、收到条件头回 304；vary 按 Cookie 头分 body；expires 发 Date＋Expires=now+3600）、`/s/small`（1024 B ASCII，no-store）、`/s/big`（1 MiB 二进制，no-store）、页 `/k1.html` / `/k2b.html` / `/k3.html` / `/k4.html` / `/k1s.html`、`/beacon`（写 beacons.log 与 requests.log 双份）。每请求记 requests.log 一行（port/method/path/status/Cookie/If-None-Match/If-Modified-Since）。

环境限制（本轮实测）：沙箱把宿主非回环 TCP 全重定向到 198.19.0.1:3128 代理；客机无 hosts 文件；/etc/resolv.conf 只读绑定挂载（nameserver 198.19.0.1）；沙箱 DNS 把 nip.io/sslip.io 等公网通配名改写成合成地址 198.18.183.x。故**单 host 10.0.2.2**（slirp 网关）。后果：SameSite 跨站 fetch withheld 与 host-only vs Domain 跨 host 在本 rig 不可测（记已知缺口）；客机 DNS 已死（example.com 与 www.baidu.com 均 `[DNS] store... neg`，宿主 UDP sendto EPERM，slirp 转发失败）——20 站改走本地镜像（见 §6），不受影响。

| 轮次 | 构建 | 分数 | 备注 |
|---|---|---|---|
| run1 | d3f2d7ff…（N1–N4） | 中途叫停 | k1 页 JS 栈溢出（5 层同步调用链撞 96 KiB QuickJS 栈预算）；客机 DNS 死。页面 JS 全改扁平、/c/set 结构化参数 |
| run2 | d3f2d7ff… | 中途叫停 | F1 定案（N4 懒流槽竞态，见 §3） |
| run3 | d2183219…（F1） | 41/50 | k1 17/19（F2/F3）；k1s 5/5；k3 6/9（F4 初现）；k4 beacon 未到（F5 初现）；halt 0 |
| run4 | adff5b4c…（F2/F3） | 71/80 | k1 19/19；k1s 5/5；k3 beacon 被 '#' 截断；k4 流读完美但 .text() 768 字符（F5b）；halt 0 |
| run5 | adff5b4c… | 中途叫停 | harness 超时 180s 太短（k1 页约 250s+）；k1 推进正常，harness 误杀页面。超时放宽 |
| run6 | adff5b4c… | 52/54 | k1 19/19（beacon 迟到 360s 仍不够）；k4 ok；F4 根因定案（§3）；halt 0 |
| run7 | **74622010…（F4）** | **80/80** | **终版满分**；halt 0 |

run7（终版）明细：
- k1 19/19：httponly-hidden/wire、maxage0/3600、expires-past/future、path-a/b/foobar/foobar2、domain-self/foreign/suffix/suffix-no、samesite-lax-stored/strict-stored/none-reject、js-set/js-read 全 ok。
- k2b（boot1＋boot2 顶级导航）：`ho=1; exp3600=1; expfut=1; dom=1; domsuf=1; lax=1; strict=1; js1=v1`（expst 正确缺席；Secure 门控正确）。
- k1s 5/5：secure-https、secure-visible、none-secure、xhr-cookie、https-cache 全 ok；https /cache/maxage 恰 1 请求。
- k3 9/9：maxage、etag（etagB==etagA "ETAG:-1"，status 200）、lastmod、vary、nostore、expires、private、public、nocache 全 ok；线级计数全对（etag/lastmod/nocache 各 [200, 304]，vary 2 次 200，nostore 2 次 200，maxage/expires/private/public 各 1 次 200）。
- k4 ok：40 kept fetch、.text() 1024、流读 1048576/first 0/bad -1。
- 四 boot STK 全 < 192 KiB（tid2 最高 0x166c0=91 KiB）；halt 签名 0。

## 3. Fix 链（F1–F5）

**F1（run2，N4 懒流槽竞态）**：early-resolved 的 Response 在 settle 时 `r->live` 保持 true（全树无 `live=false` 赋值）；`stream_mark_done(-1)` 是 no-op；`ajob_free_slot` 释放 job 后，事后调用的 .text() 走 `resp_ensure_stream`（job 已 freed → false）→ .text() 以 "too many streams" 静默 reject（unhandled rejection 串口无输出），链死。快响应（6 字节本地）必触发。修复（src/jsdom.c，ajob_settle_one early 分支）：settle 时置 `r->live = false`（并更新 r->len）；事后 .text()/.json()/.body 走 settled 路径。run3 起验证通过。

**F2（run3，ck_same_site 用错比较对象）**：用 `c->domain`（Domain 作用域）与 site_host 比可注册域；Domain=0.2.2 的 cookie（由 10.0.2.2 设置）被判 cross-site（url_reg_domain("0.2.2")="0.2.2" ≠ "10.0.2.2"），Lax 在 fetch（非顶级）时被 withheld。修复：改比 `c->host`（设置该 cookie 的站点）。证据：domsuf 存上了（store 行＋k2b 顶级导航带 domsuf=1），仅 fetch 不发；dom（Domain=10.0.2.2）正常发送。run4 起验证通过。

**F3（run3，Expires 属性从未被解析）**：`http_scan_set_cookie` 里 Expires→tick 的转换调 `http_scan_dates_to`，后者只认行首 `date:`/`expires:` 响应头；而 cookie 的 Expires 是 Set-Cookie 内的 `Expires=<date>` 属性（等号非冒号），he 恒 false → expires_tick 保持 0 → 当会话 cookie 存下、永久发送。修复：he 为假时用 `http_parse_date(nw.expires, ck_len(nw.expires), &ev)` 直接解析属性值；Date 基线仍取自头块。过去 Expires 时 expires_tick=now，store 侧 `now >= et` 即删。run4 起验证通过。附带确认：`[NET] cookie store X path=/` 行在 `cookie_store_parsed` 返回后才打印，与是否真正存上无关——被拒的 cookie 也会打印该行，读串口时勿以此行为存上证据。

**F4（run3–run6，304-served body 被陈旧字节污染；run6 定案）**：第 2 次 .text() 返回 `[约 380 字节的 Python http.server 400 错误页][7–10 字节的正确缓存体]`，status 仍为 200。根因：`http_drain`（net.c）的 body 投递块把 `tcp_rxlen` **全部**喂给 sink，既不查 `rec_status == 304`（304/204 永无 body），也不按 Content-Length 限长。304 响应本身带 Content-Length: 0；池化连接复用时 TCP 缓冲在 304 头后仍有残留字节（上一响应的残留体），drain 把它们当作本响应的 body 喂给 sink，污染 ab.buf；304-serve（anet_on_headers_locked）随后把正确体追加在污染内容之后，.text() 按总长读回。修复（src/net.c，http_drain）：rec_status 为 204/304 时 `rx_consume(tcp_rxlen)`（丢弃陈旧字节，保持池化连接干净）且不向 sink 投递任何字节；304-served 的缓存体成为唯一内容。run7 k3 9/9 验证通过（etagB==etagA 等）。400 HTML 本身的来源（池化连接上哪一次请求产生）未完全定案——run6 server.log 无 400 记录，EFI/源码里无该 HTML；drain 修复使 304 路径对此类残留免疫。Content-Length 限长（200 路径的同类加固）记为后续项，本步未做。

**F5（run3 k4 beacon 未到）**：run4 k4p 进度 beacon（262144/524288/826382）＋k4wd 看门狗证实流读正常完成；run3 的缺 beacon 未复现，视为偶发，run4–run7 均正常。

**F5b（run4，测试产物）**：.text() 对二进制 body 返回 768 字符（1024 字节已完整交付，[NET] http 200 bytes=1024 ×41；ArrayBuffer 流读二进制精确）。判定为字符串解码产物（QuickJS 对 ≥0x80 字节的 UTF-8 解码折叠），非数据丢失。.text() 是文本 API，喂二进制属测试设计错误。修复（测试侧）：/s/small 改为 ASCII（A-Z 循环，1024 B）；/s/big 保持二进制（ArrayBuffer、逐字节校验）。run6 起 k4 .text() 返回 1024，k4 ok。

测试侧修复（与产品修复同轮落盘）：服务端 beacon 双写（beacons.log＋requests.log）；setc 默认补 `&path=/`（缺省 Path 是 /c/，发不到 /k1.html）；harness beacon 正则 `BEACON \S+ test=`（服务端写 `BEACON HH:MM:SS test=`）；k3 诊断值 '#'→'-'（'#' 会截断 beacon URL fragment）；harness 超时 K1/K3 360→480、K1S 300、K4 480（k1 页 TCG 下约 370–380 秒才跑完）。

## 4. 门禁六套 56/56（终版构建，状态目录 `o216-gate-state/`）

run-chain（`CHAIN_EXTRA_TOOLS="go rustc"`），发车前恢复工具链：recover_o183.sh（libgtk-3-dev 等 dev 库＋探针库重编），独立核验通过——pkg-config gtk+-3.0 3.24.41 / gdk-pixbuf-2.0 2.42.10 / Qt6Widgets 6.4.2 / xkbcommon 1.6.0，/tmp 探针 60 个全套在位，RECOVER_RC/RUNTIME_RC/DEV_RC 均为 0。

| 套件 | 分数 | 用时 |
|---|---|---|
| o153 | 3/3 | 4m30s |
| o157 | 4/4 | 4m44s |
| o181 | 11/11 | 8m26s |
| o182 | 17/17 | 10m36s |
| o163 | 9/9 | 4m27s |
| o164 | 12/12 | 5m00s |

o182 A 系列（流槽回归）17/17，确认 N4 懒分配未回归。链 01:03:58–01:41:41 全绿，无 halt。

## 5. install 17/17（终版构建）

`tools/qemu_o177_install_test.py`，RESULT: 17/17 PASS。

**本世代 CA 束口径（先查再定）**：宿主 CA 束 PEM 181,489 B（2026-11-16 21:20 更新）→ DER 体 **131,848 B**（121 public＋4 test，sha512 `5df18d61…`），较 o214 世代的 131,849 少 1 B。测试脚本六处硬编码 131849/00020309 已更新为 131848/00020308（仅测试期望，产品代码未动；o215 报告里 "131,848 与 131,849 是一回事的不同口径" 的说法是误记——两者是真实 1 字节差，源于宿主 CA 束更新）。字体 1,950,544 B sha512 `e5058e83…` 未变。

Phase 0：cabnd 镜像捕获（新 trailer，131848 B）、拒装＋安装 PASS、cabnd sig ok len=00020308、种子 sha512==宿主、font sig ok、种子 sha512==宿主、无 fault。Phase B：已装卷独立启动、unlock、浏览器打开、cjk.html 加载、运行时 CJK 从种子 /FONT 加载（`[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC`）、无 fault。串口存档 `results/o216-install-serial.log`。

## 6. 20 站小样本（一轮完成——无 halt 截断）

o216 样本脚本（o215 样本的副本，状态目录 `o216-sites-sample-state/`）：本地镜像（`~/workspace/.scratch-o61/o173-sites/`，:18093，局域网 IP 直连）——客机 DNS 已死不影响本测试。

| 站 | 字节 | 等级 | 与 o210–o215 基线 |
|---|---|---|---|
| 百度 t01 | 730,302 | A | 分毫不差 |
| B站 t04 | 28,587 | B | 分毫不差 |
| 知乎 t05 | 46,039 | A | 分毫不差 |
| 抖音 t10 | 2,397 | B | 分毫不差 |

halt-sentinels []。串口存档 `results/o216-sites-serial.log`。

## 7. halt 新增（0 例；家族仍 37 例）

o216 主验收 run7（4 boot）、门禁六套、install 两阶段、20 站样本——halt 签名全部为 0，无新增候选。家族仍 37 例（#16 调度器 fault 待内核 hunt，不阻塞）。

## 8. 已知边界与后续

- **站点定义无 PSL**（o214 口径沿用）：SameSite 跨站判别按 `url_reg_domain`（可注册域近似），无公共后缀列表。
- **SameSite 跨站 fetch withheld 与 host-only vs Domain 跨 host 在本 rig 不可测**（单 host 10.0.2.2，见 §2 环境限制）；SameSite 顶级导航的跨站判别亦不可测（net.c:2234 空 site_host 按 same-site 处理）；跳板导航方案已死。
- **Service Worker、DoT/DoH、HTTP/3 明确不做**。
- **h2 路径不发 Cookie**（h2m_request 无 Cookie 入口，改动面跨 h2.c/hpack，记边界）。
- **o204 的重定向缓存（301/308 按 max-age 存）与落盘缓存（/CACHE/ CHC1）不在本步验收口径内**，本步不做，记后续（o218 复核时再定）。
- **会话 cookie 跨重启仍随 jar 持久化**（既有语义，未改）；持久化 expiry tick 为 boot-relative，重启后剩余 TTL 会高估（无墙钟，记为已知偏差）。
- **http_drain 的 Content-Length 限长（200 路径）未做**：F4 只修了 204/304 不投递 body；200 响应若 TCP 缓冲含超长残留字节仍可能多投，记后续加固项。
- **o208 两项产品差距仍挂账**（browser_dl_settle 缺 wm_redraw；install.c sha512 逐字节打印非原子）。
- o216 之后：o217（WebSocket 余项）→ o218 段收官回归 → 多进程沙箱 → JS JIT → 实机问题批。

## 证据索引

- 检查点：`~/workspace/.scratch-o61/o216/checkpoint.md`
- 测试站：`~/workspace/.scratch-o61/o216-site/server.py`（21601/21602/21603）
- harness：`tools/qemu_o216_test.py`（另有 o216 20 站样本 `tools/qemu_o173_sites_test_h1_o216sample.py`）
- 串口存档：`results/o216-run7-boot1..4-serial.log`、`results/o216-run6-boot3-serial.log`、`results/o216-run6-boot4-serial.log`、`results/o216-run4-boot3-serial.log`、`results/o216-run4-boot4-serial.log`、`results/o216-run3-boot3-serial.log`、`results/o216-run3-boot4-serial.log`、`results/o216-run2-boot1-serial.log`、`results/o216-run2-boot2-serial.log`、`results/o216-run1-boot1-serial.log`、`results/o216-install-serial.log`、`results/o216-sites-serial.log`
- 门禁链：`~/workspace/.scratch-o61/o216-gate-state/chain.log`
- install 日志：`results/o216-install.log`
