# o193 — 媒体元素 API＋控件（收官报告）

- **日期**：2026-11-12
- **基线**：o192 终版构建 `7888bbe21089e641cd211aeca5682aa2fc9ddfcb2b2c086a5d44004261add8c4`
  （5,915,648 B）
- **终版构建**：`5c136a86783c30990baa5cf73cd65083dd2a5a43e298c0c8274d7ccb4c1cb510`
  （5,931,008 B，+15,360 B vs 基线）
- **结论**：主验收 **43/43 PASS**，门禁六套全绿，install 验证 **17/17 PASS**，全轮零 halt。
  o193 收官。下一步 o194（`<audio>` WAV PCM）。

## 1. 做了什么

JS 媒体 API＋`<video controls>` 控件，全部落在浏览器（jsdom）与网络栈（media 引擎）内，
复用 o192 的流引擎与暂停钩子：

| 改动 | 位置 | 内容 |
|---|---|---|
| 媒体事件队列 | `src/net.c` | `med_evq[MED_EVQ_N=8]` 环形队列（满则覆盖最旧）；类型 PLAY=1/PAUSE=2/ENDED=3/ERROR=4。入队点：`net_media_pause`（仅状态翻转时）、`med_end_from_c`（ENDED）、`med_abort_from_c` 与 `med_fail_locked`（ERROR）。入队/出队操作内部取 `js_lock`（递归安全）。新增 `net_media_take_event` / `net_media_events_pending` / `net_media_close_tag`；`close_all` 时清空队列。 |
| vid 记录扩展 | `src/browser.c` | `vid_t` 加 `ended/error/controls/ctl_line/ctl_drawn/url[512]`；`linectl[MAXL]`（控制行→vid 槽）。 |
| 控件渲染 | `src/browser.c` | `do_video` 读 `controls` 属性，帧行后加 24px 控制行，`els[].line1` 扩到控制行，印 `[VID] controls`；渲染第二遍画控制条：按钮 rect（40px，播 `">"`／停 `"||"`）＋进度轨（ended 满格，否则 `(seq%10+1)/10` 循环 activity 填充＝indeterminate，**不画假总时长**）＋文字 `"f N"`／`"f N/N ended"`；首次绘制印 `[VID] ctl-draw`。 |
| 控件点击 | `src/browser.c` | 控制行上按钮区（px<48）切换暂停/恢复；进度轨点击吞掉不 seek；帧行点击沿用 o192 切换。`vid_set_paused()` 统管翻转＋`[VID] paused/resumed`＋`net_media_pause`；ended 时切换改为重播。 |
| JS 媒体 API | `src/jsdom.c` | `handler_t` 加 `evtype`（0 click/1 play/2 pause/3 ended/4 error）；kind 2..5 为 `onplay/onpause/onended/onerror` 属性（同 kind 替换）；`addEventListener` 接 play/pause/ended/error；`removeEventListener` 按类型匹配；`jsdom_on_click` 只触发 click 类 handler。新增 `jsdom_fire_media`＋`vid_pump_settle`（`jsdom_pump` 内 `ws_pump_settle` 之后），ENDED/ERROR 先 `browser_vid_note_*` 再触发 handler（handler 读 `video.ended` 见新值）。el 原型加 media 属性/方法：`paused/ended/currentTime/duration/readyState/videoWidth/videoHeight/src/controls/onplay/onpause/onended/onerror/play()/pause()`；非 video 元素 `play()/pause()` 抛 TypeError，其余读中性默认值。`el.click()` 在 video 上先 toggle 再分发 onclick。 |
| 媒体事件泵 | `src/browser.c`＋`src/jsdom.c` | `browser_tick` 早退守卫加 `!net_media_events_pending()`（否则 ended 后无待办、beat 不进 pump、事件永不排出）。事件经 `net_media_take_event` 由 `vid_pump_settle` 在 `jsdom_pump` 内排出。 |
| 导出接口 | `src/browser.c` | `browser_vid_by_el/get/play/pause/toggle/replay/set_src/elidx_by_tag/note_ended/note_error/url`。 |

