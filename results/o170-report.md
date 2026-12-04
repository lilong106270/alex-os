# o170 报告：CSS 布局第三步——Flex 真布局

- 日期：2026-11-08（CST）
- 基线：o169 终版 `e2fbd78a…`
- 终版构建：**`2de86c3bb86400f75fe475ffbaf6a61ec79832d77a3e0f8f5ae144d58cae2f8c`**（build/BOOTX64.EFI）
- 改动范围：仅 `src/browser.c`（flex 机制＋点击分发＋行内盒几何）；新增验收站 `~/workspace/.scratch-o61/o170-site/server.py`（:18096）与验收脚本 `tools/qemu_o170_test.py`
- 验收结论：**本步验收 74/74 PASS；硬门禁 o153 3/3、o157 4/4、o163 9/9、o164 12/12 全过**；附加回归 o169 43/44（唯一 FAIL 是 o169 旧断言「flex degraded=1」被本步按设计作废，见 §6）

## 1. 两遍法选型与代价

渲染器是流式单遍（行流物化），flex 需要先知道全部子项主轴尺寸才能定行/分配剩余空间，与单遍相冲突。本步选型＝**prescan 计划表＋共享行落位**（与 o169 表格同构）：

- **第一遍（计划）**：flex 容器开启时（`fx_container_begin`，在 `box_block_open` 之后调用），对容器 inner HTML 做一次 prescan：逐直接子元素以 `style_for`（父＝容器样式）＋`style_resolve` 算出计划项（grow/shrink 定点 ×100、basis/width/height 已解 spec、margin/padding/border/min/max、align-self）；无定值时用 `fx_measure` 做 max-content 估计。随后 `fx_finalize_row`/`fx_finalize_col` 一次性算完每物品的行号、x、主轴 content 尺寸（列向还算 cross 宽与 x）。
- **第二遍（落位）**：真实 parse 到达每个物品时，`box_begin` 的物品分支直接采用计划几何（x/cw/def_h），`fx_item_begin` 把物品内容写到与表格单元格相同的共享行上下文（`in_cell`/`cur_cell_bcol`/`tbl_row_cx`/`tbl_shared_end` 全局组，fx 帧 save/restore），物品的 y 由 flex 行顶决定；行结束时 `fx_line_close` 按 align 做 stretch 拉高或整子树 dy 平移。
- **代价**：①子树被扫两遍（prescan 原子消费＋真实 parse），O(n) 两遍，常数约 2×；②`fx_measure` 是全树唯一的递归（深度上限 6、小帧），其余布局仍全迭代——栈纪律不破（[STK] 见 §5）；③prescan 用 `style_for` 无 JS patch，物品自身盒的 padding 等仍按真实样式走，只有主尺寸按计划——JS 动态改 flex 物品尺寸不进计划（偏差项 §7）；④物品数上限 MAXFITEM=24、嵌套深度 FX_DEPTH=4，溢出走记账（§4）。

## 2. grow/shrink 分配口径

- 行向：每行先以 base（flex-basis → width → measure 的顺序，min/max 钳制）贪心分行（wrap 时按 outer 宽累计）；行内 free = 容器 content 宽 − Σouter − gap×(n−1)。
- free > 0 且 Σgrow > 0：按 `free × grow_i / Σgrow` 整数分配，余数逐个 +1 给 grow>0 的物品（文档序），再 min/max 钳制；**grow 优先于 auto margin，auto margin 优先于 justify**（与 CSS 一致）。
- free < 0：shrink 按 `need × (shrink_i × base_i) / Σ(shrink×base)` 比例扣减（shrink 缺省 1，即 ×100 定点 100），再钳制。
- justify（无 grow/auto-margin 消费时）：center 取 free/2、flex-end 取 free、space-between extra=free/(n−1)、space-around unit=free/n（lead=unit/2）、space-evenly unit=free/(n+1)（lead=unit）；整数截断与验收期望同口径。
- 列向：仅当容器有确定高且全部物品主尺寸确定时做同样的纵向分配（lead 以 spacer 物化、extra_between 以物品间 spacer 物化）；否则物品按自然流堆叠，被请求而无法兑现的 justify/grow 计 flex-part（§4）。
- flex 简写：`flex:1` → grow 1/shrink 1/basis 0%；单长度 → 1/1/该长度；`none` → 0/0/auto；`auto` → 1/1/auto。gap：row 向主 gap 取 column-gap、行间 gap 取 row-gap，列向反之。

