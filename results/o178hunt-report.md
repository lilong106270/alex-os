# o178hunt 报告：页面加载竞态排查（2026-11-09）

## 0. 结论总览

o178 报告 §9 的间歇性页面加载异常分两型，本 hunt 将两型拆开裁决：

- **Type II（空布局：字节满、rules≈0、盒≈2）——已定案、已修复、已验证。** 根因在 fetch 层，不在 layout/parse：传输层 0 字节失败时，`fetch_once` 的守卫对 `got=-1` 恒假，且 `g_http_status` 残留上一请求的 200，于是 0 字节文档以“200 成功”进入 layout，布局正确地对空文档产出 rules 0、boxes 1。修复为 4 处小改（`got<0` 即失败＋请求入口复位上次状态＋每跳 3 次重试＋POST 同款守卫），修复后 4 轮验证（o178 验收 ×3、20 站 ×1）共吸收 5 次传输故障、空布局 0 例，o178 验收 97/97 ×3。
- **Type I（元素表残留/错位：字节完整但 rules/盒数坍缩）——机制已收窄到传输接收路径，按 o174 口径 B 报告，未定案到单次交错，不阻塞 o179。** 本 hunt 在 20 站轮新获 3 例同族证据（t07/t14/t15），均指向“交付字节本身已损坏、layout 忠实渲染了损坏”；layout/parse 本身的嫌疑已被仪表排除。run4 fam 的元素重排本 hunt 未复现，仍悬。

终版构建（干净修复，不含仪表）：`b61fcce090248724dce4e0559394c270bde36b299657a19cde854a7de9368fe8`（5,682,688 B）。

## 1. 构建与轮次总表

| 构建 | sha256（前 8 位） | 大小 | 说明 |
|---|---|---|---|
| o178 基线 | `0613491e…` | 5,682,688 B | 任务给定的基线构建，实跑 EFI 已核对 |
| 仪表版 | `4dcb718e…` | 5,685,248 B | 仅加 `[HUNT]` 诊断打印，无行为变更 |
| 修复＋仪表 | `e26b6850…` | 5,685,248 B | 修复＋仪表，用于验证修复行为 |
| 终版干净修复 | `b61fcce0…` | 5,682,688 B | 仪表已剥离，仅 4 处修复（§4 diff 核对） |

| 轮次 | 构建 | harness | 结果 | 异常 |
|---|---|---|---|---|
| run-h1 | 基线 | o178 验收 | **97/97 PASS** | 0 |
| run-h2 | 仪表 | o178 验收 | **97/97 PASS** | Type II ×1（weight 首载） |
| run-h3 | 仪表 | o178 验收 | **96/97 PASS** | Type II ×3（weight 首载、cs 首载、mix 二载 click 导航） |
| run-h4 | 修复＋仪表 | o178 验收 | — | 被 VM 换代杀掉（桌面解锁后，见 §6） |
| run-h4b | 修复＋仪表 | o178 验收 | **97/97 PASS** | 传输故障 ×1 被重试吸收（italic） |
| run-h5 | 修复＋仪表 | o178 验收 | **97/97 PASS** | 传输故障 ×1 被重试吸收 |
| run-sites | 修复＋仪表 | 20 站 | **A5/B14/C1** | 故障吸收 ×2（t03、t12）；Type I 新证 t07/t14/t15；尾丢 t01/t04；t19 超时 C |
| run-h6 | 干净修复 | o178 验收 | **97/97 PASS** | 传输故障 ×1 被重试吸收 |

故障串口已存档：`results/o178hunt-run-h2-serial.log`、`results/o178hunt-run-h3-serial.log`、`results/o178hunt-sites-serial.log`。检查点与补丁脚本：`~/workspace/.scratch-o61/o178hunt/`（`checkpoint.md`、`hunt_patch.py`、`fix_patch.py`、原文件备份 `browser.c.orig`/`jsdom.c.orig`/`net.c.orig`）。

## 2. Type II 定案：0 字节“成功”取回

### 2.1 复现证据（run-h2 weight 首载，run-h3 三例逐字节同型）

run-h2 weight.html 首载（`o178hunt-run-h2-serial.log`）：

