# o197 历史持久化＋历史页 — 收官报告

- 终版构建：`94b77127…`（`94b7712750de6dc318a1e98b5fce6b368eb0a438002538542638bb4f3b712e6c`，5,956,608 B）
- 主验收：**run3 60/60 PASS**（`~/workspace/.scratch-o61/o197-run3-state/RESULT.txt`，187 B，重读核验一致）
- 门禁六套：**56/56 PASS**（o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12）
- 签名槽：CABND 0x5aaa90 / FONT 0x5aab10（fresh map 三法一致；fix1/fix2 均未移动布局）
- 结论：**收官**。历史持久化＋历史页落地；后退/前进语义不变；门禁全绿。

## 1. 实现要点（browser.c，o196 评估稿 §3 o197 行定版口径）

- 记录结构 `hist_rec_t { url[256], title[64], ts u32 }`（324 B，自包含——o199 每标签一份历史栈时直接复用同一结构；不提前做多标签）。
- `hist` 10→64 条（`HIST_MAX 64`）。`hist_push`：`about:` 永不入栈；前进分支截断（`hpos < hcount-1` 时 `hcount = hpos+1`，后退/前进语义其余不变）；满 64 条时左移丢弃最旧一条再追加；`ts = rtc_epoch_now()`（u32 秒）；标题由页面 `pagetitle` 在 load 后回填（script 导航导致记录移位时按 URL 校验，不误填）。`hpos == hcount` 表示当前页不在栈内（重启后显示的未记录 `about:start`）。
- 持久化复用 o181 的 `webdata_save`/`webdata_load` 口径：`/WEBDATA/HIST.DB`，magic `HST1`＋版本＋SHA-256；启动（`browser_ensure`）读回，导航后写回；`hist_save` 有 `hist_loaded` 守卫（首次加载前永不覆写磁盘）；损坏文件回退空态。POST 提交走同一 `hist_push`＋回填＋保存；下载不入栈（既有行为不变）。
- `about:history` 合成页：倒序列表（最新在前）、每条为可点击链接、首行 `Clear history` 链到 `about:history-clear`（先清后重显）；`about:history-clear` 走 `hist_clear()`＋重显。看历史页本身不产生记录、不截断前进分支。
- 诊断行：`[HIST] load ok|load corrupt, empty|load no file, empty|show n=|cleared|save FAILED`。

### 验收中修掉的两个真 bug

- **o197-fix1（resolve_url 不放行 `about:`）**：点击 `Clear history` 后串口出现 `[BROWSE] open about:history/about:history-clear`——o189 的 `resolve_url` 只放行 http(s)/ws(s) 绝对形式，`about:history-clear` 被当作相对 URL 拼到基 `about:history` 后面。修法：绝对形式放行分支加 `about:`（与 http(s)/ws(s) 同款待遇）。`file://` 有同类缺口（START_HTML 的 `file:///README.HTM` 链接在 about:/http 页上同样会被拼坏）——本次未修，记为已知边界（见 §6）。
- **o197-fix2（条目整行包进 `<a>`）**：run1/run2 的条目点击两次失败——点击命中 `<p>` 而非 `<a>`（run2：`li=3 best=p-clear`，无导航），而 Clear 链接（`<a>` 为 `<p>` 唯一子元素）两次均 `via=box` 可靠命中。根因是条目链接文字只有标题、` ts=…` 在链接外，且 `<p>` 的 margin-top/bottom 以 spacer 行落盘（h1 占 0–1 行、Clear 在 2 行、Clear 的 margin 行在 3 行、条目文本行自 4 行起）。修法：整行（标题＋` ts=`＋时间戳）包进 `<a>`，使 `<a>` 成为 `<p>` 唯一子元素，与 Clear 链接同形；点击坐标随之定为 newest=(150,190)、clear=(150,160)（x=150 点进链接文字内，box-pick 直接命中 `<a>`；x=700 的行跨 fallback 会误触/漏触）。

