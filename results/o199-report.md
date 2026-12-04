# o199 — 多标签核心

- 日期：2026-11-12
- 基线：o198 收官构建 `dc31cab0…`（5,960,704 B）
- 终版构建：**`66252235…`**（`66252235115ec72ca19439baf2576b867bd5a1b777dcc651e41f4b1b71d434fd`，5,965,312 B，+4,608 B）
- 签名槽：CABND **0x5acc90** / FONT **0x5acd10**（RVA 0x5ae090/0x5ae110；各比 o198 移动 +0x1200）
- 定版口径：`results/o196-assessment.md` §3 的 o199 行

## 1. 实现要点（browser.c）

标签结构（`TAB_MAX 8`）：

```c
tab_t { url[2048], title[128], hist[HIST_MAX] (o197 hist_rec_t), hpos, hcount, scroll, used }
```

全局：`tabs[TAB_MAX]`、`ntab`、`cur_tab`、`g_tab_magic`（`TABPERSIST_MAGIC 0x54414231u "TAB1"`，显式初始化——.bss 不清零）。

### 分片决策表

| 状态 | 归属 | 说明 |
|---|---|---|
| `cur_url`、标题、滚动位置 `scroll_lines` | 每标签 | 切换时保存/恢复 |
| 历史栈 `hist[HIST_MAX]`（`hist_rec_t`：URL 256B＋标题 64B＋时间 u32） | 每标签 | 复用 o197 结构与语义（`about:` 永不入栈、前进分支截断、满 64 左移丢最旧） |
| 全局 `hist[]/hpos/hcount` | 活动标签的镜像 | o197 的 `hist_push`/`hist_save`/`hist_load`/`show_history_page` 零改动；每次切换/新建/关闭后调 `hist_save()`，`/WEBDATA/HIST.DB` 恒等于活动标签栈；重启后历史＝最后活动标签的栈 |
| 页面体（DOM/`els[]`、JS 运行时、表单内容、媒体进度） | 按需重载，不分片 | 切换时 `browser_load(url)` 重新取回并重建。**诚实口径：重载即重载，不声称保留页面状态** |
| 媒体流（`vids[]`/`auds[]`、`media_tab`） | 全局共享，不分片 | `layout()` 开头已有全部媒体关闭逻辑；切走即停，切回重载后从头播，不做每标签媒体快照 |
| 异步传输（fetch/XHR/WS 槽） | 全局共享，不分片 | 切换后完成时在当前加载页的 JS 上下文里结算（已知边界，边缘情形） |
| Cookie jar、localStorage、书签 | 全局共享 | 符合浏览器语义；书签/历史持久化落盘口径与 o197/o198 相同 |

### 标签栏与交互

- 标签栏 24px，从内容区切：`ctop = by+34` → `by+58`，内容高 `h-24-34-18` → `h-24-58-18`（500px 窗口下内容区 424→400px，与 o196 §4.5 的预算一致）；页面背景 rect 由 `ctop-6` 改为 `ctop-2`。
- 单元格宽 `(w-40-26)/ntab`（下限 40px）；活动标签高亮 `0x00304858`、其余 `PANEL_C`；标题取 `tab_label()`（活动标签优先 live `pagetitle`、其次保存的标题、否则去 scheme 的 URL，截到 `(cellw-20)/8` 字符）；每格右端 16px 为关闭 "x" 区；右侧 "+" 新建按钮（26px）。
- 点击分发：在工具栏带（ry 4..28）与内容区之间插入标签栏带 ry 34..58：点格＝切换、格右 16px＝关闭、"+"＝新建；`ctop` 同步改为 58。滚动条区与内容行映射随 `ctop` 走，无另改。
- 键盘：Ctrl 判定为 `(mods & 0x11) != 0`（keyboard.c `cur_mods()`：bit0=lctrl、bit4=rctrl）；Ctrl+T 新建、Ctrl+W 关闭当前、Ctrl+Tab 循环切换——**在 editing 分支之前处理**，否则会被当作地址栏输入字符。已核实 desktop.c `wm_capture_key` 不拦截 Ctrl 键，W_BROWSER 活动时直通 `browser_key`。
- 新标签：`about:start`、空历史栈（`hpos==hcount==0`）。关最后一个标签：重置为 `about:start`、保留该标签（浏览器无窗口关闭路径，只有 X 按钮）。关中间标签：左移数组；关活动标签时激活同位标签（末位则前一位），关非活动标签时活动索引相应调整；关闭不保存被关标签的状态。8 个上限：第 9 个新建被拒，状态行写 "Tab limit reached (8)"＋串口 `[TAB] limit` 行。
- 诊断行：`[TAB] new n= cur=`、`[TAB] close idx= n= cur=`（关闭最后一个标签时为 `[TAB] close last -> reset n=1`）、`[TAB] switch cur= scroll= url=`（scroll 为恢复后的值）、`[TAB] limit n=`。
- `browser_ensure`：`hist_load()`/`bkm_load()` 之后调 `tab_state_ensure()`（tab0 镜像已加载的持久历史），再 `browser_load("about:start")`。

