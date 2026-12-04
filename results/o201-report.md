# o201 页内查找 — 收官报告

- **基线**：o200 收官构建 `ba26a284…`（5,991,424 B）
- **终版构建**：`f4c816a5cab02a176bec8a9cc4e2848858b09c152854cbe9f4c5212785efa8d9`（5,995,520 B，+4,096 B）
- **签名槽**：CABND `0x5b4290` / FONT `0x5b4310`（fresh map RVA `0x5b6090`/`0x5b6110`＋marker 字节搜索＋PE 节头换算，三法一致；`.data` VA `0x5b6000` raw `0x5b4200`；各较 o200 值 +0x1000）
- **口径**：o196 评估稿 §3 的 o201 行定版；install 不跑（不改播种）、20 站不跑（不改取回/布局）
- **检查点**：`~/workspace/.scratch-o61/o201/checkpoint.md`

## 1. 实现要点（browser.c 仅改一文件）

**查找条位置。** 画在底部状态行（不切内容区高度，o153/o157 套件页面内点击 y=184 的标定不动；本步未改内容区高度、无需复核那两套件的硬编码 y）。Ctrl+F 打开、Esc 关闭；Enter/F3 下一个、Shift+Enter/Shift+F3 上一个；工具栏式 "<" / ">" 按钮与 "x" 关闭按钮也在查找条上（窗口系坐标：标签 x+8、输入框 x+56..356、计数 x+366、"<" x+440、">" x+470、"x" x+500；点击 rx<530 时吞掉、不落入内容点击，rx>=530 走原有滚动条/内容逻辑）。

**与评估稿的一处有意偏离：查询缓冲不用共享的 `editbuf`，改用独立 `findbuf[128]`。** 共用会互相覆盖地址栏编辑态（地址栏正在编辑时开查找条、或反向，都会丢对方的输入）；复用的是 `basc()` 输入路径与地址栏同款裁剪 idiom，不是 editbuf 本体。`find_open_bar()` 每次清空查询（新查询从头输）。

**匹配与计数。** 沿 `lines[]` 顺序、大小写不敏感整行匹配（`find_matches[FIND_MAX_MATCH 256]` 存命中行号，`find_total` 不封顶计数——超 256 行的页面计数仍准、跳转目标只存前 256 个）；计数显示 "N/M"；无结果印 `[FIND] notfound <query>` 并在条内提示。`find_jump` 只在查询变化时才重扫（`find_last_scan`＋`find_rescan_if_needed`）：否则每次 F3 都会因 `find_scan` 重置 `find_idx` 而回到首个匹配——此 bug 在写补丁前已识破并修掉，未进构建。`find_edit` 分支每键击实时 `find_scan`（计数实时更新）并清旧高亮。

**高亮与还原。** 命中行 `linebg[]` 临时着色 `FIND_HL 0x00E8D800`（黄色）；每 render 重断言一次（`find_apply_hl()` 在 render 的 `clamp_scroll` 后——`layout()` 会重写 `linebg[]`，不重断言高亮会被布局刷掉）。关闭路径：`find_close()` 把 `linebg[find_hl_line]` 擦回保存的 `find_hl_saved`（o115 光标重绘教训：关闭必须擦回底色、不留残影），并印 `[FIND] close hcount=<hex> line=<hex> bg=<hex>` 供 harness 断言还原（bg 为还原后的 linebg，须 ≠FIND_HL）。任何页面加载在 `browser_load_inner` 顶调 `find_close()`（单钩子）关条；查找不改历史（`[FIND]` 行带 hcount 供 harness 断言恒定）、不改滚动之外的状态、查找条本身不进入历史栈。任意点击先使 `find_edit=false`（查找输入框点击分支再置 true）。

**串口诊断行**：`[FIND] open hcount=`、`[FIND] jump <cur>/<total> line=<hex> hcount=`、`[FIND] notfound <query>`、`[FIND] close hcount= line= bg=`、`[FIND] empty`。

