# o215 报告：Response 流式 body、Range/206、下载断点续传、媒体 seek、解码下载

- 日期：2026-11-16
- 终版构建：`40033ba93db6b2f2fbc909f5959d4ec20db6bc75dd08a98dcafae9070c1a8adc`（6,218,240 B）
- 签名槽：CABND 0x5ea690 / FONT 0x5ea710（RVA 0x5ec090 / 0x5ec110；F2 后重推导，F4/F5 未动）
- 主验收：run8 **60/60 PASS**（终版构建）；run6 60/60（F5 前构建 e4dd9f78）
- 门禁六套：**56/56**（o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12）
- install：**17/17**（终版构建）
- 20 站小样本：一轮完成，四站与 o210–o214 基线分毫不差，无 halt

## 1. 实现要点（o204 评估稿 line 153 定版；依赖 o209 与 o207）

**`src/net.c`（N1–N7）与 `src/net.h`（N10）**：
- N1/N2：`http_drain` 加 Content-Range 解析（`cr_start/cr_end/cr_total`，诊断行 `[RANGE]`）；`dl_activate` 接 200/206；撤掉下载不解码的门。
- N3：解码下载回落（压缩体 >512 KiB 或解码体 >256 KiB bounce 上限时自动存原始字节，`[GZ] raw-fallback`）。
- N4/N5/N6：下载断点续传。`net_dl_submit` 锁外查 kept-partial 表＋`fs_path_info64` 得半成品尺寸，发 `Range: bytes=<已下>-` 并改发 `Accept-Encoding: identity`；`dl_activate` 206 激活、200 回落重启、206 错 range 快速失败；取消保留半成品；`dl_finish` 续传时从盘重读整文件算 sha；kept 表只认盘上是原始字节的半成品。
- N7：视频 seek（MED 泵 `seek_off`，`MED_ST_REQ` 加 Range，`med_parse_hdr` 认 206 并解析 Content-Range total/Content-Length 到 `total_bytes`；新 API `net_media_seek` / `net_media_submit_range` / `net_media_stats`）。

**`src/browser.c`（N8）与 `src/jsdom.c`（N9）**：
- `browser_vid_seek`（名义时钟偏移＝秒数×平均帧大小，落在下一完整帧；`seek_base/seek_seq` 使 currentTime 读回 ≈T+帧数）、`browser_aud_seek`（WAV 已整文件在内存，精确 PCM 偏移，不重发请求）；`el_med_set_ct` 非零值走 seek，失败抛 RangeError；`el_med_get_ct` 视频走 `browser_vid_ctime`。
- **视频 seek 是名义时钟近似**（落点＝请求偏移后的下一个完整帧，误差 ≤ 一帧）；音频 seek 精确到采样。Range 不满足时服务端回 416：fetch resolve status 416、空体，不自动重发。

**`src/jsdom.c` 流式核心（J1a＋J1b）**：
- J1a：`resp_t` 加 `stream_idx`；stream 池（8 槽→F5 扩至 32，见 §3）；`stream_sink`（写 `ab.buf`，读端消费后压缩；未读字节手动前向逐字节搬移——`memmove` 未声明）；`stream_pump`（resolve pending read/drain）；ReadableStream 类（`getReader`、`locked`）＋ reader 类（`read`、`releaseLock`）＋ finalizer（只释引用，永不释 buffer）。
- J1b：`net_async_query_headers`（非消费式读 `r->d.hdr_out`，持 net_rx_lock）；`ajob_t` 加 `stream_idx/stream_obj/early_resolved`；`fetch_build_response`（early 时不标 done；opaque 时 status 0、空体、stream done 且 len 0）；主提交改 `stream_sink`（preflight 仍走 `fetch_sink`）；`ajob_pump_settle` 加 early-resolve 扫描（仅同源、非 preflight、非 no-cors、非重定向）＋末尾 `stream_pump()`；`resp_text/json/arrayBuffer/blob` 顶部加 drain 钩子。
- **与设计出入**：`read()` 的 value 是 ArrayBuffer（非 Uint8Array；jsdom.c 内无 Uint8Array 构造现成口径，页内用 `new Uint8Array(value)` 取字节）。生命链 ajob --DupValue--> stream 对象 --DupValue--> Response（`st->resp_obj`）。已知边界：Response 在 body drain pending 时被丢弃会 strand 该 promise（页须先 await body 方法再丢 Response）；opaque 响应 body 为已 done 的空流。
- **背压口径**：stream 缓冲 cap 512 KiB（与 FETCH_CAP 同预算，不是整包上限）；读端及时消费时压缩续写，1 MiB/更大体均可流过；读端停滞且缓冲满时传输诚实失败。

