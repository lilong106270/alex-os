# o169 报告：CSS 布局段第二步——单位体系＋display 语义化＋表格真布局

基线：o168 终版 `bf56dca8…`（开工核对一致）。终版构建 **sha256 `e2fbd78a0949ad0b3a7544fcf0b338e215fb378c904b99eabdc3caac7702aa7f`**，EFI 5,382,656 B（o168 为 5,362,688 B，+19,968 B 文件增量；静态增量主要在 BSS：cdelta +72 B/条，crule 内含 2 个 cdelta → +144 B/规则 ×1024 规则 ≈ +144 KiB 规则池，外加 tbls 表格状态约 2 KiB）。

改动全部在 `src/browser.c`（三段补丁脚本逐 hunk assert 落盘：/tmp/o169_patch.py、o169_patch2.py、o169_patch3.py；一处插入顺序修正与 prescan depth 修正单独留痕于构建过程）。

## 1. 单位体系

长度规格统一打包为 int spec＝(单位码<<28)|值×10（一位小数，33.3%/12.5em 不丢精度），-1 未设、-2 为显式 auto（width/height 用）。`parse_len()` 统一解析（拒绝负数、拒绝无单位非零数；裸 0 合法），`len_resolve()` 统一求值。cdelta 的 width/height/margin 四边/padding 四边全部由 px 字段迁为 spec 字段，新增 minw/maxw/minh/maxh、fs_l、lh_l、mlauto/mrauto、fspx；parse_decls/parse_box4（→parse_box4s）/delta_init/delta_apply/style_for UA 默认全部随迁（UA 的 h1–h6/p/blockquote 边距改写为 px spec 字面量；h1/h2 另补 font-size spec 32/24px，与原 scale 口径一致）。

### 单位口径表

| 单位 | 求值口径 |
|---|---|
| px | 原值 |
| pt | ×4/3（CSS 96dpi 绝对单位比；72pt＝96px 验收过） |
| %（width/min/max-width、**margin/padding 全部四边**） | 相对**包含块内容宽**（CSS 2.1 常规，上下边亦然） |
| %（height/min/max-height） | 相对包含块**确定高**（父盒 def_h：父 height 可解才有）；父高 auto 时 height 按 auto、min 按 0、max 按无约束 |
| em | 元素**自身**计算字号；但 font-size 属性内的 em/% 相对**父**字号（CSS 规则） |
| rem | 根元素计算字号（默认 16px；文档 html 元素带 font-size 时更新） |
| vw | 页面视口宽的 1%——视口宽＝根内容宽 cols_w×8（布局期赋值 g_vp_w） |
| vh | 固定 600px 参考视口高的 1%（布局层不知窗口高，UA 窗口约 740px；常量口径，明示） |
| line-height | 长度照上；无单位数＝字号倍数（新支持）；em/% 相对自身字号 |

### em 的映射口径（本树字号只有两档位图字）

字号改为**双轨**：计算字号 fspx 按 CSS 精确求值并逐元素保存（继承链经 sstack 传递、style_resolve 在 push 时以父字号为基求值），em/rem/% 链与 line-height 全部用精确 fspx；字形渲染仍量化到既有两档位图（fspx≥22→scale 2，否则 1，沿 o41 阈值）。即"量是精确的、字是两档的"——`font-size:2em`（16→32px）验收表现为行高 32 的 scale-2 行，`width:10em` 在 20px/10px 字号下精确得 200/100px（验收 u3/u4c）。

### min/max 与 margin auto 实现要点

- min/max 钳制在 box_begin（宽：max 先钳、min 后钳，冲突时 min 胜，CSS 2.1 口径）与 box_block_close（高：def_h 在 box_begin 已钳；auto 高在 close 时再钳）落地。验收：min-width 180 胜 100px、max-width 150 胜 300px。
- margin auto 真实现：box_begin 先以确定边（auto 记 0）算暂定宽并钳制，再把包含块剩余空间分给 auto 边（双 auto 平分、单 auto 全得），重算 x。触发条件：块盒且宽度确定或被钳制。验收：200px 盒在 784 宽下 x=292（harness 按根宽参数化断言）、`margin:0 auto` 简写＋边框盒 x 按 (RW−204)/2 落位且 GOP 截图红边顶边长 ≈204px。
- **确定高参与流推进**（本步新补的衔接点）：box_block_close 以一条 spacer 把流推进到 max(内容底, y+h)，height 大于内容时后续兄弟正确落在其下（验收 u12 h=50 后 u13 y=226 精确衔接；此项 o168 时只有盒高无流推进，属本步补齐并在此明记）。

