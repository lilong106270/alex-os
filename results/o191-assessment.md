# o191 媒体段评估：`<video>` / `<audio>`（MJPEG 播放器＋WAV 音频）

- 日期：2026-11-12
- 定位：**评估稿**（只读侦察，未改产品代码，未跑 QEMU）
- 基线构建：`c326eb5af07b09c807397217ee7640971f722851a4a4e024b4aaf3bd819f1da1`（5,898,752 B，o190 修后终版；开工已核对树内 `build/BOOTX64.EFI` sha256 一致）
- 工具链：qemu-system-x86_64 / clang / ld.lld / musl-gcc / go / rustc 全在（评估未用）
- 前置定案：results/o160-report.md（2026-11-07）——**不写 H.264 解码器，走 NAS 转码 MJPEG 路线，客机只做播放器**；实测 640x480 JPEG 单帧约 1257 ms（TCG 下 0.8 fps），实机外推 15–25 ms/帧待 NAS 实测；QEMU 8.2.2 无 virtio-video 设备。

## §0 结论（先说）

媒体段可做，分四步（o192–o195），**全部可在本地验收**；NAS 只剩两项实测（转码容器、实机帧率），因 NAS 线已搁置而如实标注为环境依赖、不在本段做。

- `<video>` 的三块拼图已有两块半：JPEG 解码器现成（img.c）、流式取帧的传输原语现成（WS 引擎的专用 TCP 槽＋独立 pump 是正确模板）、帧显示可复用 `<img>` 的行级图像槽；缺的是：元素本身（解析器目前把 `<video>` 当文字丢掉）、MJPEG 边界解析器、帧定时泵＋重绘触发、JS 媒体 API。
- `<audio>` 只有地基没有楼：HDA/AC97 音频后端存在但**只会响蜂鸣器**（无 PCM 流式接口、无混音、无解码器）；QEMU 验收 harness 里**根本没有声卡设备**，声音在验收中只能做到 API 级验证。音频 MVP 定为 **WAV PCM 流**（解析器约百行＋一个后端的新 PCM 流接口），MP3/AAC 明确不做。
- 最大的诚实边界：TCG 下单帧解码 1.25 秒，**QEMU 里视频永远跑不到流畅帧率**；本地验收只能验证管线正确（取帧顺序、帧交换、事件、控制），帧率数字在 TCG 下无意义，实机帧率待 NAS 实测。

## §1 现状逐项表

### 1.1 `<video>` / `<audio>` 元素：不存在（解析器当文字丢弃）

- `src/browser.c:6101`：`if (tag_eq(tag, "iframe") || tag_eq(tag, "video") || tag_eq(tag, "audio"))` —— 统一打成 `"[video] "` / `"[audio] "` 文本，`skip_element(after, tag)` 吞掉整个元素（含 `<source>` 子元素与 fallback 文本）。
- 后果：`<video>` / `<audio>` **从不进元素表** `els[]`（MAXEL 1024），无盒、无尺寸、无 src 取回、无点击分发；`document.getElementById` / `querySelector` 找不到它；也不在 `is_block_tag()`（browser.c:2824）与 `is_styled_inline()` 的表里。
- 对照物 `<img>` 是现成模板：`do_image()`（browser.c:3143）——`fetch_binary` 同步取回 → `img_decode` → `bimgs[MAXIMG=10]` 槽 → 行级图像（`lineimg[cur_line]`），`browser_render` 行循环（browser.c:6870 起）按 `dw/dh` 最近邻缩放逐行 `rect()` 拼出。`width`/`height` 属性已处理、上限 816x480。
- 缺口清单：元素注册＋属性（src / width / height / poster / preload / autoplay / controls / loop / muted / `<source>` 子元素选择）、帧面（见 §1.3）、点击/控制。

### 1.2 JS 媒体 API：零

