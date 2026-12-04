# o194 — `<audio>` WAV PCM（收官报告）

基线：o193 终版构建 `5c136a86783c30990baa5cf73cd65083dd2a5a43e298c0c8274d7ccb4c1cb510`（5,931,008 B）
终版构建：`35a06c1dd499d6b5ebe227cc3700ddfbd4ec12f27ef96755ca23b2519368753f`（5,953,024 B）
日期：2026-11-12
定位：媒体段第三步（o191 评估定版分步序：o192 MJPEG 播放器核心 → o193 媒体 API＋控件 → **o194 `<audio>` WAV PCM** → o195 段收官回归）。

声音验收口径（o191 定版）：QEMU harness 无声卡，本步只能验**解码数据**（与同代码宿主参照 wavfnv 逐字对）＋**API 状态/事件**，绝不声称"听到了"。只有 48 kHz/16-bit/立体声能喂真 DAC（HDA/AC97）；其余格式照常解码、在名义时钟上"播放"（`dac=rate-unsupported`），API 状态/事件/ended 精确触发。

## 1. 做了什么

- **新增 `src/wav.c`/`wav.h`**：RIFF 解析＋展开＋FNV-1a 哈希。只收 PCM（format 1）；错误码 -1 非 RIFF / -2 截断 / -3 无 fmt / -4 非 PCM / -5 声道 / -6 位深 / -7 采样率 / -8 无 data / -9 对齐。canonical 展开＝**原生采样率** s16 立体声（8-bit 无符号→s16、单声道双声道复制），**不重采样**。
- **`src/audio.h`/`audio.c` 流分发**：`audio_stream_begin/write/played/stop/active`；begin 先验格式——非 48 kHz/非立体声/非 16-bit 返回 -1、无后端返回 -2。
- **`src/hda.c`/`ac97.c` 流实现**：仅 48 kHz/16-bit/立体声喂 DAC。
- **`src/browser.c`**：`do_audio` 元素注册＋`aud_load`（`fetch_binary` 同步整文件取回，同 `<img>` 路径）、名义 tick 时钟泵 `browser_audio_pump`（挂 `browser_tick`，在 video 泵之后）、16 px 状态行（name/rate/ch/duration/state，**点击切换 play/pause；无独立控件条、无假面板**）、layout 时 `browser_aud_close_all`。
- **`src/jsdom.c`**：媒体分发扩为 `el_med_resolve2`（video|audio 共用一套 getter/setter 与事件）；`volume`/`muted` 为 audio 扩展（无 DAC 后端时只记状态、有后端时驱动主音量）；事件 settle drain 复用 o193 媒体事件队列模式（`AUD_EV_*` 编号在 `net.h`，`aud_evq` 环在 browser.c）。
- **常量**：`AUD_MAX 2`、`AUD_WAV_CAP 1 MiB`、`AUD_PCM_CAP 1 MiB`（超 PCM 上限报 `pcm-cap` 错误）。
- **宿主参照（wavfnv，同 wav.c 编译）与测试素材**（测试站 `~/workspace/.scratch-o61/o194-site/server.py`，:19401）：

| 素材 | rate/ch/bits | frames | sha (FNV-1a) |
|---|---|---|---|
| a16s | 48000/2/16 | 192000（4.0 s，768,044 B） | `90c9dc45` |
| a16m | 22050/1/16 | 11025 | `a4cc380d` |
| a8s | 11025/2/8 | 5512 | `007ca404` |
| a8m | 8000/1/8 | 2000 | `0eb2ba65` |
| a8m10 | 8000/1/8 | 80000 | `36e1a4c5` |
| badfmt / badtrunc | — | rc=-4 / rc=-2 | — |

### o194-fix1 – fix4（验收中抓到的真 bug，均已修）