## 2. display 语义化与分派结构

- disp 枚举扩展：7=table、8=table-row、9=table-cell（style_for UA 层给 table/tr/td/th 默认值，作者 display 可覆盖）。parse 支持 table/table-row/table-cell 取值。
- **布局分派点＝`box_begin()`**：函数开头按 computed display 分派——table-cell 且处于活动行内走单元格几何分支；flex(3)/grid(4) 在此计数 degraded（o168 在 parse_content 的临时记账已删除，串口 `[CSS] display:flex degraded=… display:grid degraded=…` 格式不变）并按块盒降级；table/table-row 经 `pend_tbl_hook` 交 parse_content 在 box 落位后调 tbl_table_begin/tbl_row_begin。**o170 的 Flex 实现就接在这个 switch 点**：给 disp==3 加一条真布局分支、去掉计数即可，parse 侧与盒地基不用再动。
- inline-block：定宽（spec 可解）时盒宽＝规格宽（胜过内容，验收 ib3 规格 60 胜 64px 文本）；无规格时 box_begin 置 cw=0 标记、布局后处理按内容 shrink-to-fit（ib2 "HELLO"→40px）。**偏差**：inline-block 的横向精确定位仍走 o168 后处理口径（x 取父内容 x、同行并排位置不逐个排布），多 inline-block 同行横排的精确 x 留 o170 与 Flex 一并处理；本步做到"规格宽/内容宽＋独立成行形态"的常用面。

## 3. 表格真布局

机制（共享行模型）：table 状态栈 tbls[4]（嵌套表压栈、全局行状态 save/restore）。

- **列宽算法（固定布局优先）**：`<table>` 开启时 prescan 原始文档（深度感知，嵌套表跳过）取 `<col>` 规格（width 属性/style，span 展开）与**首行**各单元格 width（style width 优先于 width 属性，% 按 table 内容宽）。定宽列先占，余量由 auto 列均分（余数逐列 +1、每列下限 8px）。**auto 布局（按内容估算列宽）未做**：无内容测量通道，全 auto 表格即均分——口径明示，验收 t2 两列均分（392/392@根宽 784）。
- 单元格走通用布局路径（td/th 为块盒，内容可含块/行内/嵌套表）；同行单元格**共享行索引**：单元格按 (cell_cx−row_cx)/8 字节列在共享行上填充对齐，后开单元格 rewind cur_line/page_y 回行首各自写、flush 取行高 max、linex 固定为行内容 x。行关闭时行高＝各单元格外高（pt+bw+内容+pb+bw）最大值，全部单元格盒 h 统一到该值，流推进到行底。验收：600px 表 150px/25%(=150)/auto(300) 三列、首行 A1 在 150 宽折 2 行、三单元格 y 同为 0、h 同为 32，第二行 y=32，表 h=48——逐项命中。
- colspan 支持（宽＝所跨列和、列游标跳 k；验收 s1 跨 2 列 cw=400、后随定宽列 x=400）。rowspan **未支持**（单元格留在本行，记账偏差）。
- border 按 **separate 口径**（零间距，邻接边框简单并置）；单元格竖直 padding/border 只计入行高、不进共享行流；单元格文本渲染实际为 vertical-align:top（共享行模型所限）——三点均明示。
- 畸形 HTML 恢复：新 td/tr 或 </tr>/</table> 到来时先隐式关闭未闭合的单元格/行（tbl_close_cell_if_open / tbl_close_row_if_open）；无表上下文的 td/tr 按普通块盒流式排布不崩。

## 4. 与 o168 保留项的衔接（margin 旧语义）

**不动。** box_block_open/close 的物化规则原样保留（margin-top 仅在前一行有内容时物化、顶部块无顶 margin、margin-bottom 按 pre-padding 行状态判定）——只是数值来源由 px 字段换成 spec 求值（% 化/em 化的 margin 走同一物化规则）。o153/o157 的点击坐标前提（200,160 等）不依赖新单位，且两套门禁在本步构建上实测通过（下节），即为"坐标仍成立"的实证。margin 的百分比/em 值在老页面上此前是被 px_val 拒收丢弃、本步起生效——这是预期内的语义增益，门禁页不含此类声明。