- `src/jsdom.c` 无 `HTMLMediaElement` / `HTMLVideoElement` / `HTMLAudioElement`，无 `play` / `pause` / `currentTime` / `duration` / `ended` / `canPlayType` 的任何符号。已注册的 JS 类只有：el（通用元素）、xhr、resp、ws、url、usp、idb_db、idb_store、blob、file、fd、style。
- 通用 el 对象只有：id / class / tagName / style / onclick / getAttribute / setAttribute / textContent / innerHTML；`document.createElement` **不存在**（jsdom.c 无此符号），只有 `getElementById` / `querySelector` / `querySelectorAll`。
- 最小 API 面（按 WS/XHR 类的建类模式补一个 media 类，见 §3）：`src`、`currentTime`、`duration`、`paused`、`ended`、`volume`、`muted`、`loop`、`autoplay`、`controls`、`preload`、`readyState`、`networkState`、`play()`、`pause()`、`load()`、事件 `play` / `pause` / `ended` / `timeupdate` / `error`（复用 jsdom 现有事件队列，在 `jsdom_pump` 里结算——WS 事件即此模式，jsdom.c:2929/3214）。
- 与 C 侧的桥：复用 `browser_el_*` 模式（jsdom.c:29–32 已有 `browser_el_set_text/style/attr`），或仿 `ws_tab` 建一张 `media_tab` 记录表；后者更干净（WS 即此模式）。

### 1.3 JPEG 解码与帧显示：现成，可复用

- `src/img.c`：`img_decode(data, len, &im)`（img.c:676），JPEG baseline（0xFFD8 走 `jpeg_decode`，img.c:495）＋PNG/GIF；输出 `img_t { w, h, u32 *px }`（0x00RRGGBB，img.h:19）。686 行量级，o160 已实测。
- `[IMG] decode ms=` 计时常驻 browser.c:3155（仅 `img_decode` 本身，10 ms 刻度）。视频需要同款 `[VID]` 标记（取帧/解码/显示三段计时）。
- 显示复用点：`browser_render` 的行图像分支（browser.c:6870）直接读 `bimgs[].im.px` 做缩放拼贴；**视频帧可复用同一绘制代码**，只要把当前帧放进一个图像槽。
- 但有三处不能照搬：
  1. `bimgs` 只有 10 槽且是页面静态图共用的；视频帧必须有**自己的帧缓冲**（每元素一块，解码进备用缓冲再交换，避免绘制中途换帧撕裂；640x480 帧约 1.2 MB 像素，不可每帧 kmalloc/free churn，应常驻复用）。
  2. `do_image` 是同步取回（`fetch_binary`，browser.c:338，内部 `net_http_get_cb_nc` 阻塞式，3 MiB `imgfetch` 上限）；MJPEG 流是无限长流，**绝对不可走 `fetch_binary`**。
  3. `do_image` 只画一次；视频需要**逐帧重绘触发**（见 §1.5）。

### 1.4 取帧传输：异步引擎不可直接用，WS 引擎是正确模板

- 同步路：`net_http_get_cb` / `net_http_get_cb_nc`（net.c:2957/2968）是阻塞式整包取回，不适合流。
- 异步引擎（o182，`net_async_submit`，net.c:3160）：sink 回调**确实是逐块递进**的——`cap_sink_cb`（net.c:2341）在 `http_drain` 内每收到一段 TCP 数据就调 `sink(ctx, data, n)`；且 `net_async_take_done`（net.c:3245）会把原始响应头块 `hdr_out[1024]`（o189）交还调用方，理论上能读到 `Content-Type: multipart/x-mixed-replace; boundary=...`。
- 但三条硬伤使它**不适合直接承载 MJPEG 流**：
  1. **独占**：1 活动＋FIFO 待办（NET_ASYNC_MAX=4，o182/o189）；一条无限长 MJPEG 流会永久占住唯一活动槽，fetch/XHR 全部饿死（与 WS 当初不能走 anet 是同一原因）。
  2. **攒包**：o183 缓存把响应体往 `cap_buf` 里攒；无限流会攒爆/置 `cap_over`，且流本就不该进缓存（须走 `_nc` 语义，异步路无现成等价物）。
  3. **总帽**：`deadline = now + 12000` tick（120 s，o187 后数据到达可后推、停滞 6 s 即断）；长流的生命周期语义与“一次请求”不匹配。