```
[BROWSE] open http://10.0.2.2:18096/weight.html
[NET] http host 10.0.2.2 -> 10.0.2.2
[NET] cookie send host=10.0.2.2 path=/weight.html n=00000000 cl=00000000
[NET] http 000 bytes=0
[BROWSE] status 000000C8 bytes=00000000
[HUNT] fetch done pagelen=00000000 sink_calls=00000000
[HUNT] layout enter gen=00000004 depth=00000000 tid=00000001 in_load=00000001 pagelen=00000000 slen=00000000 style_at=FFFFFFFF body_at=FFFFFFFF head=""
[CSS] rules 00000000 pool 00000000
[HUNT] prescan hits=00000000
[LAYOUT] ms=00000000 boxes=00000001
[HUNT] layout exit gen=00000005 depth=00000000 tid=00000001 nels=00000000 nboxes=00000001 nrules=00000000 nposq=00000000 nscripts=00000000
```

重载即正常（200/794 B、rules 9、boxes 21）。run-h3 同型三例：weight 首载、cs 首载、mix 二载（click 导航）；其中 mix 二载未被 harness 重试掩盖，扣 1 分（`FAIL navigated page is mix.html (bytes>0)`），证明 Type II 是用户可见故障（点链接落空白页），不只是测试抖动。

### 2.2 根因链（源码逐项确认）

1. **传输层 0 字节失败是快失败**：`net_http_req_cb`（`src/net.c:1419`）连接成功后发请求；对端 RST/FIN 无数据时，`net.c:640`（`TF_RST` 置 `fin_got=true`）使 drain 循环立即退出，`d.code` 保持 `"000"`、`d.delivered=0`，`result = (d.headers_done && !d.bad) ? delivered : -1` 得 **-1**（无头可解）。
2. **状态是陈旧的**：`g_http_status` 只在收头时赋值（`net.c:1250` HTTPS 路径、`net.c:1377` `http_drain`），0 字节响应时保持**上一请求的值**（weight 案为 fam.html 的 200）。
3. **守卫对负值恒假**：`fetch_once`（`src/browser.c:195`）：
   ```c
   long got = net_http_get_cb(url, page_sink, 0);
   *status = net_http_last_status();
   if (!got && *status == 0) return false;
   return true;
   ```
   `got=-1` 时 `!got` 为假，守卫永不触发，返回 true；`fetch_url` 随即 `pagelen = sink_off = 0`，`layout()` 对空文档正确产出 rules 0、boxes 1。`fetch_url_post` 是同款守卫漏洞。
4. **layout/parse 无辜**：`[HUNT]` 轨迹显示该载 depth=0、tid=1、in_load=1、pagelen=slen=0、doc 头为空——layout 看到的就是空文档；`css_prescan` 对空文档得 0 规则是正确的。`fetch_url` 本来无重试，全靠 harness 的导航重试掩盖。

对照：JS `fetch()`（`src/jsdom.c`，`got<0` 即 reject）与 store 安装器（`src/store.c`，`n<=0` 即失败）都已正确处理负值，只有浏览器 fetch 路径有此洞。`g_http_status` 的陈旧性还解释了 o178 轮 run4 click 首载与 20 站 t14 的 `[NET] http 000`。

触发源（传输层瞬时故障，产品层之下）：0 字节失败来自 slirp 边界的瞬时 RST/无数据，单线程 `TCPServer` 顺序服务、无并发碰撞可能；确切触发点在产品层之下，不再深究——产品应容忍瞬时取回失败（与 `net_http_req_cb` 内建的 3 次连接重试同一口径）。

## 3. 仪表（`[HUNT]`，只加诊断、不改行为）

补丁 `hunt_patch.py`（17 处，全部 assert 图案命中；原文件备份在 hunt 目录）：layout 进/出（tid、重入深度、`in_load`、`pagelen`/`slen`、`<style>`/`<body>` 偏移、doc 头 24 字节、`nels`/`nboxes`/`nrules`/`nposq`/`nscripts`）、fetch 的 sink 调用计数、navigate/tick/render/script 四处 layout 调用点、`js_lock` 窃锁分支、`pos_defer` 触发、`css_prescan` 的 hits 数。诊断用全局量均显式 `=0` 初始化（落 `.data`，不受 `.bss` 不清零影响）。