未动：net.c / fetch / 取回路径；播种（install 不跑）；布局解析（20 站不跑）。无新增 .c 文件（build.py 清单不动）。

补丁：`~/workspace/.scratch-o61/o199/patch_tabs.py`（9 段，全 assert、逐段落盘、锚点 grep 已验证）。
签名槽推导：`~/workspace/.scratch-o61/o199/derive_sig_off_o199.py`（fresh map＋marker 字节搜索＋节头三法一致；`tools/build_map_scratch.py` 已删除；`src/cabnd.h` 两行 #define 已更新；plain build.py 重建后用 fresh map 再推导一次，偏移不变）。

## 2. 主验收（run1）

- Harness：`tools/qemu_o199_test.py`；测试站 `~/workspace/.scratch-o61/o199-site/`（:19901，5 个长页 t1a/t1b/t2a/t2b/t3.html，各 100 行 `<p>`＋h1）。
- 几何（窗口 (110,46)、w=840）：标签栏绝对 y 104..126（中心 115）；cellw = 774//ntab；"+" 中心 x = 110+8+ntab*cellw+13；后退 (127,84)、前进 (161,85)、地址栏 (300,85)。
- **RESULT: 30/30 PASS**（单 boot，新盘；全部首轮一次通过，无复跑）。
- 关键行（`o199-run1-state/harness.log`）：
  - tab0 导航 t1a→t1b；Ctrl+T→tab1 导航 t2a→t2b；Ctrl+T→tab2 导航 t3、PgDn×3。
  - 点 tab0：`switch=(0, 0, t1b)`；后退→t1a、前进→t1b。
  - 点 tab1：`switch=(1, 0, t2b)`；后退→t2a、前进→t2b。
  - 点 tab2：`switch=(2, 149, t3)`——滚动 149 恢复。
  - 点 tab1 的 "x"：`close=(1, 2, 1)`（n=2、cur=1，即原 tab2）。
  - Ctrl+Tab→`(0, 0, t1b)`；再 Ctrl+Tab→`(1, 149, t3)`——滚动 149 **精确**恢复。
  - 点 "+"：新标签 about:start，n=3。Ctrl+T×5 填满到 8 个；第 9 个 Ctrl+T：`limit=True no_new=True`。Ctrl+W：`close=(7, 7, 6)`。
- 串口 `[TAB]` 行与上述逐一对应（switch 两次 scroll=0x95=149；`[TAB] limit n=00000008`）。
- `[STK]`：tid1 24,104 B（0x5e28）、tid2 1,896 B、tid3 4,696 B，均 < 192 KiB。
- halt 八模式扫描：**0**。mon 命令失败：0。QEMU 零残留。

## 3. 门禁六套

状态目录 `~/workspace/.scratch-o61/o199-gates-state/`，`run-chain.sh`，`CHAIN_EXTRA_TOOLS="go rustc"`。

| 套件 | 链 1 | 链 2（复跑） | 终态 |
|---|---|---|---|
| o153 表单提交 | 1/3 FAIL | 3/3 PASS | ✅ 3/3 |
| o157 DOM/XHR | 3/4 FAIL | 4/4 PASS | ✅ 4/4 |
| o181 落盘 | 11/11 PASS | 跳过（.pass） | ✅ 11/11 |
| o182 真异步 | 17/17 PASS | 跳过（.pass） | ✅ 17/17 |
| o163 TLS 1.2 | 9/9 PASS | 跳过（.pass） | ✅ 9/9 |
| o164 TLS 1.3 | 12/12 PASS | 跳过（.pass） | ✅ 12/12 |

### 链 1 两项失败的定性（非产品 bug，harness 标定陈旧）