口径（验收确认，见 §2）：`currentTime`/`duration` 为名义秒（解码帧数×1.0 s，TCG 估计值，
非时钟）；`duration` 有限流 ended 后为 `seq×1.0`、之前为 NaN（运行时 0.0/0.0 造 NaN，
无 math.h）；`readyState` 0 无流／1 已开无帧／2 有首帧／4 ≥2 帧或 ended；`videoWidth/Height`
为解码帧内禀尺寸（640×480）；`currentTime=0` 重播、其他值抛 RangeError（seek 不支持）；
`volume`/`muted` 不做（无音频后端）；`controls` 的 JS setter 为 no-op（仅 HTML 属性生效）；
初始自动播放不发 play 事件（流在 `do_video` 提交时即开始，无 JS `play()` 调用）；
`timeupdate` 事件未实现；resize 重启流；多视频同页未测。

串口协议（o192 基础＋新增）：`[VID] submit/open/reg/frame/dropped/resync/error/ended/paused/resumed/controls/ctl-draw/replay/src`。

### o193-fix2 / fix2r / fix3 / fix4（验收中抓到的真 bug，均已修）

| 编号 | 现象 | 根因 | 修法 |
|---|---|---|---|
| fix2（初版） | 暂停→恢复后只来 1 帧、90s 内无新帧→`[VID] error stalled` | 媒体泵 STREAM 相从 tcp_rxbuf 拷到 sbuf 后调 `ws_consume_slot` 只挪内存、不发 ACK；`tcp_send` 通告窗口写死 8192；消费后窗口重开无人告知对端，QEMU slirp 不发 persist 探针→零窗口死锁直至 6s stall 检测掐断 | STREAM 相拷贝后 `tc_cur` 仍为本槽时 `tcp_send(TF_ACK,0,0)`（与 anet 异步 drain 的 ca!=cb 发 ACK、同步路径 line 2901 同款口径；`net_rx_lock` 是递归锁，Part B 持锁调 `tcp_send` 安全） |
| fix2r（修正） | fix2 的 ACK 发了但对端仍不续发：恢复后只流约 16KB（恰 rxbuf 容量）即断 | 窗口被**未确认的丢弃字节**（rxbuf 满时 dropped 的约 8KB，`rcv_nxt` 未推进）卡死，而非通告值；消费后发的 ACK 其 ack=rcv_nxt 早已被确认过，`snd_una` 不动、可用窗口仍为 0；slirp 不发 persist 探针、也不向零窗口重传 | 暂停期继续排空 socket（Part B STREAM 相，paused 记录仍消费 rxbuf 全部字节并丢弃＋发 ACK，保窗口、保 rcv_nxt 推进）＋恢复时清 sbuf（`net_media_pause` 由 pause→false 时 `sbuf_len=skip_left=skip_len=0`，丢弃暂停期已断裂的部分帧，解析器在下一 boundary 重同步） |
| fix3 | 首流 FIN 到时 sbuf 里还剩 2 帧未解，DONE_HOLD 只补一帧即结束、其余丢弃（run3 首流 ended frames=3） | `med_parse_stream` 每拍只取一帧，`frame_done` 的 DONE_HOLD 分支取完即 end | `frame_done` 的 DONE_HOLD 分支若 `sbuf_len>0` 则回 STREAM 相继续解析，仅 sbuf 空时 end（部分尾由 Part C 现有 tail-drop 路径收） |
| fix4 | fix3 后首流仍丢 frame10（run4 首流 01,05,15,20 缺 10，ended 4 帧 tail-drop） | fix2r 暂停期**丢弃** socket 字节，暂停期间到达的帧丢失、恢复后从直播边缘续播 | 暂停期改为**缓存**：Part C 本就跳过 paused 记录（不解码），Part B 暂停分支照搬直播 STREAM 路径拷 rxbuf→sbuf（256 KiB 上限、满了背压）；恢复后按序解析，流尽才 end（fix3）。fix2r 的恢复清 sbuf 随之删除（缓存完整，清掉反而丢帧） |

另记：WS 泵两处 consume（net.c:4347/4394）与媒体泵同病（消费不发 ACK），属 o184/o188
范围，本步只记账不碰。TCP 通告窗口写死 8 KiB（o157b）仍为已知局限。

### 测试侧修正（非产品）