仪表轮全量结论（run-h2/h3/h4b/h5/sites）：**零 `LAYOUT CONCURRENT`、零 `js_lock STEAL`、零跨线程 layout**——全部 layout 在 tid 1（shell 线程），唯一 tid 2 的 layout 是 cs 400ms 定时器触发的合法 beacon 导航（2 字节 `ok` 体、boxes 1）；`pos_defer` 仅在 20 站真实定位页面触发 7 次（合法）；`tick act` 仅在定时器待发时触发。beat 线程在加载中途重绘/冲状态的嫌疑被排除；`js_lock` 窃锁只针对死主（state 0 空闲/2 僵尸），阻塞收包的 shell 线程为 state 1/3，不会被偷；定时器每页 `jsdom_reset` 清零，无跨页残留；`page`/`convbuf`/`imgfetch`/`css_pool` 各自独立静态缓冲，无重叠。

## 4. 修复（最小，4 处）

补丁 `fix_patch.py`，diff 与基线逐项核对（`browser.c` 3 处、`net.c` 1 处、`jsdom.c` 与基线一致）：

1. `src/net.c` `net_http_req_cb` 入口：`g_http_status = 0; g_http_location[0] = 0; g_http_charset[0] = 0;`——失败的请求永不再报上一请求的状态（纵深防御，使 `net_http_last_status()` 对全部调用方诚实）。
2. `src/browser.c` `fetch_once`（HTTP）：`if (got < 0) return false;`——传输失败或头未到达即失败（与 jsdom fetch/store 安装器同口径）。
3. `src/browser.c` `fetch_url`：每跳至多 3 次重试（失败打 `[BROWSE] fetch retry N`），瞬时故障在同一导航内吸收，不落用户可见的错误页。
4. `src/browser.c` `fetch_url_post`：`if (got < 0) return false;`，**不重试**（POST 非幂等）。

未动：`http_drain` 的中途截断（有头、体不全时以 `delivered>=0` 当成功返回；未观测到，见 §7）、二进制取回（`bin_sink` 处同款陈旧状态模式，但只退化为“无图”，未动）。

修复验证实例（run-h4b italic.html，同一导航内完成，仅一个 `[BROWSE] open`）：

```
[NET] http 000 bytes=0
[BROWSE] fetch retry 00000000
[NET] http 200 bytes=610
[BROWSE] status 000000C8 bytes=00000262
[HUNT] layout enter ... pagelen=00000262 ... style_at=0000000C head="<html><head><style>.#a{f"
[CSS] rules 00000007 pool 000000CC
```

修复后累计：o178 验收 3 轮 **97/97 ×3**、故障吸收 3 次、空布局 **0**；20 站轮故障吸收 2 次（t03、t12）。修复前 3 轮空布局 4 例（h1 0、h2 1、h3 3，其中 h3 扣 1 分）。

## 5. Type I 逐例复核

### 5.1 o178 原始 7 例的归属

| 原始例 | 本 hunt 裁决 |
|---|---|
| run4 fam（字节完整、rules 0、[EL] 乱序、双 body） | **未复现**（本 hunt 6 轮 o178 验收 fam 均正常：rules 17/boxes 37）。机制见 §5.3，仍悬 |
| run5 cs（200/1204 B、rules 0、boxes 1） | **Type II**：run-h3 cs 首载同型复现（`http 000`、sink_calls 0、空文档进 layout） |
| run4 click 首载（rules 0、boxes 1） | **Type II**：run-h3 mix 二载（click 导航）同型复现，且扣分 |
| 20 站 t02（同 URL 两次加载一正常一空） | **Type II 为主**：本轮 t03/t12 的 `http 000` 被重试吸收；另 t02 槽位复载 t01 是 harness 打字 artifact（o178 轮同款，与浏览器无关） |
| 20 站 t07/t11/t19（字节满、rules/盒坍缩） | **Type I 族**：t07 在本轮同族复现（见 §5.2）；t11 本轮正常（107 盒）；t19 本轮为布局超时 artifact（353,350ms 后 810 盒，见 §5.4） |
| 20 站 t18 候选（盒 305→1） | **未复现**：本轮 305 盒正常 |

### 5.2 本 hunt 新获的 Type I 同族证据（20 站轮，修复＋仪表构建）

三例均有 `[HUNT]` 轨迹证明损坏在交付字节、不在 layout 逻辑（全部 layout 均为 tid 1、depth 0、in_load 1、无并发/窃锁）：

