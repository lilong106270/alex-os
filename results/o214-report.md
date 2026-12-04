# o214 报告 — fetch/XHR 现代化（P11 浏览器主线）

- 日期：2026-11-16
- 基线构建：`bf50f1d4…`（6,136,832 B，o213 终版）
- **终版构建：`75dc2f705398c579ff317a2efa95cb59dbc61c4c9556db235de6ff478aade84f`，6,187,008 B**
- 签名槽：CABND `0x5e2c90` / FONT `0x5e2d10`（marker 搜索各恰 1 次；RVA `0x5e5090`/`0x5e5110`；已由 o213 值 `0x5d6a90`/`0x5d6b10` 重推导并写回 `src/cabnd.h`）
- 工作树：`~/workspace/longos-419/fix/longos419/`；检查点：`~/workspace/.scratch-o61/o214/checkpoint.md`

## 1. 实现要点

**新建 `src/urlutil.c/h`**（无内核依赖，host 单测 22/22）：`url_parse`（默认端口归一 http 80 / https 443）、`site_of`、`same_origin`、`same_site`。
“站点”定义：scheme＋可注册域（末两标签近似，无 PSL；IP/单标签即本身；端口不计入站点）；同源＝scheme＋host＋归一端口。SameSite 与 CORS 共用，供 o216 复用。

**`src/net.c`（anet 引擎）**：`anet_parse_url` 放行 `https://`（默认 443）；新阶段 `ANET_PHASE_TLS_HS`（CONNECT 与 SEND 之间，`tls_sess_alloc/begin`＋`tls_sess_no_h2`，ALPN 只报 http/1.1，握手受 120 s deadline 约束）；SEND 经 `tls_sess_write`（≤4096 B/次）；DRAIN 用双槽法（另 alloc 一槽作明文暂存，`tc_cur` 切槽调 `http_drain`，窗口 ACK 发回真槽）；TLS 永不 `pool_keep`；https 不走缓存；`net_async_submit_ex`（`cred_omit`、`stream` 标志）；`net_async_is_done`。cookie-over-HTTPS 随打通自动带上（Secure 过滤留 o216）。

**`src/jsdom.c`**：`js_fetch` 重写（headers/mode/credentials/signal/timeout 选项）；CORS 预检（跨站非简单请求先 OPTIONS，同 tag 两阶段；拒 CORS 时主请求零发出；mode same-origin 跨站立即拒；no-cors 结算 opaque Response）；Response 加 `arrayBuffer()`/`blob()`/`headers`（Headers 类）；XHR 加 `responseType`（`""`/text/arraybuffer/blob）＋`timeout`＋`withCredentials`/`ontimeout`；`AbortSignal`/`AbortController`（`signal.timeout()` 口径，ajob deadline 强制）；EventSource（`text/event-stream` 增量 SSE 解析，`stream=1` 关闭 stall/deadline 上限，重连按 retry＋Last-Event-ID，ES_MAX 2）；307/308 保留方法＋body（非 mp 体；multipart 流不可重发时诚实失败）；301/302/303 转 GET；HSTS 升级接线到异步 fetch/XHR 提交与重定向。

锁纪律：`net_rx_lock` 永不跨等待持有（o179 option B）。

## 2. 主验收（本地测试站 `~/workspace/.scratch-o61/o214-site/`，9 boot）

| 轮次 | 构建 | 结果 |
|---|---|---|
| 轮 1 | 构建轮 1 | 68/72 |
| 轮 2 | 探针构建 | 70/72 |
| 轮 3 | 干净构建 `5b8e65d0…` | **72/72** |
| 轮 4（终版） | `75dc2f70…` | **72/72** |

轮 4（终版）明细：全部 beacon ok（b1/b7/b2/b3 denied-ok/b4/b5/b6/b8/b9/b10）；站端断言全过（X-Test-214 回显 x1、B2 OPTIONS 83 / POST 205、B3 OPTIONS x1 / POST x0、SSE-START x1、TLS conns x7、21411 /echo x1）；halt 0 全轮；STK 全 < 192 KiB（tid2 最高 0x11e80）。状态目录 `~/workspace/.scratch-o61/o214-run4-state/`。

**轮 1→3 的修复链**：

- B10 `same-origin-resolved`：`ajob_submit_fetch` 缺初始 same-origin 拒（只重定向路径有），请求真发出去了。修：提交时 `cors_mode==0`＋cross 即 return -3，`js_fetch` 映射为 TypeError；`_mp` 同款。
- B1：其一是测试 bug（站端 `/echo` 把头名小写回显，页内大小写敏感检查误判；已修为 `toLowerCase`）；其二是产品 bug。
- B1/B5 的产品根因（终极定案，距离数学）：`js_call_c_function`→`headers_get` 距离 1,334,822 B、→`es_close` 1,333,942 B，均超 o151 guard 上限 +0x140000（1,310,720）约 24 KB；而能工作的 `js_fetch`（1,216,966）、`resp_text`（1,289,126，裕量仅 21 KB）、`xhr_send` 全在窗内。修：`src/quickjs.c` 两处 guard 窗口放宽到 ±0x400000（覆盖整段 .text 约 3.1 MB）。临时探针已全撤。
- B3 是 harness bug（成功值 `denied-ok` 但 `check_beacon` 硬断言 `["ok"]`；已修为 expect 参数）。

## 3. 门禁六套 56/56（终版构建）

| 套件 | 结果 | 备注 |
|---|---|---|
| o182 | 17/17 | 见 fix4 |
| o153 | 3/3 | 首轮 T2 偶发竞态，重跑通过 |
| o157 | 4/4 | |
| o181 | 11/11 | |
| o163 | 9/9 | |
| o164 | 12/12 | |
| **合计** | **56/56** | 状态目录 `~/workspace/.scratch-o61/o214-gate2-state/` |

