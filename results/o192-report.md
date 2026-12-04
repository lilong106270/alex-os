# o192 — MJPEG 播放器核心（收官报告）

- **日期**：2026-11-12
- **基线**：o190 修后构建 `c326eb5a…`（5,898,752 B）
- **终版构建**：`7888bbe21089e641cd211aeca5682aa2fc9ddfcb2b2c086a5d44004261add8c4`
  （5,915,648 B，+16,896 B vs 基线）
- **结论**：主验收 **37/37 PASS**，门禁六套全绿，install 验证 **17/17 PASS**，全轮零 halt。
  o192 收官。下一步 o193（媒体 API＋控件）。

## 1. 做了什么

`<video>` 原生播放（MJPEG over HTTP），全部落在浏览器与网络栈内：

| 改动 | 位置 | 内容 |
|---|---|---|
| `<video>` 注册 | `src/browser.c` | 解析器认 `video` 标签（不再走 `browser.c:6101` 的 skip_element 吞掉）；`do_video()` 取 src（相对 URL 经 `resolve_url` 解析）、调流引擎提交、手动注册 `els[]`（id/tag/cls/onclick/line0=line1=帧行、box=-1、link=-1、nat=1 存 src、st 经 `delta_init`）、建行槽（`linevid[]`，默认 320×240，宽/高属性经 `atoi_s`，上限 816×480，与 `do_image` 同款）。无 src / 无空闲 vid 槽 / 提交失败时回退为 `[video] ` 文本。`</video>` 关闭标签无害（video 非块级/非行内样式，关闭分支直接跳过）。 |
| 专用槽流引擎 | `src/net.c` | 仿 WS 引擎（o184/o188）：`net_tcp_slot_alloc()` 拿专用槽＋`media_tab[MED_MAX=2]`＋独立 `net_media_pump()` 挂 `browser_tick`。**不走 `fetch_binary` 同步取回、不占异步引擎的唯一活动槽**。TCP 用非阻塞手动 SYN（`tc.inuse/active/state=1`、iss、`tcp_send(TF_SYN)`，后查 `tc.state==2`，attempt_dl 重试 3 次），不用阻塞的 `net_tcp_conn_connect`。锁纪律 option B（锁永不跨等待持有）。 |
| multipart 边界解析器 | `src/net.c`（新写） | 全树原先只有 o186 的上传构造器，无响应解析器。边界可跨 TCP 段（先攒进 256 KiB sbuf 再解析）；帧缓冲上限 256 KiB，超限帧丢弃记账不崩；Content-Length 优先、无则以到下一边界为止；preamble 自动跳过；sbuf 满且无边界时 resync 计数。 |
| 逐帧解码＋显示 | `src/browser.c` | 复用 `img_decode`（img.c:676，JPEG baseline）；视频帧用自有常驻前后缓冲（bimgs 仅 10 槽且与静态图共用，不得挤占）；`browser_video_pump()` 在 `browser_tick` 内 `net_media_pump()` 之后，每拍至多解一帧（约 1.25 s，beat 线程）；解码全程持 `js_lock`（peek+decode+done：fbuf 是 net.c 所有，`layout()` 的 close_all 在同一锁下释放）；解完交换前后缓冲、置媒体脏位→`wm_redraw()`。`[VID] frame tag= seq= len= sha= ms=` 行（sha 为 px 字节 FNV-1a 32）。 |
| ended | `src/net.c` | 有限流以 FIN 判。FIN 到达时若无待解帧→直接印 `[VID] ended` 关记录；若有待解帧→进 DONE_HOLD，等浏览器 `frame_done` 后再印 ended 关记录；FIN 时 sbuf 剩不可解析尾巴→记 tail-drop 再关。JS 事件留 o193，本步以串口 `[VID] ended` 标记＋状态可查为准。 |
| 暂停/恢复 | `src/browser.c`＋`src/net.c` | C 侧 `net_media_pause`（暂停时泵跳过该记录，stall 时钟在恢复时刷新）；点击钩子在 `browser_click` 的 `[CLICK]` 打印之后、onclick 分发之前：命中 video 元素即切换暂停/恢复，印 `[VID] paused/resumed`，`wm_redraw()` 后 return。任务简报的验收清单不含暂停/恢复（仅评估稿 o192 行提及），本步已实现并实测，见 §2。 |
| reset 点 | `src/browser.c` | `net_media_close_all()` 在 `layout()` 开头（与 bimgs 释放同处），因为 `jsdom_begin_page()` 在 layout() 解析之后调用，放那里会杀掉刚提交的新流。每次重建页面先关流再解析、do_video 重新提交。resize 会重启流，属已知行为（与图片重取回同款）。 |
| 渲染 | `src/browser.c` | 行级帧面先行，新增与 `lineimg` 平行的 `linevid[]` 数组；渲染两遍（背景遍与绘制遍）都把 linevid 行与 lineimg 行同等处理（无背景、共用最近邻缩放绘制逻辑）；无帧时视频区涂黑。点击几何：`browser_click` 在行上有图时直接 return，但只看 lineimg，不看 linevid，故视频行点击可达；视频行 lineimg=-1。 |
| browser_tick 守卫 | `src/browser.c` | 早退条件加 `!net_media_pending()`；调用序为 net_async_pump → net_ws_pump → net_media_pump → browser_video_pump → jsdom_pump。 |