- **t07 qq.com（流错位＋误判响应头）**：`[NET] http  ht bytes=126762`、`[BROWSE] status FFFFFC34`（-972）、pagelen 126,762（= 文件 126,610 + 152）、slen 3,032、doc 以 `<head>` 开头、nels 1、boxes 2。-972 恰为 `(' '-48)*100 + ('h'-48)*10 + ('t'-48)`——即 `<!DOCTYPE html>` 第 9–11 字节（`" ht"`）被当成状态码：响应头段丢失，drain 把 HTML 当头解析（`\n\n` 回退命中 35 字节处），误置 `body_off`，其后重传的头段又以体字节追加。镜像本身为正常 HTML（非 gzip）。
- **t14 youtube.com（同长异质）**：966,039 字节分毫不差、slen 572,898（文件本身无 NUL）、`<style>`（777,374）/`<body>`（783,075）因 NUL 截断不可见、2 盒。交付流中段凭空多出 NUL 字节。
- **t15 wikipedia.org（同长异质＋解析坍缩）**：122,421 字节分毫不差、slen 全等、style/body 偏移全对，但 rules **265 vs o178 轮 274**（pool 57,884 vs 57,869；该页 css_links=0，规则全来自内联 `<style>`，故规则数差即内容差）、nels=1、boxes 2。同一字节数、不同内容——同长拼接的直接证据；nels=1 与“`<head>` 内某 `<script>` 终结符被改写、`skip_element` 直奔 EOF、`<body>` 永不解析”一致（与 §5.3 机制吻合，未逐字节证实）。

另两例尾部丢失（同轮）：t01 首载 delivered 730,302 vs pagelen 730,113（差 189，重载 48 次 sink 调用后全量）；t04 delivered 28,587 vs pagelen 27,147（差 1,440；该镜像本身为 gzip 体，布局 1 盒属实）。

### 5.3 Type I 机制收窄（口径 B：证据级，未定案到单次交错）

**已证实的事实（代码＋日志）：**

1. 接收路径无锁：`net_poll()`→`handle_packet()`→`net_tcp_input()`→`tcp_input_body()`→`tcp_rxbuf` 全程无自旋锁；`lx_net_lock()` 只管 LX 槽位（slots 1..7），不管 legacy slot 0 的 HTTP 路径。`net_poll()` 可被任何线程调用——`src/process.c` 的 LX 系统调用等待循环（pipe/upair/socket 等）每约 10ms 调一次；`tc_cur` 是无锁共享全局（槽位切换时改写）。
2. drain 的三步非原子：`http_drain` 非 chunked 分支内，`sink()`、`d->delivered += tcp_rxlen`、`rx_consume(tcp_rxlen)` 三次读取 `tcp_rxlen`，中途若有他线程 `net_poll` 追加字节，则多计、丢尾——与 t01/t04 的“delivered == 文件大小、pagelen 少 189/1440”逐字吻合（追加发生在 sink 之后、consume 之前时，新到字节被计入 delivered 却被 `rx_consume` 连同旧字节一起移走、永不交付）。
3. `rx_consume` 的膜移位与并发追加交错可同长拼接：移位循环每次迭代重读 `tcp_rxlen`，追加若落在已移位区之后，会把新段字节写到错误偏移（早 n 位），同时丢弃被覆盖的原字节——总长不变、内容被替换/复制，与 t14/t15 的同长异质、t15 的规则数差、fam 的元素重排同型。
4. 头解析无校验：`http_drain` 接受任意字节当状态码（t07 的 `" ht"`→-972），`\r\n\r\n` 找不到时回退 `\n\n`；接收侧不验 TCP/IP 校验和（`tcp_checksum` 只用于发送），不做乱序缓存（乱序段直接丢弃重传），`Content-Length` 与 delivered 从不比对。
5. layout/parse 已排除：同一字节在 o178 轮产出 105 个 `[EL]`（t15），本轮只 1 个；全部异常 layout 均为单线程 depth 0、无并发、无窃锁、无 `pos_defer` 异常；`parse_content` 是纯前向扫描，乱序 `[EL]` 只能来自文档字节本身乱序。