## 2. 主验收（harness `tools/qemu_o197_test.py`，测试站 `~/workspace/.scratch-o61/o197-site/` :19701，12 页 p01..p12）

run3（fix2 构建 94b77127…，状态目录 `~/workspace/.scratch-o61/o197-run3-state/`）：**60/60 PASS**。

| boot | 内容 | 结果 |
|---|---|---|
| boot1 | 导航 12 页（逐项对标题/取回）→后退链 11 步→前进链 11 步→历史页示 12 条→host 侧 debugfs 读 HIST.DB 验 12 条记录 URL/标题/ts | 全过；HIST.DB 12 条 URL 顺序、标题、ts 单调均对（ts 例 1794486084/1794486112/1794486141） |
| boot2 | 重启后历史页仍 12 条→点击最新一条打开 p12→历史页示 13 条→点 Clear history 后 0 条→host 侧 HIST.DB 0 条 | 全过；点击行 `[CLICK] li=4 best=6 tag=a via=box`（打开）、`li=2 best=4 tag=a via=box`（清空） |
| boot3 | host 侧毁 HIST.DB（rm＋写 64 字节 0xAA，o181 口径，写后验垃圾落地）→重启回退空态示 0 条 | 全过 |

- halt 八模式扫描（park-offstack、bad-faddr、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、SFRAME、[FAULT]）：三 boot **全 0**。
- `[STK]`：三 boot tid1 峰值均为 0x5df8（24,056 B），未越 192 KiB 上限；tid2 0x768、tid3 0x1048/0x1238/0x1048。
- QEMU 零残留；每轮裁决后大盘镜像已清（run3 状态目录现 2.3M，只留 serial.log＋RESULT.txt＋harness.log）。

## 3. 门禁六套（run-chain，`CHAIN_EXTRA_TOOLS="go rustc"`，状态目录 `~/workspace/.scratch-o61/o197-gates-state/`）

| 套件 | RESULT |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

合计 **56/56**，6 枚 `.pass` 齐。附带观察：o181 套件的盘上出现 HIST.DB（1016 B，与 COOKIE.JAR/LS.DB 并列）——o197 的导航写回属预期行为，o181 本身 11/11 未受影响。

install 未跑（不改播种）；20 站未跑（不改取回/布局）。

## 4. 轮次账

| 轮次 | 构建 | 结果 | 说明 |
|---|---|---|---|
| run1 | 6c07f494…（fix1） | 57/60 | 3 项失败全系 harness 点击坐标错（CLICK_NEWEST y=160 打在 Clear 行→click_open False、nav_hist(13) False、click_hist False），非产品 bug；其余 57 项全过 |
| run2 | 6c07f494… | 无裁决 | 被运行时重启杀断于 boot3；boot1 全绿、boot2 click_open 在 (150,175) 仍 False（li=3 是 Clear 的 margin 行）；CLICK_CLEAR=(150,160) 二次证实有效 |
| probe（click） | 6c07f494… | 坐标标定 | h1 占 0–1 行、Clear 在 2 行、Clear margin 行在 3 行；并抓到 fix1（见 §1） |
| probe2 首跑 | 94b77127…（fix2） | 中断 | 同族 halt 第 14 例（见 §5），p04 导航途中停机；探针未完成 |
| probe2 重跑 | 94b77127… | **WIN: 190** | 12/12 导航全一次过、历史页 12 条；y=190 首击即中（`li=4 best=6 tag=a via=box`，p12 打开）；halt 全 0 |
| run3 | 94b77127… | **60/60 PASS** | 见 §2 |

环境：轮次之间一次 VM 换代，工具链按既定模板恢复（`~/workspace/.scratch-o61/o183/recover_o183.sh`；独立核验：工具齐、pkg-config 对基准 gtk 3.24.41/gdk-pixbuf 2.42.10/Qt6Widgets 6.4.2/xkbcommon 1.6.0、wlkeymap 64755 B、RUNTIME_RC=0/DEV_RC=0——末尾 RECOVERY-ALL-DONE 只作参考，不作门控）。本世代导航偏慢（单页约 25–40 秒），run3 全程约 21 分钟。