串口协议：`[VID] submit/open/reg/frame/dropped/resync/error/ended/paused/resumed`。

### o192-fix1（写 harness 时抓到的真 bug，已修）

原边界解析器等整个超限帧（300 KiB）到齐才跳过，但 sbuf 上限 256 KiB——
剩余字节永远进不来（Part B 在 sbuf 满时停搬），解析器永久等待、流停滞。
修法：增量跳过（`skip_left`/`skip_len`：到齐多少丢多少，余量后续拍继续丢；
跳完记 `dropped`＋印 `[VID] dropped` 行）。修后构建即终版 `7888bbe2…`；
签名槽随 `.rdata` +0x200 再移（见 §5）。此 bug 若无超限帧验收项（V4）本会漏网。

## 2. 主验收（run1，37/37 PASS）

测试站 `~/workspace/.scratch-o61/o192-site/server.py`（:19201，ThreadingHTTPServer）：
`/video.html`（有限 5 帧＋fetch/XHR 存活探针）、`/loop.html`（无限循环流）、
`/big.html`（300,000 字节超限帧＋随后一帧正常帧）、`/stream.mjpeg?frames=N&pace=MS`
（边界 `AlexOS-MJPEG-7f3a9c`；有限流结束设 `close_connection=True` 再返回，否则客机收不到 FIN）、
`/big.mjpeg`、`/api/echo`（"echo-ok"）、`/beacon`（beacon 走 `fetch()`，不用 `location.href`，
否则导航会杀掉视频流）。素材为 o150-site 的 5 帧 640×480 JPEG（约 17–18 KiB/帧）。
harness `tools/qemu_o192_test.py`（仿 o189 形态；RESULT.txt＋harness.log 双写；
beacon 按 test 名取最后一条；每轮请求日志先清空再跑）。