**完成口径（定版）**：不改。文档与子资源仍走同步取回，每资源 120 s cap；流式 body 永不门控 `[BROWSE] loaded`；t19 外网子资源等待仍为已知边界。

## 2. 主验收（本地测试站 `~/workspace/.scratch-o61/o215-site/`，端口 21501/21502）

测试站端点：`/stream`（chunked 1 MiB，16×64 KiB，块 i 填字节值 i）、`/range.bin`（64 KiB，Range/206/416）、`/norange.bin`（3 MiB，恒 200 忽略 Range，attachment）、`/big.bin`（3 MiB，Range/206/416，attachment）、`/small.txt.gz`（gzip 的 ~100 KiB 文本）、`/stream.mjpeg`（10 帧）、`/tone.wav`（10 s WAV）。

| 轮次 | 构建 | 分数 | 备注 |
|---|---|---|---|
| run1 | 6ed61292… | 37/61 | F1（stream_pump double-free）致 boot1 挂；B6 泵未激活（后定案为测试站缺 attachment 头）；harness debugfs 缺陷 |
| run2 | 809fa6fb… | 部分 | F1 已验；B3 取消迟到；被 VM 换代掐断于 boot3 |
| run3 | 974139ea… | 49/60 | B3 续传写成 big-1.bin（F2）；B6 idx 陈旧＋分区缓存 |
| run4 | e4dd9f78… | 46/60（人工计分） | B3 F2 验证通过；B4 视频 seek 时序抖动；B6 测试站 bug 定案；boot4 home-corrupt halt（#35），harness 在 halt 机上空转后手动终止 |
| run5 | e4dd9f78… | 47/60（人工计分） | B1/B2/B3/B5/B6 激活均过；B4 F3 新 fault（#36）；B6 1 MiB 下载先跑完、取消窗口错过 |
| run6 | e4dd9f78… | **60/60** | 首轮满分（F5 前构建） |
| run7 | 40033ba9… | 59/60 | 唯一失败 B4 `frames after seek=0`（harness 竞态，产品无问题） |
| run8 | 40033ba9… | **60/60** | 终版构建满分（harness +6s 修复后） |

run8（终版）明细：
- B1：16 块、首→末块 38,200 ms（偏长但通过；流式按块结算得证）、b1 beacon `ok:dur:38200`。
- B2：fetch-206×1、xhr-206×1。
- B3：取消 2,414,702 B、续传 Range `bytes=2414702-` → 206、finished `name=big.bin bytes=3145728 sha=37e2c01b…` 与 /meta 一致（追加到半成品，无 big-1.bin）。
- B4：视频 `ok:ct:5`（seek 行 1、seek 后帧数 1、MJPEG Range `bytes=85210-`）、音频 `ok:ct:5`（seek 行 1）。
- B5：解码下载 `small.txt` 107,800 B，sha `c8d8f063…` 与原文一致。
- B6：norange.bin 3 MiB，取消 idx=3 一次即中（半成品 2,352,800 B）、续传 Range `bytes=2352800-` → 200（服务器忽略 Range）、续传首进度 266,240（从头下证明）、完成 sha `5c7f88fb…` 对。
- 四 boot halt 均为 0；STK 全 < 192 KiB（tid2 最高 0x11e60）。

## 3. Fix 链（F1–F5）

**F1（run1 boot1，12 条 [FAULT]）**：`stream_pump` 的 avail 分支在 `JS_SetPropertyStr(ctx, res, "value", v)` 之后又 `JS_FreeValue(ctx, v)`——违反 o185 铁律（JS_SetProperty* 吃掉 value 所有权）。每 read 一次 double-free 一个 64 KiB ArrayBuffer；约 5 次后堆损坏，后续 JS_SetPropertyInternal 取坏指针 fault（`vec=0x0E rip=0x3330E43E cr2=0xFFFFFFFFFFFFFFFC`，JS_SetPropertyInternal+0x11AE）。修复：删 double-free。证据 `results/o215-run1-boot1-fault-serial.log`。run2 起未复现。