- **fix1（played 单位错）**：`browser_aud_get` 返回的 played_frames 实为 `played/(rate*4)`（秒），jsdom 侧又除一次 rate，currentTime 恒卡在 1/48000。修：played/4（每帧 4 B），`browser.c:3601` 一带。
- **fix2（autoplay 时钟未重置）**：`do_audio` 自播时 `last_tick` 未重置，768 KB 取回耗时被名义时钟首拍整段吞掉→瞬间 ended。修：播放开始时 `last_tick = sched_ticks_count()`。
- **fix3（play() 不置 started）**：`aud_set_paused` 恢复分支只翻 `paused`、推 PLAY 事件，从不置 `started=true`；非 autoplay 元素 `play()` 后泵以 `!started` 永久跳过、ended 永不触发（boot2 首 clip 楔死定案；boot3 点击切换同 path 同病）。修：恢复分支加 `a->started = true`（`patch_fix3.py`）。
- **fix4（src setter 坏资源抛错）**：`el_med_set_src`（jsdom.c:683）在 `browser_aud_set_src` 返回 rc<0 时抛 TypeError；FMT 驱动赋值处抛错后 ph 停滞、每拍重试——run7 实测 badfmt 被取回 11 次、badtrunc/cap 永不加载、boot2 8 项 fail 同根因。按 HTML 语义坏资源只应发 error 事件（`aud_load` 已推 `AUD_EV_ERROR`），修：setter 在 rc<0 时返回 `JS_UNDEFINED` 不抛（`patch_fix4.py`）。video 与 audio 共用同一 setter，同修（o192/o193 未覆盖坏 src 路径）。

### 测试侧修正（非产品）

- **a16s 素材 1.0 s → 4.0 s**（run2）：1 秒片段在驱动首轮询前已 ended，pause 成 no-op、驱动楔住——竞态在测试侧。
- **api.html ph3 重播延后一拍（ph8）**（run4）：`jsdom_pump` 先跑 timers 后 settle，驱动同拍重播使已排队的 ended 处理器读到 ct=0；真浏览器同序排队。延后一拍让事件先排空。
- **驱动 src 赋值 try/catch 硬化**（`patch_site_harden.py`）：FMT/API 驱动全部 src 赋值经 `setSrc()` 包装，防同类回退。
- **harness F2 期望改真值**（run8，见 §2）：a8s 的 duration 真值＝5512/11025＝0.4999546485260771，harness 写死 0.5 系测试侧错误（F1 11025/22050、F3 2000/8000 恰整除未暴露）；产品值正确，串口侧 check 已钉死 frames/rate/sha。已修期望＋注释。

## 2. 主验收（run9，56/56 PASS，终版构建 `35a06c1d…`）

harness `tools/qemu_o194_test.py`（3 boots，56 项）：

- **boot1（api.html）全绿**：a16s 的 `[AUD] open` 与宿主参照逐字对（rate 48000/ch 2/bits 16/frames 192000/sha 90c9dc45/dac none）；state0 ct=0.9/rs=4/dur=4、pause/play/vol/ended/重播全过；`[AUD] error` 0 行。
- **boot2（fmt.html）全绿**：F1–F6 全 True；三 clip 的 open 均与参照逐字对（dac 均为 rate-unsupported）；错误三项齐（wav rc=4 / rc=2 / pcm-cap 各 1 次）；**badfmt 服务端只取 1 次**（run7 为 11 次）——fix4 实证生效。
- **boot3（ctl.html）全绿**：a8m10 open 对版（8000/1/8/80000/36e1a4c5）；ctl-init paused=true/controls=true/dur=10；点击 resumed/paused 切换、命中 li=0 tag=audio。

RESULT.txt 在盘（`o194-run9-state/`，185 B，"RESULT: 56/56 PASS"），harness.log RESULT 行一致、全文 0 个 False。证据已存档 results/（见 §7），run8/run9 状态目录大盘镜像已清。

### 轮次账（run1–run9）

