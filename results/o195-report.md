# o195 媒体段收官回归

**裁决：媒体段（o192–o194）收官。主验收 136 项、门禁 56 项、install 17 项，共 209 项全过；全轮零 halt；产品代码零改动。**

- 终版构建：`35a06c1dd499d6b5ebe227cc3700ddfbd4ec12f27ef96755ca23b2519368753f`（5,953,024 B，o194 收官构建；树内 build/BOOTX64.EFI 发车前与收官后两次核对一致）
- 签名槽：CABND 0x5a9c90 / FONT 0x5a9d10（o194 终版现值，本步未改代码、未重建）
- 本步性质：纯回归验证。o192/o193/o194 三步主验收在终版构建上全量复跑＋门禁六套＋install 验收；未修代码、未加功能、未发现新真产品 bug。

## 1. 主验收复跑（run 195，终版构建）

| 步 | 套件 | 结果 | 要点 |
|---|---|---|---|
| o192 MJPEG 播放器核心 | tools/qemu_o192_test.py（站 :19201） | **37/37 PASS** | V1 5 帧按序解出、sha 与 o192 参照逐字同 ef1ae4ee/af59af6b/99215054/3501385b/156a4c7d、解码 1270–1340 ms/帧；V2 播放中 fetch/XHR 各 3 轮 beacon 全 pass；V3 有限流 ended frames=5；V4 300,000 B 超限帧 dropped（len=000493E0）后正常帧续解、浏览器仍活；V5 暂停 6 秒帧数 6→6 不变、恢复后续出帧；boot2 复跑 5 帧逐字对＋ended。两 boot halt 八模式全 0；[STK] boot1 tid2 峰值 0x10d10（68,880 B）未越 192 KiB 上限 |
| o193 媒体元素 API＋控件 | tools/qemu_o193_test.py（站 :19201） | **43/43 PASS** | boot1 A1–A11 全过：state0 ct=2/rs=4/640×480/dur-nan、ev-pause、pause-ok、ev-play、play-ok、ended-ok ct=5/dur=5、listener-ended、replay-ok、ct0-ok、seek-err RangeError、src-ok；boot2 C1–C5＋E 全过：控件行、ctl-draw、按钮暂停后帧数 5→5 不变、恢复后出新帧、进度轨点击不切换、帧行点击切换、无 controls 不画、坏 src `[VID] error`＋onerror rs=1。两 boot halt 八模式全 0；[STK] boot2 tid2 峰值 0x17d58（97,624 B）未越上限 |
| o194 `<audio>` WAV PCM | tools/qemu_o194_test.py（站 :19401） | **56/56 PASS** | boot1 api.html 全绿：a16s open sha 90c9dc45/frames 192000、ended-ok ct=4/dur=4、vol=0.5/muted、replay、ct0、seek-err、src-ok；boot2 fmt.html 全绿：三 clip open 与 wavfnv 参照逐字同 a4cc380d/007ca404/0eb2ba65、错误三项 wav rc=4/rc=2/pcm-cap 各 1 次；boot3 ctl.html 全绿：a8m10 sha 36e1a4c5、ctl-init dur=10、按钮播放/暂停切换、点击命中 audio。**fix4 保持：badfmt 服务端只取 1 次**（run7 为 11 次）。三 boot halt 八模式全 0；[STK] 三 boot tid1 峰值均为 24,056 B |

每步独立状态目录（`o192-195-state/`、`o193-195-state/`、`o194-195-state/`）；RESULT.txt 在盘且与 harness.log RESULT 行一致；每轮裁决落定后大盘镜像已清（状态目录各 1.2M/1.3M/1.9M）。

## 2. 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`，状态目录 o195-gates-state/）

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 persist-basic | 11/11 PASS（两 boot halt 签名 0） |
| o182 真异步 | 17/17 PASS（两 boot halt 签名 0） |
| o163 TLS 1.2 | 9/9 PASS |
| o164 TLS 1.3 | 12/12 PASS |

chain end 10:26:08 UTC，6 枚 `.pass` 齐，逐套 RESULT 行均实读。**过程插曲见 §5**（VM 换代中断后断点续跑，o153 凭 .pass 跳过）。

## 3. install 验收（o177 套件，17/17 PASS）

- **世代漂移（本轮实测）**：本 VM 世代宿主 CA 束 **131,406 B**（sha512 `d32b4423e446ed7f…`，121 公共根＋3 测试根），与 o194 轮的 131,407 B 不同。照既定口径用脚本副本 `tools/qemu_o177_install_test_o195gen.py`（由 o194gen 复制改名，diff 核对与 o194gen 对原版的改动逐行一致：仅长度常量 131407→131406、0002014F→0002014E 五处，17 项检查逐字未变）；**原版脚本未动**。
- Phase 0（11 项）：boot READY、selfimg captured、cabnd mirror captured（131,406 B）、disk list、media disk found、**install PASS**、**cabnd sig ok**、**cabnd seeded sha512 == host bundle**、**font sig ok**、**font seeded sha512 == host font**、no fault lines。串口原文：`[INSTALL] cabnd sig ok len=0002014E`、`[INSTALL] seeded /CA.BND sha512=d32b4423…`、`[INSTALL] font sig ok len=001DC350`、`/FONT … sha512=e5058e83…`（宿主字体 1,950,544 B）。
- Phase B（6 项）：装好卷 boot READY、unlock、browser open、cjk.html loaded、**runtime cjk loaded from seeded /FONT**、no fault lines。
- 两 boot halt 八模式全 0；大盘已清（状态目录 72K）。