o153 两次表单提交与 o157 D2（domclick）全部失败，串口证据相同：

```
[CLICK] rx=0000005A ry=0000005A li=00000001 best=00000002 tag=h1 onclick=N via=line
```

(200,160)/(150,160) 的点击落在第 1 行（h1），而提交按钮在第 2 行。根因：两套件的页面内点击 y=160 是按旧 `ctop=34` 标定的；o199 的标签栏把内容区下移了恰好 24px（`ctop` 34→58），按钮的屏幕 y 变为 160+24=184。产品行为正确——点击确实落在了它该落的旧位置，只是页面内容整体下移了。o157 的 D1（JS `el.click()`，不走鼠标）与 X1 均通过，佐证只有鼠标点击坐标受影响；o181/o182/o163/o164 只点地址栏与桌面，不受影响。

### 标定修复（仅改测试，不动产品）

- `tools/qemu_o153_test.py`：`seat_click(mon, 200, 160)` → `(200, 184)`，两处（assert 计数 2）。
- `tools/qemu_o157_test.py`：`seat_click(mon, 150, 160)` → `(150, 184)`，一处（assert 计数 1）。
- 偏移量 +24px 是标签栏带来的精确内容位移，注释已写明（"o199: +24px, tab bar moved content down (ctop 34->58)"）；语法已核验。
- 链 2 从 `.pass` 检查点续跑：o153 3/3、o157 4/4，六套全部落 `.pass`。

### halt 扫描

八模式（park-offstack、bad-faddr、SFRAME、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、[FAULT]）在主验收 run1 串口与全部 8 份门禁串口（o153/o157/o163/o164/o181 boot1+boot2/o182 boot1+boot2）中均为 **0**。本轮无同族 halt 新例（第 14 例 o197 probe2、第 15 例 o198 门禁 o182 候选仍未定案、不阻塞）。

## 4. 轮次账

| 轮次 | 结果 | 备注 |
|---|---|---|
| 主验收 run1 | 30/30 PASS | 首轮一次通过 |
| 门禁链 1 | 4/6（o153 1/3、o157 3/4） | harness 标定陈旧，非产品 bug |
| 门禁链 2（续跑） | 6/6 | o153 3/3、o157 4/4 |

install 未跑（不改播种）；20 站未跑（不改取回/布局）。

## 5. 已知边界 / 遗留

1. **切换＝重载**：表单未提交内容、媒体播放进度、JS 运行时状态不随标签保留（诚实口径，见 §1 分片表）。
2. 异步传输槽全局共享：切换后完成的 fetch/XHR/WS 在当前加载页的 JS 上下文里结算；边缘情形，不另行设计。
3. 跨重启的标签会话恢复明确不做（o196 §5）：重启后回到单标签 `about:start`；`/WEBDATA/HIST.DB`＝最后活动标签的栈。
4. 不做：标签分组/固定/搜索、隐私/无痕模式、扩展/插件、书签/历史同步。
5. **门禁 harness 的页面内点击坐标与内容高度耦合**：今后任何改动内容区高度的布局变更，都须复核 o153/o157 的硬编码 y（本次 +24px 即为此例）。o199 自身 harness 的几何是按新布局算的，不受影响。
6. o197 的 `file://` 绝对形式同病未修（已知边界），本步未动。
7. WS 泵两处 consume 不发 ACK（o193 记账）与 o187 静默冻结等既有遗留不变。

## 6. 文件与证据

- 报告：`~/workspace/longos-419/results/o199-report.md`（本文件）
- 补丁：`~/workspace/.scratch-o61/o199/patch_tabs.py`；签名槽推导：`~/workspace/.scratch-o61/o199/derive_sig_off_o199.py`
- 检查点：`~/workspace/.scratch-o61/o199/checkpoint.md`
- Harness：`tools/qemu_o199_test.py`；测试站：`~/workspace/.scratch-o61/o199-site/`（:19901）
- 主验收：`~/workspace/.scratch-o61/o199-run1-state/`（RESULT.txt 30/30、harness.log、boot1/serial.log；大盘已清）
- 门禁：`~/workspace/.scratch-o61/o199-gates-state/`（chain.log、六份 .pass、每套件 .log；各套件 state 目录串口已留、大盘已清）
- 终版构建：`build/BOOTX64.EFI`，sha256 `66252235115ec72ca19439baf2576b867bd5a1b777dcc651e41f4b1b71d434fd`，5,965,312 B