| 轮 | 裁决 | 说明 |
|---|---|---|
| run1 | 杀 | fix1 定案（played 单位错） |
| run2 | 杀 | 测试侧竞态：a16s 改 4.0 s |
| run3 | 杀 | fix2 定案（autoplay last_tick） |
| run4 | 杀 | 测试侧事件顺序竞态：ph3 重播延后 ph8 |
| run5 | 无裁决 | VM 换代杀断（boot1 串口 23,667 B、无 RESULT） |
| run6 | 杀 | boot1 全绿；boot2 楔死定案 fix3 |
| run7 | **48/56** | boot1/boot3 全绿；boot2 8 项 fail 同根因＝fix4（诊断后按 P11 封包协调指令暂停，封包完恢复发车） |
| run8 | **55/56** | 终版构建；唯一 fail F2 定案为 harness 期望 bug（产品 duration 正确） |
| run9 | **56/56 PASS** | 终版构建，F2 期望修正后全过 |

过程注记：本步先后由三位代理接力（首位代理中途中断、resume 无效后换人；run7 后按主线协调为 P11 安装包封包让路暂停，封包交付后恢复发车）。

## 3. 门禁六套（run-chain，6/6 全绿）

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

链日志 `o194-gates-state/chain.log`，6 枚 `.pass` 已逐一核对（`CHAIN_EXTRA_TOOLS="go rustc"`；终版构建 `35a06c1d…` 上跑）。

**换代断点续跑实录**：首发链跑完 o153（3/3，.pass 已落）后约 5 分钟，运行时重启＋VM 换代，o157 刚启动即被杀、无裁决。按 o183 模板恢复（`recover_o183.sh` 全套 exit 0），并按铁律做**独立核验**（不信脚本尾行 RECOVERY-ALL-DONE）：RECOVER_RC/RUNTIME_RC/DEV_RC 全 0、pkg-config 四项对基准（gtk 3.24.41 / gdk-pixbuf 2.42.10 / Qt6Widgets 6.4.2 / xkbcommon 1.6.0）、wlkeymap 恰 64755 B、探针 60 个、apt 源已还原。终版构建未受换代影响（哈希复核一致）。同状态目录续跑：o153 凭 .pass SKIP，o157 起五套连过，chain end 08:43:29 UTC。

## 4. halt 扫描与 [STK] 水位

run9 三 boot 串口逐项 grep，8 个模式全 0：
`park-offstack`、`bad-faddr`、`[SFRAME]`、`cross-idle`、`cur-mismatch`、
`halting`、`[FAULT]`、`cpu_index-miss`——**全轮零 halt**，同族 halt 仍为 13 例未新增。
install 两份串口同扫，亦 0。

| boot | tid1 | tid2/tid3 |
|---|---|---|
| boot1–boot3（run9） | 均为 0x5df8（24,056 B） | 均 < 0x1300 |

tid1 远低于 192 KiB 上限。

## 5. install 验证（o177 套件，17/17 PASS）

签名槽偏移按铁律重推导：fresh map（`build_map_scratch.py` 现生成、用后删除）＋marker 字节搜索两法一致——CABND **0x5a9c90**（RVA 0x5ab090）/ FONT **0x5a9d10**（RVA 0x5ab110），比 o193 值 +0x5600；`src/cabnd.h` 四个 #define 已更新（`patch_cabnd_o194.py`）；终版构建 marker 复核仍在新偏移。

install 17/17（INSTALL_EXIT=0）：Phase 0——boot READY、selfimg captured、cabnd mirror captured（本世代束长）、disk list、media disk found、**install PASS**、**cabnd sig ok**、**cabnd seeded sha512 == host bundle**、**font sig ok**、**font seeded sha512 == host font**、no fault lines；Phase B——装好卷 boot READY、unlock、browser open、cjk.html loaded、**runtime cjk loaded from seeded /FONT**、no fault lines。证据：`results/o194-install-harness.log`、`o194-install-serial.log`、`o194-install-serial-PB.log`（状态目录大盘已清）。