- **正确模板是 WS 引擎**（o184/o188）：`net_tcp_slot_alloc()`（net.c:965）拿专用 TCP 槽、`ws_tab[WS_MAX=4]` 自有记录表、独立 pump `net_ws_pump()` 挂在 `browser_tick` 里。媒体流应仿此建 `media_tab[MED_MAX]`（建议 2–4 路）＋ `net_media_pump()`，不碰 anet。
- **边界解析器不存在**：全树只有 multipart **上传**构造器（o186，net.c:2461 起，`--boundary` 拼包发送），**没有 multipart 响应解析**。须新写增量解析器：边界可能横跨 TCP 段（每连接 rxbuf 16 KiB），帧约 17 KiB（640x480）故每流帧缓冲至少 64 KiB 起（建议 256 KiB 上限，超限丢帧记账）；每帧头含 `Content-Type: image/jpeg` 与 `Content-Length`，按长度切帧比按边界扫描更稳（缺长度时回退边界扫描）。
- 缓存关系：MJPEG 流**不进 o183 缓存**（流式、无限长、逐帧过期）；与 o187 下载引擎无交集（下载是整包落盘，流是逐帧消费）。

### 1.5 帧定时泵与重绘：泵的挂点有，粒度与重绘触发是新工作

- `browser_tick()`（browser.c:6434）由 `desktop_tick()`（desktop.c:2390，beat 线程每 50 拍 ≈ 500 ms，tick 10 ms）调用，内含 `net_async_pump()` → `net_ws_pump()` → `jsdom_pump()`；`browser_tick` 开头有“无事早退”守卫（browser.c:6439：无 timers/脏页/导航/异步/WS 待办即 return）——媒体泵挂这里最顺，`net_media_pump()` 与 `net_ws_pump()` 并列，并把媒体待办加入早退守卫。
- 粒度：500 ms 拍 ⇒ 显示帧率上限约 2 fps；JS 定时器同粒度（`js_now_ms() = ticks*10`，MAXTIMERS 24，jsdom.c:136–180）。TCG 下解码本身 1.25 s/帧，泵粒度**不是**当前瓶颈；实机（解码 15–25 ms）时才需要更细的泵。
- 两个方案（取舍见 §3）：(a) 本段只挂 `browser_tick`（500 ms，零新线程，TCG 下足够）；(b) 另起专用媒体线程（`thread_create`，sched.h:12，MAXT 64；须守锁纪律：绝不跨睡眠持自旋锁，JS 接触走 `js_lock`，解码在锁外）。建议 (a) 先行，(b) 留到实机帧率不达标时再议。
- **重绘触发是缺口**：`browser_render` 由桌面 `render_all()` 在事件/导航时驱动（desktop.c:1178/1322），**没有周期性重绘**；`desktop_tick` 只在顶栏字符串变化时重画顶栏。播放中的视频需要“新帧就绪 → 脏标记 → 下一拍 `render_all`”的钩子，须新加（媒体脏位，或复用 `js_dirty` 语义）。

### 1.6 `<audio>` 音频栈：只有蜂鸣器

- 门面 `src/audio.h` 只有：`audio_init / audio_present / audio_name / audio_set_volume / audio_volume / audio_beep`。后端 HDA（O28，`src/hda.c`）与 AC97（O36，`src/ac97.c`），HDA 优先、AC97 兜底。
- 两后端**只会生成正弦蜂鸣**：HDA `hda_beep`（hda.c:169）向静态 192 KiB DMA 缓冲（`PCM_BYTES`，48 kHz/16-bit/立体声＝1 秒）填正弦波、BDL 双条目播放；AC97 `ac97_beep`（ac97.c:100）同款 128 KiB 缓冲。**无 PCM 流式写入接口、无混音、无采样率/格式协商、无异步完成回调**（AC97 仅靠读 PICB 倒数轮询完成；HDA 的 beep 是阻塞式 tick 等待）。
- **无任何音频解码器**：全树无 WAV/MP3/AAC/Opus/Vorbis。WAV PCM 解析约百行（RIFF 头＋PCM16 数据直通）；MP3 需移植解码器（minimp3 单头约 5k 行，未验证、未入树）；AAC/Opus 不议。
- **验收 harness 里没有声卡**：`tools/qemu_o189_test.py` 的 QEMU 命令行只有 q35＋nvme＋virtio-gpu＋virtio-net＋uhci＋usb 键鼠，**无 `ich9-intel-hda`、无 AC97、无 `-audio`**；全树只有 o28/o36c 两个音频专项测试引用声卡设备。后果：`audio_present()` 在验收中恒 false，`<audio>` 的声音**在 QEMU 里听不见、也验不出驱动状态推进**；只能验 API 层（事件、currentTime 推进、静默前进）。想验驱动推进须给 harness 加声卡设备（QEMU 侧仍需音频后端；无头 VM 下只能用 `-audio none`/dummy，后端吞掉输出、驱动状态仍可凭串口标记验证——“放出声”本身不可验）。