**fix4（门禁抓到的真回归）**：o182 首轮重跑 16/17，唯一败项 A5：站端日志证实 `POST /redirect` → 302 后跟的是 `POST /static.html`（空体）→ 服务器 404。根因：`ajob_settle_one` 的 301/302/303 分支，fetch 只清了只写不读的 `is_post`，没改真正发出去的 `a->method`；同步 XHR 路径与异步 XHR 分支都改了方法串，只有 fetch 漏了（o213 时 A5 通过，系 o214 ajob 改写引入）。修复：!preserve 分支无条件 `ls_copy(a->method, "GET", 16)`，与注释规则及两条同级路径一致；307/308 保留路径未动。修复后 o182 17/17。

**o153 T2 偶发**：gate2 首轮 2/3——[Send] 点击在 form-post 页到达前发出，命中上一页 echo 页的 stale 布局（`best=3 tag=p`），未触发提交；页面随后正常加载，客机健康。fix4 与槽头文件均与原生表单提交（DLP/nav 路径）无关。重跑 3/3。证据：`results/o214-o153-t2-stale-click-serial.log`。

**o182 首轮的两次偶发故障**（均未在重跑复现）：boot1 在 A5 首键后无声楔死（串口彻底静默，无 fault 行；证据 `results/o214-o182-boot1-wedge-serial.log`）；boot2 死于 SFRAME halt（第 29 例，见 §6）。

## 4. install 17/17（终版构建）

本世代宿主 CA 束实测 131,849 B（121 public＋4 test），与脚本口径一致，无漂移；字体 1,950,544 B。P0 cabnd sig ok＋种子 sha512==宿主、font sig ok＋种子 sha512==宿主、B 运行期 CJK 从已种 `/FONT` 加载；两阶段均无 fault 行。**签名槽头文件修复经 install 实测验证**（若 `cabnd.h` 仍是 o213 旧值，`install.c` 会在错误偏移验签）。

## 5. 20 站小样本（部分完成——halt 家族阻断）

与 o210/o211/o212/o213 同口径 A2/B2 对照，共三轮：

- **百度：730,302 B、grade A（三轮一致，与 o213 基线分毫不差）**
- **B站：28,587 B、grade B（第三轮测得，与 o213 基线一致）**
- 知乎、抖音：未测得。三轮均在中途被 o152 同族 halt 截断（#30/#31/#32，见 §6），其余站 0 字节 C 级是 halt 截断所致，不是浏览器失败。

## 6. halt 新增（4 例 SFRAME 同族＋1 例无声楔死）

halt 家族此前 28 例；本轮新增 #29–#32，签名全为 `[SFRAME] home-corrupt tid=00000000 … rip=0000000033301C63 … state=00000001`，继而 `[SFRAME] halting`（o152 同族；fa 差异属栈地址不同；属 #16 调度器 fault 待 hunt 项，与 o214 代码无关）：

| 编号 | 场景 | fa | 证据 |
|---|---|---|---|
| #29 | o182 首轮 boot2，启动打字中 | 0x457FF10 | `results/o214-o182-boot2-sframe-halt-serial.log` |
| #30 | 20 站样本首轮，百度→B站过渡打字中 | 0x4196F10 | `results/o214-sites-sample-sframe-halt-serial.log` |
| #31 | 20 站样本第二轮，t04 导航中 DNS 负缓存/prefetch churn | 0x4126F10 | `results/o214-sites-sample2-sframe-halt-serial.log` |
| #32 | 20 站样本第三轮，知乎子资源加载中 DNS 负缓存 churn | 0x415EF10 | `results/o214-sites-sample3-sframe-halt-serial.log` |

另有 o182 首轮 boot1 无声楔死（A5 首键后串口彻底静默，无任何 fault 行；证据 `results/o214-o182-boot1-wedge-serial.log`）。主验收轮 4、门禁六套、install 两阶段 halt 均为 0。

## 7. 已知边界

o214 自身：

- XHR timeout 只在异步路径强制；同步 XHR over https 是快速失败（`net_http_req_cb` 直接回 -1）。
- HSTS 升级只在异步 fetch/XHR 提交与重定向时做，同步 XHR 不做。
- SSE 流占 anet 唯一活动槽期间，其他 fetch/XHR 排队（o182 结构债）。
- 301/302/303 无条件转 GET（全代码库统一规则；规范细微差别：PUT/DELETE 在 301/302 上按规范应保留，留后续步骤处理）。
- https 连接复用未做（o207 留给 o214 的项，能力不足，如实记为已知差距）。
- multipart 流 body 在 307/308 时不可重发，按规范降级为失败并写明原因。
- “站点”取末两标签近似，无 PSL。
- Cookie Secure 过滤留 o216（现状 http 也会发 Secure cookie）。

沿用：o208 两项产品差距（异步加载后无输入不重绘、install.c sha512 非原子打印）；#16 调度器 fault 待内核 hunt；o174–o178 Type I 元素表错位口径 B 未定案；`file://` 绝对形式未修；o104 批 2 LTP 待裁定。

## 8. 环境备注

本轮共遇三次 VM 换代（约 05:15、06:12、09:13 UTC），每次均按既定模板恢复（清华源整行换源＋apt 补装＋还原源），恢复成功以独立核验为准（which＋pkg-config＋探针 60＋gotest＋EFI 哈希），RC 全 0；终版 EFI 哈希在三次换代中未变。构建不可字节复现，终版以源码状态＋尺寸＋本轮实测哈希为准。