**补丁落点**（脚本 `~/workspace/.scratch-o61/o201/patch_find.py`，9 段全 assert 命中、落盘后逐锚点 grep 复核；终版行号）：S1 find 块插 `browser_load_inner` 前（browser.c:7676 起，`FIND_HL`/`findbuf[128]`/匹配表/状态量均在此）；S2 `find_close()` 在 `browser_load_inner` 顶（:7826）；S3 `find_apply_hl()` 在 render 的 `clamp_scroll` 后（:8738）；S4 状态行尾改 `find_open` 分支（:8915 一带）；S5 `browser_click` 入口 `find_edit=false`（:9236）；S6 find-bar 点击带（:9264 一带，"x" 按钮 :9266）；S7 Ctrl+F（:9455，`browser_key` 的 Ctrl 分支、编辑分支之前）；S8 `find_edit` 分支（:9457 一带）；S9 `find_open` 未聚焦分支（:9501 一带，Esc 关条）。

**签名槽偏移。** browser.c 改动使布局 +0x1000：`src/cabnd.h` 四处同步更新——`CABND_SIG_OFF 0x5b3290→0x5b4290`、`FONT_SIG_OFF 0x5b3310→0x5b4310`，`CABND_SLOT_RVA`/`FONT_SLOT_RVA` 同步修正为 map RVA `0x5b6090`/`0x5b6110`（此前 SLOT_RVA 与 map 差 0x1000 且全树零引用，属陈旧死定义，一并正本）。三法：fresh map（`build_map_scratch.py` 现生成、用完即删）查 `cabnd_sig_slot`/`font_sig_slot` RVA；marker 字节搜索（64 零字节＋0xA5/0x5A 尾）：CABND 唯一命中 `0x5b4290`、FONT 命中 `0x5b4310`（另有一处 `0x55c4a6` 的 64 零＋0x5A 假阳性，在 .data 外、不与 map 一致，排除）；PE 节头换算（`.data` VA `0x5b6000` raw `0x5b4200`）：`0x5b4200+(0x5b6090-0x5b6000)=0x5b4290`、`0x5b4200+(0x5b6110-0x5b6000)=0x5b4310`。三法逐一相同。cabnd.h 更新后重建，终版 marker 复核未动（CABND 唯一 `0x5b4290`、FONT `0x5b4310`）。

## 2. 主验收 RESULT

新 harness `tools/qemu_o201_test.py`（单 boot，测试站 `~/workspace/.scratch-o61/o201-site/` `:20101`，`long.html` 80 个 `<p>` 行，"apple" 仅在 4 行：第 5 行 "Apple trees…"、第 12 行 "The APPLE harvest…"、第 30 行 "She sliced an apple…"、第 55 行 "An apple a day…"；宿主 `grep -ci apple` = 4，文件行 6/13/31/56；标题/H1 均为 "Find Test Page" 不含 apple）：开浏览器→导航长页→Ctrl+F→输 "apple"→Enter/F3 逐个命中→到末尾回绕→Shift+F3 回上一个→点 ">" 按钮→Esc 后着色还原→查不存在的词→Esc；halt 八模式扫描。

| 轮次 | 构建 | 结果 | 备注 |
|---|---|---|---|
| **run1** | `f4c816a5…` | **19/19 PASS** | 首轮一次通过，无返工 |

run1 明细（`~/workspace/.scratch-o61/o201-run1-state/RESULT.txt`，串口 `boot1/serial.log` 106,524 B）：