| 项 | 验收 | 实证（实读串口原文） |
|---|---|---|
| V1 逐帧解码 | 5 帧按序、像素逐字对 | `[VID] frame` seq 1–5，sha `EF1AE4EE/AF59AF6B/99215054/3501385B/156A4C7D`，与同代码宿主参照 vidfnv（同款 img.c 编译）逐字同；len 17915/17831/17790/17350/17218 与文件字节一致；`reg line=0 dw=320 dh=240`；`open boundary=AlexOS-MJPEG-7f3a9c` |
| V1 解码耗时 | — | 1250–1390 ms/帧（与 o160 实测 1257 ms 一致；TCG 下约 0.8 fps，本地只验管线、帧率数字无意义） |
| V2 播放中 fetch/XHR 不饿死 | 3 轮 beacon 全 pass | `FETCHALIVE`/`XHRALIVE` 各 3 次 `result=pass`（有限流、超限帧页、循环流各一轮） |
| V3 有限流 ended | ended frames=5 | `[VID] ended tag=00000000 frames=00000005`（boot1、boot2 各一次） |
| V4 超限帧 | 丢弃不崩、流继续、浏览器仍活 | `[VID] dropped tag=00000000 len=000493E0`（300000）；随后正常帧 seq=1 sha=EF1AE4EE 解出；`ended frames=00000001`；FETCHALIVE pass |
| V5 暂停/恢复 | 暂停 6 秒零新帧、恢复后续出帧 | `[VID] paused` 后帧数 7→7 不变；`[VID] resumed` 后继续出帧；无限流共解出 62+ 帧、按序循环无错（seq 1–0x3E，sha 循环与参照一致） |
| boot2 复跑 | 同盘复跑有限流 | 5 帧逐字对＋ended frames=5 |
| 零 [VID] error | 0 行 | boot1 串口 `[VID] error` 0 行 |
| mon 失败 | 0 | 两 boot `mon cmd failures: 0` |

- **PIL 不是逐字对基准（已实证）**：帧01 客机解码 vs PIL：307,200 像素中 64,649 个不同（21%），
  最大绝对差 3，均值 0.0703/通道——整数 IDCT 舍入。验收谓词以 vidfnv 同代码哈希为准；
  PIL 哈希（01 `0x8fe845f9`、05 `0x1d241af2`、10 `0x614d0443`、15 `0xb19a1f8c`、20 `0xfacf04f0`）
  只作"同一张图"的旁证。
- **预测的 double-submit 未出现**：首个页面会因首拍 render 的 `last_cols` 变化多调一次 `layout()`，
  预测首个视频页会 double-submit（close 后重提）；实测每页恰一次 submit、恰 5 帧——
  extra layout() 发生在起始页加载时（last_cols 已定），导航到 /video.html 时不再触发。
  harness 按"最后 5 帧"计分，两种情形都成立。
- run1 证据：`results/o192-run1-serial-boot1.log`、`o192-run1-serial-boot2.log`、
  `o192-run1-harness.log`、`RESULT: 37/37 PASS`（状态目录 `o192-run1-state`，
  大盘镜像与 ext2root-* 已按纪律清掉，留 serial.log＋harness.log＋RESULT.txt＋requests 日志）。

## 3. 门禁六套（run-chain，6/6 全绿）

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

链日志 `o192-gates-state/chain.log`，6 枚 `.pass` 已核对；链内无 VM 换代恢复行。
（`CHAIN_EXTRA_TOOLS="go rustc"`。）

## 4. halt 扫描与 [STK] 水位

两 boot 串口（run1）逐项 grep，8 个模式全 0：
`park-offstack`、`bad-faddr`、`[SFRAME]`、`cross-idle`、`cur-mismatch`、
`halting`、`[FAULT]`、`cpu_index-miss`——**全轮零 halt**，同族 halt 仍为 13 例未新增。

| boot | tid1 | tid2（解码线程） | tid3 |
|---|---|---|---|
| boot1 | 0xd990（55.6 KiB） | **0x106b0（67.2 KiB）** | 0x1048 |
| boot2 | 0x5d78（23.9 KiB） | 0x708（1.8 KiB） | 0xf88 |

均 < 192 KiB 上限。注：`[STK]` 行打在 `jsdom_begin_page` 时，boot2 的低 tid2 水位
只因快照早于解码，不作回归判据；以 boot1 为准。harness 的 HALT_RES 列表漏了
`cpu_index-miss` 与 `[FAULT]` 两项（已手工补查，全 0）——harness 小债，见 §6。

## 5. install 验证（o177 套件，17/17 PASS）

签名槽偏移按铁律重推导过两轮（link map＋marker 字节搜索＋节头换算三法一致）：
o192 布局 +0x4000（CABND 0x5a0890 / FONT 0x5a0910）→ o192-fix1 后 `.rdata` +0x200
（CABND **0x5a0a90** / FONT **0x5a0b10**；RVA 不变 0x5a2090/0x5a2110，变的是 `.data` raw 指针）。
`src/cabnd.h` 已更新；终版 EFI marker 搜索复核一致。