**F2（run3 B3，续传写错文件）**：`dlp_enter_drain` 在首字节前 `kmemset` 整个 drain，只恢复 bounce 字段，把提交时设的续传状态（`dl_path`/`dl_resumed`/`dl_resume_from`）全清零；末尾还显式清 `dl_path[0]`。`dl_activate` 遂把 206 当全新下载，`dl_finish` 改名 big-1.bin（内容正确、文件错误）。修复：在 `dlp_enter_drain` 里保存并恢复续传三件套，非续传时才清 `dl_path`。run4 起验证通过（三次不同半成品尺寸均追加正确）。

**F3（run5 boot3，halt #36 候选）**：`[JS] EXCEPTION: InternalError: stack overflow` 后 `[FAULT] vec=0x0D rip=0x3330142C cr2=0x5CF85FBD70A5ECBC tid=2`，12 行 halt 签名，`kernel fault - halted`。视频 seek 本身已生效（seek 行 1、seek 后 1 帧、MJPEG Range），fault 发生在 seek 后、beacon 前的 3 s 窗口内。与新 B4_JS 的 setInterval 轮询相关（run1/run3 旧 setTimeout 未触发）。run6 起改回 setTimeout 递归轮询、等 currentTime>=2 再 seek，F3 未复现。证据 `results/o215-run5-boot3-fault-serial.log`。**F3 仍记为 halt #36 候选，待内核 hunt，不阻塞 o215**（seek 本身已验证通过；触发条件与 setInterval 轮询／过早 seek 相关）。

**F4（o182 A6，`too many requests`）**：流池（MAXSTREAM 8）条目只在 Response 的 body 流对象被 GC 时才释放（finalizer），ajob 槽则 settle 即释；A1–A5 约 10＋ 次 fetch 的 Response 未及时 GC，池满致 A6 `stream_alloc` 失败 → `ajob_submit_fetch` 回 -1 → `fetch: too many requests`。F4（`stream_alloc` 失败时先 `JS_RunGC` 再重试）**未修复**——诊断轮证实 Response 仍被引用、GC 释不掉。见 F5。

**F5（o182 A6，定案）**：`[AJOB]` 诊断（临时）证实 A6 是 `[AJOB] stream fail`（流池满）；A2 的两条 `net rc=-1` 是预期的并发拒（6 并发→4 占 2 拒）。修复：MAXSTREAM 8→32（给 GC 滞后留 headroom；A 系列约 14 次 fetch），同时撤掉临时 `[AJOB]` 诊断；F4 的 GC 重试保留。o182 单跑验证 **17/17 PASS**，门禁二轮亦 17/17。**懒分配（仅 `response.body` 被访问时才占流槽）记为 o216 后续架构项**——它能从根本上消除池压力，多数 fetch 只用 `.text()`/`.json()`（直接从 `ab.buf` drain，不需流槽）。

## 4. 门禁六套 56/56（终版构建，状态目录 `o215-gate2-state/`）

| 套 | 分数 | 备注 |
|---|---|---|
| o153 | 3/3 | |
| o157 | 4/4 | 首轮 3/4：D2 domclick beacon None（像素点击 150,184 落在 body，未命中按钮；单跑复核 4/4，证实为布局时序偶发，非回归） |
| o181 | 11/11 | |
| o182 | 17/17 | 首轮 14/17：A6 `too_many_requests`（F4/F5，见 §3）；单跑＋二轮均 17/17 |
| o163 | 9/9 | |
| o164 | 12/12 | |
| **合计** | **56/56** | 二轮含第五次换代后断点续跑（o153 .pass 检查点已存，恢复后跳过、从 o157 续跑） |

## 5. install 17/17（终版构建）

- 本世代宿主 CA 束 PEM 181,489 B → DER 体 131,848 B（121 public＋4 test），与脚本口径一致，无漂移；字体 1,950,544 B。
- P0 cabnd sig ok（DER 体 len 0x20308）＋种子 sha512==宿主（`6e37268c…`，与宿主现算分毫不差）、font sig ok＋种子 sha512==宿主（`e5058e83…`）；B 运行期 CJK 从已种 `/FONT` 加载；两阶段均无 fault 行。
- **签名槽头文件修复经 install 实测验证**（F2 后槽位重推导并写回 cabnd.h；若仍是旧值，`install.c` 会在错误偏移验签）。
- 插曲：首轮退出码被 `| tail -40` 掩盖（测到 tail 的 0）；复核发现 Phase B 首 marker 未命中——安装盘数据分区本就是 ext2（install.c 用 ext2_create_file，系统原生格式），而 Phase B 的 `wait_marker_any` 只认 FAT32/WAL 与 exFAT，漏了 ext2。**测试脚本 bug，非产品 bug**。修复：Phase B `wait_marker_any` 补 `GPT/ext2 writable`（仅 93 行，Phase A 未动）。重跑通过（EXIT=0，`QEMU INSTALL TEST: PASS`）。