| # | 检查 | 结果 |
|---|---|---|
| 1 | 浏览器打开 | True |
| 2 | 导航 /long.html | loaded=True fetched=True |
| 3 | Ctrl+F 打开查找条 | True |
| 4 | 打开时 hcount 读到（=1） | True |
| 5 | 输 "apple"+Enter → 1/4，行 10 | jump=(1, 4, 10, 1) |
| 6 | F3 → 2/4，行 24（>10） | jump=(2, 4, 24, 1) |
| 7 | F3 → 3/4，行 77（>24） | jump=(3, 4, 77, 1) |
| 8 | F3 → 4/4，行 152（>77） | jump=(4, 4, 152, 1) |
| 9 | F3 回绕 → 1/4，行=首行 10 | jump=(1, 4, 10, 1) |
| 10 | Shift+F3 → 4/4，行=末行 152 | jump=(4, 4, 152, 1) |
| 11 | 点 ">" 按钮 → 1/4，行=首行 10 | jump=(1, 4, 10, 1) |
| 12 | Esc 关闭：hcount 不变、line=首行 10、bg=0x18242E（≠FIND_HL） | close=(1, 10, 1582126) |
| 13 | Ctrl+F 再次打开 | True |
| 14 | 输 "zzzznomatch" → `[FIND] notfound zzzznomatch` | True |
| 15 | Esc 关闭：hcount 不变（line=-1、bg=0，无高亮） | close=(1, -1, 0) |
| 16–18 | STK 各 tid <192 KiB | tid1 0x5ff8 / tid2 0x6528 / tid3 0xf98 |
| 19 | halt 八模式计数 | 0 |

注：命中行号是布局行（10/24/77/152，单调递增），不是源码行——每 `<p>` 占多布局行，harness 只断言相对顺序与回绕。`hcount` 全程为 1（查找不改历史，实证）。`[FIND]` 串口行与 harness 逐一对应（open hcount=1、7 条 jump、2 条 close、1 条 notfound）。大盘已清（只留 RESULT.txt、harness.log、boot1/serial.log）。

## 3. 门禁六套（终版 `f4c816a5…`）

独立状态目录 `~/workspace/.scratch-o61/o201-gates-state/`，`CHAIN_EXTRA_TOOLS="go rustc"`，2026-11-13 07:37–08:18 发车：

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS（单跑复核，见 §5；链内 10/11） |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |
| **合计** | **56/56** |

## 4. 轮次账

| 步骤 | 结果 |
|---|---|
| 派工 15:16：发车自检全过（which 齐；pkg-config 3.24.41/2.42.10/6.4.2/1.6.0；/tmp 探针全套、wlkeymap 64755 B；QEMU 0） | 通过（当时） |
| 源码锚点复核＋补丁 9 段落盘（`patch_find.py`）＋测试站/harness 写就 | 完成 |
| 构建首试：VM 换代，`clang` 不在 PATH，构建失败（盘上 EFI 未动，仍为 o200 构建） | 被换代打断 |
| 恢复：`recover_o183.sh`（先读两脚本确认只做整行换源＋apt 补装＋还原源），RECOVER_RC=0/RUNTIME_RC=0/DEV_RC=0；**独立核验**（which 齐、pkg-config 四项合基准、wlkeymap 64755、探针 60 个 p*bin＋手工 p172–175bin/p174ibin/p175svcbin/p138nfbin、/tmp/gotest 在位、QEMU 0） | 恢复属实（不以脚本尾行 RECOVERY-ALL-DONE 为准） |
| 构建 `a9d4d9ad…`（5,995,520 B）→ fresh map 重推签名槽 → cabnd.h 更新 → 终版构建 `f4c816a5…`（同尺寸，marker 复核未动） | 完成 |
| 主验收 run1 | **19/19 PASS**（首轮） |
| 门禁链（41 分钟） | 5 套首轮全绿，o181 10/11（见 §5） |
| o181 harness 修＋单跑复核（约 9 分钟） | **11/11 PASS** |

期间 VM 换代 1 次（构建时），恢复 1 次，均无裁决损失。o201 全程 QEMU 串行（同一时刻绝无两场 QEMU）；每轮后 `pgrep -x qemu-system-x86` 为 0。

## 5. o181 链内 10/11 定案：harness 时序假阴，非产品回归