### 1.7 测试资产现状

- `~/workspace/.scratch-o61/o150-site/`：`mjpeg-test-01/05/10/15/20.jpg`（5 帧 640x480）＋ `mjpeg.html`（5 个 `<img>` 标签）＋ `server.py`（o160 已加静态文件回退）。**没有 MJPEG 流端点**（无 `multipart/x-mixed-replace` 服务）。
- o192 须新建测试站（建议 `:19201`，新目录 `o192-site`）：流端点（5 帧循环＋可配帧率/帧数/有限流模式）与确定性夹具（有限帧流＋每帧 sha，逐字对）；并补一个 `.mjpeg` 有限文件模式（可算 duration）。

## §2 分步序（o192 起）

| 步 | 内容 | 改动范围 | 验收口径 |
|---|---|---|---|
| **o192** | MJPEG 播放器核心（`<video>`） | browser.c：`<video>` 注册进元素表（src/width/height/poster/preload），行级帧面（自有帧缓冲＋交换）；net.c：`media_tab[MED_MAX]`＋`net_media_pump()`（专用 TCP 槽，`browser_tick` 内与 `net_ws_pump` 并列）＋增量 MJPEG 边界解析器；`[VID]` 三段计时；媒体脏位→重绘钩子 | 新 harness 站 `:19201`：5 帧循环流，帧按序解出、逐字对（sha）、帧计数＝期望；播放中 fetch/XHR 仍能完成（不限流饿死）；暂停/恢复；有限流播完出 ended；halt 五签名＋[FAULT] 全 0；门禁六套 |
| **o193** | 媒体元素 API＋控件 | jsdom.c：media 类（§1.2 最小 API 面全量：src/currentTime/duration/paused/ended/volume/muted/loop/autoplay/controls/preload/readyState/networkState/play/pause/load＋play/pause/ended/timeupdate/error 事件）；`<source>` 子元素选择（按序取首个可取）；controls 渲染（播放/暂停键＋进度条，点击分发复用现有两相点击）；`duration`：有限流由帧数/帧率算，无限流为 NaN | JS 驱动验收：属性读写回读一致；事件序列正确（play→timeupdate→ended）；controls 点击起停；`<source>` 回退；seek（有限流内跳帧，超限 clamp）；halt 扫描；门禁六套 |
| **o194** | `<audio>` WAV PCM | 新 WAV 解析（RIFF/PCM16 直通，拒非 PCM/多声道超限）；audio.c 新增 `audio_stream_*` PCM 流接口，先接 HDA（AC97 兜底同接口）；`<audio>` 复用 o193 的 media 类＋音频帧泵（与视频泵共用媒体脏位/定时，音频不画帧）；音量/muted 接 `audio_set_volume` | API 级验收（QEMU 无声卡）：WAV 头解析、PCM 送流字节数＝期望、事件序列、currentTime 静默推进；**声音本身不验收**（harness 无声卡，见 §1.6）；若给 harness 加声卡设备，另以串口驱动标记验收（不承诺“听见”）；halt 扫描；门禁六套 |
| **o195** | 媒体段收官回归 | 全量复核 o192–o194 主验收＋标准门禁六套＋20 站＋install 17/17；段总账（各步验收数、已知边界清单、NAS 依赖项现状） | 报告 results/o195-report.md；全轮零 halt；段收官结论 |

- 步号说明：o192–o194 各为一小步（一次一个改动、按序推进）；o195 为段收官回归（仿 o190）。
- 20 站与 install：o192–o194 不改取回/布局/播种，一般不跑（o195 段收官时统一跑）；若某步动了 layout/fetch 公共路径，须在该步内补跑受影响的门禁。

## §3 关键设计取舍（供实施步参考，不在本评估稿定案）