## 4. halt 扫描

9 个 boot 串口逐一 grep 八模式（park-offstack、bad-faddr、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、[SFRAME]、[FAULT]）：o192×2、o193×2、o194×3、install×2，**全部为 0**。同族 halt 仍为 13 例，未新增；无需存档新 halt 串口（无命中）。

## 5. 过程：VM 换代中断与断点续跑

- 门禁链发车后约 6 分钟运行时重启＋VM 换代：o157 被杀在造盘期（其日志仅剩 SyntaxWarning 行、无裁决），QEMU 全灭、工具链与 /tmp 探针全丢；o153 的 `.pass` 在盘（~/workspace 持久），断点续跑成立。
- 恢复：先读 `~/workspace/.scratch-o61/o183/recover_o183.sh`，确认只做清华源整行换源＋apt 补装＋还原源后执行，exit 0。**独立核验（不信 RECOVERY-ALL-DONE 尾行）**：最新一轮 RECOVER_RC=0/RUNTIME_RC=0/DEV_RC=0；qemu-system-x86_64/clang/ld.lld/musl-gcc/go/rustc 全在；pkg-config gtk 3.24.41/gdk-pixbuf 2.42.10/Qt6Widgets 6.4.2/xkbcommon 1.6.0 全对基准；wlkeymap 恰 64755 B；探针 60 个；/tmp/gotest 在；ubuntu.sources 已还原（azure+cogent 原行）；libEGL/libdouble-conversion.so.3 在位；终版构建仍 35a06c1d…。
- 链用同一状态目录续跑：o153 SKIP（checkpoint: RESULT: 3/3 PASS），自 o157 起五套依次全绿，chain end 10:26:08 UTC。**无裁决损失**。

## 6. 已知边界现状（均未变，如实写）

- **Vary 忽略**（o189/o190 定为已知边界：需缓存按 URL＋请求头分条重构）。
- **IDB Blob/ArrayBuffer 值与多 store**（o189/o190 定为已知边界：落盘格式级重设计）。
- **WS 二进制消息限 0x01–0x7F**（o189/o190 定为已知边界：需 ArrayBuffer/TypedArray 值贯通，与 IDB Blob 同依赖）。
- **o187 两起静默冻结未定案**（run3 下载中途、run5 畸形 URL 取回后；o189 对畸形 URL 假说 15 次定向试验全部存活，假说降级为未证实；两起冻结本身仍立档）。
- **o190 同族 halt 第 13 例未定案**（20 站中断轮 AP idle park-offstack；本轮 9 boot 全 0，未新增）。
- **WS 泵两处 consume 消费不发 ACK**（net.c:4347/4394，o193 新记账，与媒体泵 fix2 同病；o184/o188 范围，本步未碰）。
- **o192/o193 媒体遗留**：resize 重启流、多视频同页未测、初始自动播放不发 play 事件、timeupdate 未实现、currentTime/duration 为 TCG 名义估计值、controls JS setter no-op；TCG 下约 0.8 fps，本地只验管线。
- **o194 遗留**：WAV 仅 PCM 子集、后端仅 48 kHz 立体声 16-bit 可出 DAC、其余格式 nominal 时钟＋rate-unsupported 记账；QEMU 无声卡，实机出声未验。
- 20 站未跑（媒体段未改取回/布局，不在本次必做范围）。

## 7. 媒体段（o191–o195）收官总账

| 步 | 内容 | 主验收 | 终版构建 |
|---|---|---|---|
| o191 | 媒体段评估 | 评估稿（只读侦察） | — |
| o192 | MJPEG 播放器核心 | 37/37 | 7888bbe2… |
| o193 | 媒体元素 API＋控件 | 43/43 | 5c136a86… |
| o194 | `<audio>` WAV PCM | 56/56 | 35a06c1d… |
| o195 | 段收官回归 | 136/136 复跑＋门禁 56＋install 17 | 35a06c1d…（不变） |

**媒体段至此收官。**下一步按既定队列：浏览器外壳段。

## 8. 证据

- 检查点：`~/workspace/.scratch-o61/o195/checkpoint.md`
- 状态目录：`~/workspace/.scratch-o61/o192-195-state/`、`o193-195-state/`、`o194-195-state/`（RESULT.txt 在盘）、`o195-gates-state/`（chain.log＋6 枚 .pass）、`o177-install-state/`（串口；大盘已清）
- 归档（results/）：`o195-o192-harness.log`、`o195-o192-serial-boot1/2.log`、`o195-o193-harness.log`、`o195-o193-serial-boot1/2.log`、`o195-o194-harness.log`、`o195-o194-serial-boot1/2/3.log`、`o195-gates-chain.log`、`o195-install-harness.log`、`o195-install-serial.log`、`o195-install-serial-PB.log`
- 生成脚本副本：`tools/qemu_o177_install_test_o195gen.py`（仅长度常量改动，diff 已核对）