## 5. 验收与门禁（全部实测）

- **o169 本步验收 44/44 PASS**（tools/qemu_o169_test.py，GOP-only rig，对照站 ~/workspace/.scratch-o61/o169-site/server.py :18097）：单位页 17 项几何＋截图红边 1 项、表格页 13 项几何、display 页 8 项、健康 3 项＋启动 1 项＋三页加载 3 项。关键数值：u1 50%→392@784、u3 10em@20px→200、u4c 10em@继承 10px→100、u5 min 胜 180、u6 max 胜 150、u7 auto 居中 x=(784−200)/2、u8 50vh→300、u9 padl 10%→78/cw 706、u10c 嵌套 %→196、u11 72pt→96、u12 h=50 与 u13 y=226 衔接、u14 2em→行高 32；表格列宽/行高/colspan 如上节；ib1/ib2/ib3＝120/40/60、#gone 无盒、flex/grid degraded=1/1。
  - 第一轮 20/44 的三组失败均已定案并修正：①期望按根宽 800 写死——本 rig 实际 cols_w=98（根宽 784），引擎数值自洽，harness 改为按转储根宽参数化（**订正 o168 报告隐含口径：o168 的 400px 为定宽、从未实证根宽 800**）；②prescan depth 初值（content 已在表内，应为 1）；③确定高流推进缺失（本步补齐，见 §1）。复跑 44/44。
- **硬门禁全过**：o153 **3/3 PASS**、o157 **4/4 PASS**（首轮页面全过，无重跑）、o163 **9/9 PASS**、o164 **12/12 PASS**；验收全程零 FAULT/SFRAME/park-offstack/halting；[SWIN] window 行正常（lo=34140000 hi=34399000，与 o165 口径一致）。
- **[STK] hwm**：验收场 tid1 max **0x4540**（样本 0x2AD8/0x4540×4）——明显低于 o168 的 0x9148 基线：该基线是「JS 同步导航嵌套」页型（o168 cascade/bigcss 页带 beacon 脚本跳转），o169 三页无脚本、无同步嵌套导航，故水位低是页型差异、无异常超出；门禁场 o150/o157 页的 tid1 水位 0x14D38 为其自有页型口径，与 o151 修复后历史一致。

## 6. 保留/偏差项（如实记账）

1. vh 为 600px 常量参考（不知真实窗口高）；vw＝根内容宽（与 cols_w 同步，非物理 1280）。
2. inline-block 同行横排的精确 x 定位未做（留 o170）；定宽/内容宽与成行形态已做。
3. 表格：rowspan 未支持；border-collapse 未做（separate 口径）；单元格竖直 padding/border 不进共享行流（计行高）；vertical-align 实际 top；全 auto 表格均分列宽（无内容估算）；display:none 的首行单元格仍在 prescan 占列（布局侧跳过，后续单元格列位与 CSS 严格口径有偏差，罕见）；pre 模式文本在单元格内不走列填充对齐；宽字符（UTF-8 双宽）参与填充时字节列与显示列有偏差（填充按字节计）。
4. % height 依赖父盒确定高（def_h 链），父高 auto 时按 auto——与 CSS 一致口径，但 def_h 不跨"父为 auto、中途被 min-height 撑高"等间接情形传播。
5. 负 margin 不支持（parse_len 拒负数，与 o168 一致）；`margin:auto` 的竖直方向按 0（CSS 同）。
6. flex/grid 仍记账降级（真实现 o170/o173，分派点已备，见 §2）。

## 7. 证据路径

- 验收串口：results/o169-acceptance-serial.log（44/44 轮）
- 验收日志：~/workspace/.scratch-o61/o169-run2.log（44/44）、o169-run1.log（20/44 首轮，失败定案见 §5）
- 门禁日志：~/workspace/.scratch-o61/o169-gate-o153.log、o169-gate-o157.log、o169-gate-o163.log、o169-gate-o164.log
- 验收站与 harness：~/workspace/.scratch-o61/o169-site/server.py、tools/qemu_o169_test.py
- 状态目录（大盘镜像已清、只留 serial/截图）：~/workspace/.scratch-o61/o169-state、o169-run1-state
- 收尾核查：pgrep -x qemu-system-x86 ＝ 0