**未证实、不写为根因：** 每例精确的交错时序（哪一线程的哪次 `net_poll`、在哪一步打断）、t07/t14 的 NUL 字节的确切来源、fam 重排的具体拼接点。定案需后续取证（§7）。

### 5.4 非异常项（已定性，勿再查）

- t04 的 1 盒：镜像本身是 gzip 体（`\x1f\x8b\x08`），浏览器正确地对非 HTML 体布局——镜像 artifact。
- t19 的 C 级：页面本身正常（541,175 字节全量取回，布局 353,350ms 后 810 盒，经 t20 槽位复载显现）；C 级只因 harness 每导航 150 秒预算 ×2 不及 TCG 下的超长布局——预算 artifact。
- t02 槽位复载 t01：harness 地址栏打字偶发未换 URL（o178 轮同款），与浏览器无关。
- 20 站其余 B 级：多为小镜像/JS 壳/重度降级（t03 548 字节、t13 107 字节等），与本案无关。
- run4 fam 仍是 Type I 唯一未复现的旗舰例；t18 候选未复现。

## 6. 过程备注

- run-h4 在桌面解锁后被 VM 换代杀掉（QEMU 与 harness 同失、会话失联，串口停在 `[WM] focus term`）。恢复按既定流程：`recover.sh`（RECOVERY-DONE，工具链＋OVMF 回来）；dev 库补装撞上 `libzstd1 +hatch1` 版本钉（`libzstd-dev` 要求 `=1.5.5+dfsg2-2build1.1`），以 `--allow-downgrades` 降回仓库版后装齐（gtk 3.24.41、pixbuf 2.42.10、Qt6 6.4.2、xkbcommon 1.6.0，源已还原）；`rebuild-probes.sh` PROBES-OK，p174bin/p175bin/p174ibin/p175svcbin 手工补编；修复构建 EFI 在 `~/workspace` 完好、sha256 一致，无需重编。换代教训：下次换代后 dev 库仍须同样处理（钉子在 cell 镜像的 `+hatch1` 后缀上）。
- 20 站轮耗时约 36 分钟（含 t19 的 300 秒预算等待与 t20 槽位的 353 秒布局）。

## 7. 后续建议（供 o179 队列，不阻塞 o179）

Type I 的定案取证与加固，按性价比排序：

1. **流校验和仪表（取证，首选）**：`fetch_once` 返回时对 `page[]` 计 SHA-256（或每 64KB 一段的滚动校验），与镜像文件的离线哈希比对——一次即可把“交付字节损坏”从推断变为逐字节定案，并定位损坏偏移（头/中/尾）。
2. **接收路径加锁（加固）**：`net_poll`/`tcp_input_body`/`http_drain` 的 `tcp_rxbuf` 临界区加叶子自旋锁（仿 `serial.c` 的做法），或把 drain 改为单线程收包；验证口径为 20 站 ×2 零损坏（本 hunt 该轮损坏率约 3/20 站）。
3. **头解析校验（加固，小）**：`http_drain` 拒绝非 `"HTTP/"` 开头的响应行（t07 类错位头即转为取回失败，走已有重试）；`Content-Length` 与 delivered 比对，不足即失败重试（堵中途截断洞）。
4. **接收校验和（加固）**：RX 路径验 TCP 校验和，损坏段丢弃走重传（现只发侧计算）。
5. **run4 fam 的复现**：fam 页本身很小（1,577 B），重排需特定拼接；20 站轮是更好的 Type I 复现器（本 hunt 3/20 站），后续 hunt 优先跑 20 站而非 o178 验收。

## 附录：证据文件

- `results/o178hunt-run-h2-serial.log`（89,007 B）：Type II 首现（weight 首载）。
- `results/o178hunt-run-h3-serial.log`（91,833 B）：Type II ×3、96/97。
- `results/o178hunt-sites-serial.log`（250,885 B）：20 站轮（t07/t14/t15 损坏、t01/t04 尾丢、故障吸收 ×2、t19 超时）。
- `results/o178-report.md` §9、`results/o178-run4-fam-anomaly-serial.log`、`results/o178-run5-cs-anomaly-serial.log`、`results/o178-sites-serial.log`：原始 7 例。
- 检查点：`~/workspace/.scratch-o61/o178hunt/checkpoint.md`；补丁：`hunt_patch.py`、`fix_patch.py`。