1. **帧面：行级复用 vs 盒级新 box**。行级（仿 `do_image` 的 `lineimg` 槽）最便宜：复用 `browser_render` 的图像绘制分支，`width`/`height` 属性照 `do_image` 口径处理；代价是视频不参与盒布局（CSS 宽高、定位、controls 排版受限）。盒级（在 `box_begin` 分派里加视频 box 种）才有完整布局，但要动 o169–o173 的盒机。建议 o192 行级先行（证明管线），o193 视 controls 排版需要再议盒级。
2. **泵粒度**：o192 只挂 `browser_tick`（500 ms）。TCG 下解码 1.25 s/帧，泵不是瓶颈；实机帧率若不达标，再评估专用媒体线程（§1.5 方案 b）。
3. **帧缓冲**：每 `<video>` 一块常驻帧缓冲（解码进备用缓冲再交换），不复用共享 `imgfetch`（3 MiB，被图片/字体/脚本共用），不每帧 kmalloc。
4. **流与缓存**：MJPEG 流永不进 o183 缓存（走 `_nc` 语义的新路）；流不占 anet 槽（§1.4）。
5. **duration 语义**：无限 MJPEG 流的 `duration` 为 NaN（直播口径）；有限 `.mjpeg` 文件模式由帧数/帧率算 duration，seek 只在有限模式支持。
6. **音频后端**：先接 HDA（q35 缺省声卡形态），AC97 走同一 `audio_stream_*` 接口兜底；MP3/AAC 不做，WAV 以外格式 `error` 事件＋`canPlayType` 回空串。

## §4 NAS 依赖项清单（全部如实标注，NAS 线已搁置）

| 项 | 是否必须 NAS 实机 | 本段做法 |
|---|---|---|
| ffmpeg 转码容器（NAS 上 Docker 跑转码，产 MJPEG 流） | 是（容器部署在 NAS 上） | **不做**：NAS 线已搁置，不部署、不向用户要密码；本地验收用宿主测试站的 MJPEG 流替身 |
| 实机帧率测速（o160 外推 15–25 ms/帧的验证） | 是（需 KVM/NAS 实机跑客机） | **不做**：TCG 下帧率无意义；本地只验管线正确，帧率数字如实标注为 TCG-bound |
| 转码画质/码率/帧率取舍（NAS ffmpeg 参数） | 是（与 NAS CPU 负载相关） | **不做**：测试站替身用固定 5 帧循环，不代表转码画质 |
| 客机播放器全部逻辑（取帧、边界解析、解码、定时、显示、事件、控制） | 否 | 本段 o192–o194 本地完成并验收 |

**替身与实机的差距**（写进 o192 验收报告）：①宿主测试站走本机回环＋slirp，延迟/带宽不代表 NAS→客机路径；②替身帧是固定 5 张 JPEG 循环，转码的画质/码率/帧率特征一概不代表；③TCG 下解码 1.25 s/帧，实机 15–25 ms/帧的外推**未经验证**，o192–o194 的帧率数字只证明管线通，不证明流畅。

## §5 明确不做的项

- H.264 / H.265 / VP8 / VP9 / AV1 软解（o160 已定案不做；工作量 15k–100k 行，TCG 下数秒/帧）。
- MP3 / AAC / Opus / Vorbis 音频解码（无解码器在树；WAV PCM 是音频唯一口径）。
- lx 下跑 ffmpeg 解码（o160 备选 B，未验证；不作首选，不入本段）。
- virtio-video / 硬件视频解码（QEMU 8.2.2 无此设备；宿主无后端）。
- MSE（Media Source Extensions）、WebRTC、Service Worker（o180 已定为不做）。
- DRM / 加密媒体、字幕轨（`<track>`）、画中画、全屏 API（无对应外壳能力，留外壳段后议）。
- `<audio>` 在 QEMU 里的可听验收（harness 无声卡；只验 API 层，见 §1.6）。

## §6 已知边界（进段收官时复核）

- TCG 下视频帧率恒约 0.8 fps（解码 1.25 s/帧），不是产品退化，是环境算力上限；实机帧率待 NAS 实测。
- `browser_tick` 500 ms 粒度 caps 显示帧率约 2 fps（实机段若不达标再议专用线程）。
- MJPEG 流不进 HTTP 缓存、不占 anet 槽；流断线/停滞语义（6 s 无数据即断，仿 o187 口径）待 o192 定案。
- `<video>` 行级先行：CSS 宽高/定位/层叠内的视频盒行为待 o193 复核（若 controls 排版需要再升盒级）。
- 音频：WAV-only；无混音（单流独占后端）；采样率只认后端原生 48 kHz（重采样不做，重采样需求记账）。