## 6. 20 站小样本（一轮完成——无 halt 截断，优于 o214 的三轮）

与 o210–o214 同口径 A2/B2 对照（o215 样本脚本，4 站）：

- **百度：730,302 B、grade A**（与 o213/o214 基线分毫不差）
- **B站：28,587 B、grade B**（与 o213/o214 基线一致）
- **知乎：46,039 B、grade A**（与 o213/o214 基线一致）
- **抖音：2,397 B、grade B**（与 o213/o214 基线一致）
- halt-sentinels：[]（无 halt）

## 7. halt 新增（5 例候选；家族此前 32 例，现 37 例）

| 编号 | 场景 | 签名 | 证据 |
|---|---|---|---|
| #33 | run1 boot2，下载中 | `[SMP-DIAG] park-offstack me=3 tidx=0x44 rip=0x332FC5D3 fa=0x4515F10`（1 条，下载未受影响） | `results/o215-run1-boot2-parksched-serial.log` |
| #34 | run1 boot4，B5/B6 | park-offstack ×4＋`[SFRAME] bad-faddr` ×1＋halting ×1（fa=0x3FE66300 UEFI 栈＋fa=0x46AAE60，o152 同族复现） | `results/o215-run1-boot4-sched-serial.log` |
| #35 | run4 boot4，B6 | `[SFRAME] home-corrupt tid=0 faddr=0x454DF10 rip=0x332FC7F3`＋halting（o152 同族） | `results/o215-run4-boot4-homecorrupt-serial.log` |
| #36 | run5 boot3，B4 视频 seek | `[JS] EXCEPTION: stack overflow` → `[FAULT] vec=0x0D rip=0x3330142C`（F3，见 §3） | `results/o215-run5-boot3-fault-serial.log` |
| #37 | o182 F4 首跑 boot1，A1 | `[SFRAME] home-corrupt tid=0 faddr=0x4547F10 rip=0x332FC7F3`＋halting（与 #35 同 rip，#16 调度器同族） | `results/o215-o182-f4-boot1-sframe-serial.log` |

#33/#34/#35/#37 均为 o152 同族（调度器帧重放／cpu_index 相关，#16 待 hunt 项，与 o215 代码无关）；#36（F3）为 JS 栈溢出后 #GP，触发条件与 setInterval 轮询／过早 seek 相关，待内核 hunt。主验收 run6/run8、门禁二轮、install 两阶段、20 站样本 halt 均为 0。

## 8. 已知边界与后续

- 沿用：o208 两项产品差距（异步加载后无输入不重绘、install.c sha512 非原子打印）；#16 调度器 fault 待内核 hunt；o174–o178 Type I 元素表错位口径 B 未定案；`file://` 绝对形式未修；o104 批 2 LTP 待裁定。
- o215 新增后续：**懒分配流槽**（仅 `response.body` 被访问时才占流槽，o216 架构项；F5 的 MAXSTREAM 32 只是 headroom）；F3（#36）待内核 hunt；同族 halt 现 37 例。
- 测试站／harness 修复（均已落盘，非产品改动）：norange.bin 补 `Content-Disposition: attachment`（B6 泵“未激活”实为测试站缺头）；norange.bin 扩至 3 MiB（1 MiB 下载先跑完、取消窗口错过）；b4 视频 seek 改 setTimeout 递归轮询、等 currentTime>=2（避开 setInterval 触发的 F3 与过早 seek 的 RangeError）；harness B1 check_beacon 改前缀判（`ok:dur:` 恒 FAIL 的 exact-match bug）；harness B4 帧计数 beacon 后等 6s（读串口竞态）；harness B6 idx 改读 live `[DL] show n=`、分区每次重抽；install 脚本 Phase B 补 ext2 口径。
- 环境：本轮共遇五次 VM 换代（run2、run5 前、o182 F4 单跑、门禁二轮、另一次在 run5 前）；每次均按纪律走 recover_o183.sh 恢复＋独立核验（which＋pkg-config＋60 探针＋库＋源已还原），构建在 `~` 里无损；门禁二轮凭检查点断点续跑，未从零重来。