install 套件 17/17：`install PASS`、`cabnd sig ok`、`font sig ok`、
`cabnd seeded sha512 == host bundle`、`font seeded sha512 == host font`、
`runtime cjk loaded from seeded /FONT`，两 boot 均 `no fault lines`。
证据：`results/o192-install-harness.log`、`o192-install-serial.log`、
`o192-install-serial-PB.log`（o190 的旧 state 已移至 `o190-install-state-archive` 保留）。

**宿主 CA 束变化（环境，非回归）**：`cabnd.build_bundle()` 读
`/etc/ssl/certs/ca-certificates.crt`；o190 世代的宿主束 sha512 为
`a679892c…`，本 VM 世代为 `34275b01…`（121 公共根＋3 测试根，131,407 B，重复构建确定性已验）。
播种的 /CA.BND 与**当前**宿主束一致，install 校验自洽；跨世代 sha 不同只因 VM 换代后系统根证书库变了。

## 6. 遗留 / 已知边界 / harness 债

- **帧率**：TCG 下 JPEG 单帧 1.25–1.39 s（约 0.8 fps）。本地只验管线，帧率数字无意义；
  NAS 实机帧率仍属环境依赖项（NAS 线搁置，不在本段做）。H.264 等软解明确不做。
- **JS 事件留 o193**：本步 ended 只有串口 `[VID] ended`＋状态可查，无 `ended`/`play`/`pause` JS 事件；
  媒体 API（`video.play()`/`pause()`/`currentTime` 等）与控件留 o193。
- **resize 重启流**：`layout()` 开头的 `close_all` 会让 resize 后视频重新提交（与图片重取回同款）。
- **多视频同页未测**：`MED_MAX=2` 槽位已留，单页单视频已验；两视频同页未跑过。
- **无 screendump 像素断言**：virtio-gpu 套件 screendump 拍的是 std VGA 不是 scanout；
  像素逐字对以串口 `[VID] frame` sha 为准（vidfnv 同代码参照）。
- **harness 债**：`qemu_o192_test.py` 的 HALT_RES 漏 `cpu_index-miss`、`[FAULT]`（本轮手工补查全 0）；
  下轮补进列表。另外 `pkill -f` 自匹配教训：探活 server 的 `pkill -f 'o192-site/server.py'`
  把自己的 exec shell 一并杀了（模式串出现在自己命令行里）——以后只按 pid 杀（`kill $(cat pid)`），
  或用端口检查确认。
- o189 已知边界（Vary、IDB Blob/多 store、WS 二进制限 0x01–0x7F、上传约 2.8 KB/s、
  o188 并行握手疑似串行化等）与 o187 两起静默冻结（未定案）保持不变，本步未动。

## 7. 文件清单

- 报告：`~/workspace/longos-419/results/o192-report.md`（本文件）
- 代码：`src/browser.c`（do_video/linevid/渲染/点击/暂停钩子/tick 泵）、
  `src/net.c`（media_tab/流引擎/边界解析器/o192-fix1 增量跳过）、
  `src/cabnd.h`（CABND_SIG_OFF 0x005a0a90 / FONT_SIG_OFF 0x005a0b10）
- 测试站：`~/workspace/.scratch-o61/o192-site/server.py`（:19201）
- harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o192_test.py`
- 检查点：`~/workspace/.scratch-o61/o192/checkpoint.md`
- 补丁脚本：`~/workspace/.scratch-o61/o192/patch_net_media.py`、
  `patch_browser_video.py`、`patch_net_fix1.py`、`derive_sig_off.py`、
  `vid_fnv_main.c`、`vidfnv`
- 证据：`results/o192-run1-serial-boot1.log`、`o192-run1-serial-boot2.log`、
  `o192-run1-harness.log`、`o192-install-harness.log`、`o192-install-serial.log`、
  `o192-install-serial-PB.log`