**世代束长披露（如实）**：宿主 CA 束长随 VM 世代漂移（o192 已记此环境现象）。上一世代实测 131,406 B，曾据此备副本 `tools/qemu_o177_install_test_o194gen.py`（仅改 3 处长度常量、17 项检查逐字不变）；本轮执行时又逢换代，**本世代宿主束实测 131,407 B**（sha512 `2d4ecab3…`），o194gen 副本首跑在束长断言处停（未跑 QEMU、无副作用）。种子是在**造盘时**由 `make_uefi_disk.py` 以当前宿主束经 cabnd embed2 嵌入签名的，与 EFI 构建世代无关；本世代恰与**原版**脚本常量（131407 / 0002014F）一致，故本轮用原件跑、检查逐字未变。o194gen 副本保留备后续世代再变时选用。

## 6. 遗留 / 已知边界 / harness 债

- **只有 48 kHz/16-bit/立体声能喂真 DAC**：无重采样器；其余格式解码＋名义时钟播放，`dac=rate-unsupported`（无后端时 `dac none`）。真机可听验收未做（QEMU 无声卡；NAS 实机线搁置）。
- **整文件取回**：WAV ≤ 1 MiB、展开 PCM ≤ 1 MiB，非流式播放。
- **seek 不支持**：`currentTime` 设 0＝重播，其他值抛 RangeError（与 video 同口径）；`duration` 为帧数/采样率的名义值。
- **volume/muted**：无 DAC 后端时只记状态，不产生可听效果。
- **AUD_MAX 2**：与 MED_MAX 2 同族上限，多音频同页未测。
- **WS 泵两处 consume 不发 ACK**（`net.c:4347/4394`，o193 记账，属 o184/o188 范围）仍未修，本步未碰。
- **harness 债**：beacon 排队间隔（10 拍）为经验值（o193 同债）；duration 类断言须用真值/数值比较、勿写死圆整值（F2 教训，已修）。
- **install 套件世代口径**：束长每世代须先实测再选脚本（原件 131407 / o194gen 副本 131406 均在盘）。

## 7. 文件清单

- 源码：`src/wav.c`、`src/wav.h`（新增）；`src/audio.h`/`audio.c`（流分发）、`src/hda.c`、`src/ac97.c`（流实现）、`src/browser.c`（do_audio/泵/状态行/fix1/fix2/fix3）、`src/jsdom.c`（el_med_resolve2/fix4）、`src/net.h`（AUD_EV_*）、`src/cabnd.h`（签名槽 0x5a9c90/0x5a9d10）；`tools/build.py` 清单加 wav.c。
- 测试：`tools/qemu_o194_test.py`；测试站 `~/workspace/.scratch-o61/o194-site/server.py`（:19401，页面由 server.py 内嵌脚本提供）；宿主参照工具 wavfnv（同 wav.c）。
- 补丁/推导脚本（`~/workspace/.scratch-o61/o194/`）：`patch_fix3.py`、`patch_fix4.py`、`patch_site_harden.py`、`patch_cabnd_o194.py`、`derive_sig_off_o194.py`；检查点 `checkpoint.md`（同目录）。
- 证据（results/）：`o194-run9-harness.log`、`o194-run9-serial-boot1.log`、`o194-run9-serial-boot2.log`、`o194-run9-serial-boot3.log`、`o194-run8-harness.log`、`o194-install-harness.log`、`o194-install-serial.log`、`o194-install-serial-PB.log`。
- 状态目录：`~/workspace/.scratch-o61/o194-run9-state/`（RESULT.txt）、`o194-gates-state/`（chain.log＋6 枚 .pass）、`o177-install-state/`（串口；大盘已清）。
- 终版构建：`35a06c1dd499d6b5ebe227cc3700ddfbd4ec12f27ef96755ca23b2519368753f`（5,953,024 B）。