- **beacon 请求行裸空格**：beacon 的 result 含空格→请求行含裸空格→服务端
  BaseHTTPRequestHandler 400→无 BEACON 行。修法：页面 `b()` 内 `result.replace(/ /g,'_')`，
  harness 正则同步改 `_` 形。
- **QuickJS 布尔小写**：harness 比对 `"True"/"False"`，而 QuickJS 布尔转字符串是小写
  `true/false`。修法：harness 改小写口径。
- **`wait_beacon` 竞态**：首个新 beacon 到达即返回，并非等 DONE——run2 的 A 项检查跑在了
  驱动中途（返回 state0 时视频还在第 3 帧）。修法：`wait_beacon` 加 `want` 参数；
  MEDAPI 等 `result=DONE`（超时 900s）、MEDCTL 等 `controls=true`（60s）、
  MEDERR 等 `error-ok`（60s）。
- **beacon 排队丢包**：anet 单活动槽＋keep-alive 作业只靠 6s（客机 tick）stall 规则完成，
  客机 tick 爬行时单枚 beacon 可占槽约 120s 墙钟；驱动每 500ms 发一枚，4 深队列满即
  静默 reject（fetch promise reject 无 catch）。修法两件：服务端 `/beacon` 分支设
  `self.close_connection = True`（浏览器 drain 见 FIN 立即完成，不走 stall 规则）＋
  api.html 的 `b()` 改排队（interval 每 10 拍最多发一枚，约 5s/枚，慢于单槽完成速率
  约 3.7s/枚；2 拍间隔仍被拒收过一轮，实测定案为 10 拍）。
- **A11 假阳性**：`"src-ok"` 子串也匹配 state0 串里的 `src-ok=true`。修法：A11 查
  `"src-ok_ct="`（ph=6 独立 beacon 的编码形）。

## 2. 主验收（run5b，43/43 PASS）

测试站复用 `~/workspace/.scratch-o61/o192-site/server.py`（:19201），o193 加三页：
`/api.html`（有限 5 帧＋JS 驱动：`onplay/onpause/onended/onerror`＋`addEventListener('ended')`
第二监听；`setInterval` 500ms 状态机：state0→JS pause→JS play→ended→replay→`currentTime=0`→
seek 抛错→src 重设→DONE，以 MEDAPI beacon 上报）、`/ctl.html`（`<video controls>` 无限流，
MEDCTL beacon）、`/err.html`（`http://127.0.0.1:9/dead.mjpeg` 死端，`onerror`→MEDERR beacon；
`med_parse_url` 支持 IP 字面量＋端口；连接失败 RST 即到或 3×2.5s 重试后 `[VID] error`）。
harness `tools/qemu_o193_test.py`（由 o192 harness 派生；RESULT.txt＋harness.log 双写重读核验；
HALT_RES 含全部 8 项；CTL_BUTTON=(142,356)、CTL_TRACK=(300,356)）。

| 项 | 验收 | 实证（实读串口原文／beacon） |
|---|---|---|
| A1 state0 | ct≥2/rs=4/640×480/dur-nan/paused=false/controls=false/src-ok | `state0_ct=2_rs=4_vw=640_vh=480_dur-nan=true_paused=false_controls=false_src-ok=true` |
| A2 ev-pause | `onpause` 触发 | `ev-pause` 到达 |
| A3 pause-ok | JS `pause()` 后 `paused===true` | `pause-ok` 到达 |
| A4 ev-play | `onplay` 触发 | `ev-play` 到达 |
| A5 play-ok | JS `play()` 后 `paused===false` | `play-ok` 到达 |
| A6 ended-ok | 有限流播完 `ended=true`、ct=5/dur=5/rs=4 | `ended-ok_ct=5_dur=5_rs=4_ended=true_n=1`；串口 `[VID] ended frames=00000005`（两 boot 各两次，首流＋src-change 流） |
| A7 listener-ended | `addEventListener('ended')` 第二监听触发 | `listener-ended_n=1` 到达 |
| A8 replay-ok | ended 后 JS `play()` 重播、ct≥1/ended=false | `replay-ok_ct=1_ended=false` |
| A9 ct0-ok | `currentTime=0` 重播后 ct≥1 | `ct0-ok_ct=1` |
| A10 seek-err-ok | `currentTime=2.5` 抛 RangeError | `seek-err-ok_RangeError:_seek_is_not_supported_in_this_build_(only_currentTime_=_0_replays)` |
| A11 src-ok | src 重设后新流出帧 | `src-ok_ct=1`；串口 `[VID] src`＋新流 5 帧按序 |
| B1 STK/halt | 峰值 <192 KiB、halt 0 | 见 §4 |
| C controls 行 | `<video controls>` 有 24px 控制行 | `[VID] controls tag=00000000 line=00000001` |
| C ctl-draw | 控制条画出 | `[VID] ctl-draw tag=00000000 line=00000001` |
| C1 按钮暂停 | 点按钮暂停、暂停期帧数不变 | `[VID] paused`；帧数 3→3 不变 |
| C2 按钮恢复 | 点按钮恢复、恢复后出新帧 | `[VID] resumed`＋新帧（fix2r/fix4 验证点） |
| C3 进度轨点击 | 不切换、帧继续增长 | no-toggle=True、frames-grew=True |
| C4 帧点击切换 | 帧行点击仍切换暂停/恢复 | paused＋resumed 各一次 |
| C5 无 controls 不画 | `/video.html` 有帧、无控制行 | 帧 seen、无 controls 行 |
| E error | 坏 src 触发 `[VID] error`＋`onerror` | `[VID] error tag=00000000 rst`；`error-ok_rs=1_ended=false` |
| mon 失败 | 0 | 两 boot `mon cmd failures: 0` |