链内 o181 唯一失败项：B2 `beacon lsread: none`（persist-basic 11 项之 1）。定案过程（串口＋站点日志双证据）：

1. **产品侧全对**：boot2 串口证明 ls-read 页 JS 正常执行（`[WEBDATA] ls load ok n=00000001`、`JS_Eval-done`），beacon 导航已提交（`[BROWSE] open …/beacon?test=lsread&result=pass`，URL 含 `result=pass`——localStorage 读到 'yes' 才拼出 pass）。
2. **beacon 取回在 harness 检查之后才完成**：站点 `requests.log` 全程无 lsread GET（最后写入为 `GET /ls-read.html`，07:56:50）；客机串口末尾才出现 beacon 导航的 settle 行。harness 在 ls-read 导航后只固定 `time.sleep(2)` 就查 beacon——JS 求值＋异步泵提交＋TCP＋HTTP 在 TCG 负载下要 7–9 秒，2 秒必跑输。
3. **同病前科**：o200 已在 B1 侧修过一模一样的问题（注释原文："beacon nav goes through the async pump; poll (was a fixed 2s sleep -- too short under TCG load, B1 failed with the beacon fetch still in flight)"），B1 改 30×1 秒轮询后全绿；**B2 侧仍是固定 2 秒**，本轮撞上同一坑。
4. **settle 迟到一拍是既有 artifact**：boot2 的 `[BROWSE] loaded bytes=00000129`（0x129=297）是 ls-read 页本身长度——settle 在 JS 已提交下一导航后一拍才处理上一导航的完成（boot1 同款：beacon 导航槽位先印 330、44 字节的 beacon 体随后才到）。o200 已知的 settle 时序行为，不影响功能，未修。

**处置**：按 o200 的 B1 同款修 harness（`tools/qemu_o181_test.py` B2 处：固定 2 秒改 30×1 秒轮询，锚点唯一、注释写明缘由；产品代码零改动），单跑复核 **`RESULT: 11/11 PASS`**（`B2 beacon lsread: BEACON test=lsread result=pass`；B2 STK 0x5ff8；halt 0）。链内 10/11 不计为产品失败，门禁终态 56/56。o181 单跑状态目录 `~/workspace/.scratch-o61/o181-persist-basic-state/`（大盘已清，串口保留）。

## 6. halt 扫描

- 主验收 run1：八模式（park-offstack、bad-faddr、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、SFRAME、`[FAULT]`）计数 **0**。
- 门禁链：o181 两 boot 0、o182 两 boot 0；其余套件链内 RESULT 全绿、无 halt 报告。同族 halt 仍为 17 例（o200 止），本步零新增。

## 7. 已知边界 / 遗留

- **行级匹配**：命中按整行计——同一行内多处出现只计一行、只跳一行；行内精确高亮未做（着色是整行 `linebg[]`）。
- **匹配表上限**：`find_matches` 存 256 条；命中行超 256 的页面，跳转只覆盖前 256 个，`find_total` 计数仍准。
- **单页查找**：只沿当前页 `lines[]`；导航/重载/新标签都会经 `browser_load_inner` 顶的 `find_close()` 关条（跨页查找未做）。
- **大小写不敏感**是定版口径（与评估稿一致）；未做"区分大小写"开关与"全词匹配"开关。
- **与评估稿的偏离**：查询缓冲用独立 `findbuf[128]` 而非复用 `editbuf`（见 §1），属有意改动。
- **o200 settle 迟到一拍**（§5 第 4 条）：导航完成行比 JS 提交的下一导航晚一拍，settle 印前一页长度；既有行为，未修。
- **签名槽偏移**：每改布局须重推导（本步 CABND/FONT 各 +0x1000，见 §1）。
- **不属本步**：o202 页面缩放、o203 外壳段收官回归（下一批）；`file://` 绝对形式 o200 已修；图形文件选择器仍挂账（o196 评估未列入 o197–o203）。
- **未跑项**：install（不改播种）、20 站（不改取回/布局），与口径一致。