## 3. 横排机制（flex 与 inline-block 共用）

两种横排走同一条「行内字节区间 → 像素」定位机制（`line_text_px` 按字节区间计宽）：

- **flex 行**：物品盒的 x/主尺寸由计划表直接给出（§1）；物品内的行内元素（如按钮）用 xoff 定位：其包含块（物品盒）的 cx ＋ 自锚点盒开始以来在本行发射的字节的像素宽。锚点字节基址在 `fx_item_begin` 回绕共享行后重取（物品的 `box_begin` 发生在回绕之前，其原始 bx0/line0 不可靠——这是本步踩到并修掉的一个真 bug，见 §6）。
- **链接**：el 新增 link 索引，行内盒取 links[] 记录段的精确几何（多行链接取记录段，导航行为不变）。
- **普通流 inline-block**：box 新增 `bcol0/bcol1`（元素内容在本行的起止字节偏移，起于 box_begin、止于 pop_elem，均读**实时**字节数 `slen(lines[cur_line])`——`linelen[]` 只在 flush 时赋值，流式期恒 0，这是本步另一个真 bug 的根源）。后处理对单行行内元素按字节区间定 x/宽：一排 inline-block 因此逐个落位（验收 ibA/ibB/ibC x=0/80/160）。

## 4. 点击新路径与回退策略

`browser_click` 改为两相（[CLICK] 诊断行尾追加 `via=box|line`）：

1. **盒相**：页面点 (px, py) 对全部 els 盒做包含测试，取面积最小者（并列取后注册者）；胜出者有 onclick/handler 才分发。
2. **回退相**：盒相无可分发者时，走 o157 的旧行跨度挑法；但若胜出元素位于横向分区内（其盒祖先链上有 table-cell 盒或父盒为 flex 容器），且 px 落在其盒 x 范围外，则**拒绝**该胜出——共享行上行跨度分不清兄弟物品，不加守卫会把点在物品 A 空白处的点击误派给物品 B 的 handler。
3. o157 的校准点击（点在 button 行上、文字之外）在本 rig 实测走盒相命中（`via=box`，button 盒由 bcol 区间定宽）；保留回退相是为几何缺失的老页面兜底。

flex 记账口径（真实反映缺口）：`flex_deg` 只计整容器回退块流者（fx 栈深超限、物品溢出且零匹配）；新增 `flex_part` 计数部分兑现项：reverse 方向（按正向排）、column wrap（按 nowrap）、baseline（按 flex-start）、img/input 物品（无盒不 flex）、物品溢出但部分匹配、列向定高分配因 auto 高物品跳过。[CSS] 诊断行扩展为 flex_used>0 或有 part 时也打印，并追加 `flex-part=K`。

## 5. 门禁与验收结果

验收站五页（justify 五档＋space-evenly＋gap、grow 比例/basis+grow/shrink/wrap＋row-gap、column 三态、align 四态＋align-self＋文本物品＋inline-block 行、flex 内按钮点击＋负控），断言主走串口 [BOX] 数值（根宽 RW=784 由转储回读、期望 RW 参数化同口径整数算术），截图仅 GOP-only 非空抽检。

| 套件 | 结果 | 备注 |
|---|---|---|
| o170 验收（qemu_o170_test.py） | **74/74 PASS** | justify x 逐项、grow 228/456 数值、wrap 第二/三行 y、column lead/extra/grow、align dy、ib 行 x、按钮 via=box、负控不误派 |
| o153（表单） | 3/3 PASS | |
| o15
...[truncated 2700 chars]