- **帧 sha 与参照逐字同**：5 帧按序 `EF1AE4EE/AF59AF6B/99215054/3501385B/156A4C7D`
  （与 o192 同代码宿主参照 vidfnv 一致）；解码 500–560 ms/帧（客机时间；TCG 下约 2 fps，
  本地只验管线）。首流在 fix4 前丢帧的过程见 §1（run3 ended 3 帧、run4 ended 4 帧缺 frame10，
  均已修并复验）。
- **轮次**：run1 28/43 → run2 31/43 → run3 39/43 → run4 40/43 → run5（VM 换代杀断，
  boot1 已 11/11）→ **run5b 43/43**。run5b 为终版前诊断版构建 `85f42bfd…`
  （5,931,520 B，含 [MED-DBG] 诊断）；终版构建 `5c136a86…`（5,931,008 B）仅拆除
  诊断（5 处，grep 0）＋签名槽偏移更新，布局差 -512 B，install 与门禁均在终版构建上重跑（§3、§5）。
- run5b 证据：`results/o193-run5b-serial-boot1.log`、`o193-run5b-serial-boot2.log`、
  `o193-run5b-harness.log`、`RESULT: 43/43 PASS`（状态目录 `o193-run5b-state`，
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

链日志 `o193-gates-state/chain.log`，6 枚 `.pass` 已核对；链内无 VM 换代恢复行。
（`CHAIN_EXTRA_TOOLS="go rustc"`；终版构建 `5c136a86…` 上跑。）

## 4. halt 扫描与 [STK] 水位

两 boot 串口（run5b）逐项 grep，8 个模式全 0：
`park-offstack`、`bad-faddr`、`[SFRAME]`、`cross-idle`、`cur-mismatch`、
`halting`、`[FAULT]`、`cpu_index-miss`——**全轮零 halt**，同族 halt 仍为 13 例未新增。

| boot | tid1 | tid2 | tid3 |
|---|---|---|---|
| boot1 | 0x5df8（23.5 KiB） | 0x428（1.1 KiB） | 0xf88 |
| boot2 | 0x11cd0（72.7 KiB） | **0x176f8（95.5 KiB）** | 0xf88 |

均 < 192 KiB 上限。注：`[STK]` 行打在 `jsdom_begin_page` 时，boot1 的低 tid2 水位
只因快照早于解码，不作回归判据；以 boot2 为准（95.5 KiB，高于 o192 的 67.2 KiB，
主因媒体事件泵＋控件渲染路径，仍在上限内）。

## 5. install 验证（o177 套件，17/17 PASS）