## 5. halt：同族第 14 例（probe2 首跑，未定案、不阻塞收官）

- 现象：probe2 boot1 在 p04 导航打字途中停机：`[SFRAME] home-corrupt tid=00000000 faddr=000000000467FF10 rip=00000000335459E3 live_rip=00000000335459E3 live_rsp=000000000467FFC8 saved_rsp=000000000467FFC8 state=00000001`，随后 `[SFRAME] halting`。
- 定性：`home-corrupt` 是 o174 报告明列的同族哨兵之一（H3：帧 park 后 home 被他 CPU 改写；o152 起的校验：`frame_sum(home) != home_sum` 即停机）。RIP 精算为 `kernel_main+0x3`（fresh map 换算：SWIN base 0x333D6000，RVA 0x16F9E3）——受害者是 BSP idle 线程 th[0] 本人。live_rip/live_rsp 与 saved 一致、校验和不合，说明被改写的是帧内其他字——与 H3 机制一致。
- 与本步的关系：故障点在地址栏打字途中，history 页尚未打开；p01–p03 的 `hist_push`/`hist_save` 均已正常完成。o197 代码不是触发点。
- 计数：run1/run2 六 boot、probe2 重跑一 boot、run3 三 boot——共十 boot 零 halt；此例为 o197 测试期间唯一一次 halt，记为同族第 14 例（o173-run1、o176、o178 门禁、o184 run1、o186 run1、o190 20 站 run1 等十三例之后）。
- 证据：串口存档 `~/workspace/longos-419/results/o197-probe2-halt-serial.log`（157,410 B，2,598 行）。按 o174 口径如实立档、不阻塞收官。

## 6. 已知边界 / 遗留

- `resolve_url` 不放行 `file://` 绝对形式（与 fix1 的 `about:` 同病；START_HTML 的 `file:///README.HTM` 链接在 about:/http 页上会被拼坏）。本次未修——o197 只需 `about:`；修 `file:` 须另评估图片/脚本等取回路径对 `file:` 的处理，留后步。
- 历史上限 64 条，满时丢弃最旧（未验收 64 条边界——12 页验收未触顶；o199 多标签复用同一结构时建议补测满栈行为）。
- 历史页无逐条删除、无搜索（页内查找属 o201 范围）；无时间分组（仅倒序＋时间戳）；标题缺失时回退显示 URL。
- 时间戳为 epoch 秒（`rtc_epoch_now()`），无本地时区换算；重启后 `about:start` 本身不入栈（`hpos==hcount` 语义）。
- o197 未改取回/布局/播种，故 install 与 20 站未跑；签名槽偏移随布局重推导已成定式（现值 CABND 0x5aaa90 / FONT 0x5aab10）。

## 7. 文件

- 报告：`~/workspace/longos-419/results/o197-report.md`（本文件）
- 检查点：`~/workspace/.scratch-o61/o197/checkpoint.md`
- 补丁：`~/workspace/.scratch-o61/o197/patch_hist.py`（9 段）、`patch_fix1.py`（resolve_url）、`patch_fix2.py`（整行链接）
- harness：`tools/qemu_o197_test.py`；点击校准探针 `~/workspace/.scratch-o61/o197/probe_click.py`、`probe_click2.py`
- 测试站：`~/workspace/.scratch-o61/o197-site/`（:19701）
- 主验收状态目录：`~/workspace/.scratch-o61/o197-run3-state/`（RESULT.txt＋harness.log＋三 boot serial.log）
- 门禁状态目录：`~/workspace/.scratch-o61/o197-gates-state/`（chain.log＋6 枚 .pass）
- halt 串口存档：`~/workspace/longos-419/results/o197-probe2-halt-serial.log`