签名槽偏移按铁律重推导（link map＋marker 字节搜索＋节头换算三法一致）：
o193 终版布局相对诊断版 -512 B（诊断拆除），槽位现值 CABND **0x5a4690** /
FONT **0x5a4710**（RVA 不变 0x5a6090/0x5a6110，变的是 `.data` raw 指针）；
`src/cabnd.h` 已更新；终版 EFI marker 搜索复核一致。注意：本次推导时 `build/cur.map`
曾为 o192 的陈旧版（两法差 0x4000），已按定案现生成 fresh map（`build_map_scratch.py`
放 tools 目录内、sed 链接行加 `/map:`、跑完删除）后三法一致。

install 套件 17/17：`install PASS`、`cabnd sig ok`、`font sig ok`、
`cabnd seeded sha512 == host bundle`、`font seeded sha512 == host font`、
`runtime cjk loaded from seeded /FONT`，两 boot 均 `no fault lines`。
证据：`results/o193-install-harness.log`、`o193-install-serial.log`、
`o193-install-serial-PB.log`（o192 的旧 state 已移至 `o192-install-state-archive` 保留）。

## 6. 遗留 / 已知边界 / harness 债

- **帧率**：TCG 下 JPEG 单帧约 0.5 s（约 2 fps；o192 为 1.25 s，主因本轮宿主争用较轻，
  数字本身无意义）。本地只验管线，帧率数字无意义；NAS 实机帧率仍属环境依赖项
  （NAS 线搁置，不在本段做）。H.264 等软解明确不做。
- **JS 媒体口径**（见 §1）：初始自动播放不发 play 事件；`timeupdate` 未实现；
  `currentTime`/`duration` 为 TCG 名义估计值非时钟；`controls` 的 JS setter 为 no-op；
  resize 重启流；多视频同页未测。
- **WS 泵同病记账**：net.c:4347/4394 两处 consume 同样消费不发 ACK，属 o184/o188 范围，
  本步未碰；触发条件与媒体泵同款（窗口写死 8 KiB＋slirp 无 persist 探针）。
- **o192 遗留保持**：resize 重启流、多视频同页未测、无 screendump 像素断言
  （virtio-gpu 套件 screendump 拍 std VGA 不是 scanout；像素逐字对以串口 `[VID] frame` sha 为准）。
- **harness 债**：`qemu_o193_test.py` 的 beacon 排队间隔 10 拍是针对 anet 单槽完成速率的
  经验值（约 3.7s/枚）；宿主争用更重时仍可能丢 beacon，届时放宽间隔或重发。
  `wait_beacon` 的 `want` 形已补。`pkill -f` 自匹配教训沿用 o192（只按 pid 杀）。
- o189 已知边界（Vary、IDB Blob/多 store、WS 二进制限 0x01–0x7F、上传约 2.8 KB/s、
  o188 并行握手疑似串行化等）与 o187 两起静默冻结（未定案）保持不变，本步未动。

## 7. 文件清单

- 报告：`~/workspace/longos-419/results/o193-report.md`（本文件）
- 代码：`src/browser.c`（vid 记录/控件渲染/点击/事件泵守卫/导出接口）、
  `src/jsdom.c`（media 属性/方法/事件分发/`vid_pump_settle`）、
  `src/net.c`（med 事件队列/fix2/fix2r/fix3/fix4/诊断拆除）、
  `src/cabnd.h`（CABND_SIG_OFF 0x005a4690 / FONT_SIG_OFF 0x005a4710）
- 测试站：`~/workspace/.scratch-o61/o192-site/server.py`（:19201，＋/api.html、/ctl.html、/err.html）
- harness：`~/workspace/longos-419/fix/longos419/tools/qemu_o193_test.py`
- 检查点：`~/workspace/.scratch-o61/o193/checkpoint.md`
- 补丁脚本：`~/workspace/.scratch-o61/o193/patch_net_media_ev.py`、
  `patch_browser_video.py`、`patch_browser_video2.py`、`patch_jsdom_media.py`、
  `patch_site.py`、`make_harness.py`、`patch_run2.py`、`patch_run2_diag.py`、
  `patch_run3.py`、`patch_run4.py`、`patch_run5.py`、`patch_final.py`、
  `derive_sig_off.py`（复用 o192）
- 证据：`results/o193-run5b-serial-boot1.log`、`o193-run5b-serial-boot2.log`、
  `o193-run5b-harness.log`、`o193-install-harness.log`、`o193-install-serial.log`、
  `o193-install-serial-PB.log`
