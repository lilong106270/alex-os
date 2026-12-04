# o173 报告：Grid＋float＋文本小件＋20 站静态抽测（布局段收官步）

- 日期：2026-11-08
- 基线：o172 终版 `e52e9982…`（含 usb_diag 门控修复，开工核对一致）
- 终版构建：`4f551b63ecc7e97081e1a78489fb4e7dc5d700092136ec25087f4eb113b47671`（build/BOOTX64.EFI）
- 改动面：仅 `src/browser.c`（终态 6,642 行）
- 验收：`tools/qemu_o173_test.py` **55/55 PASS**（终版构建干净整轮 run16；[STK] hwm tid1=0x4960，与 o173 基线一致；全程零 FAULT/SFRAME/park-offstack/bad-faddr/halting，[SWIN] 正常）

## 1. Grid 真布局（display:grid 由降级转真实现）

与 flex 同构的两遍法：容器开启时 prescan 子物品量测入计划表（`gd_prescan`），按轨道落位到共享行（`gd_item_begin/end`、`gd_line_close`、`gd_container_end`），物品内容仍走既有行流（in_cell 共享行全局组，与表格/flex 同一套）。

- **轨道尺寸**：`grid-template-columns/rows` 支持 px、%、fr、auto、repeat()（展开）、minmax()（取 b 值计数记账）。spec 以 o169 的 len_spec 打包（unit 8=LU_FR，仅 grid 读）。列轨分配：定值先 resolve；auto 轨取单跨物品 max-content 最大值；fr 轨按权重分配剩余宽度（余数 +1 逐轨补）。行高：template-rows 定值优先；fr 行需容器定高，否则按内容；隐式行高按内容（行内物品 cross 最大值），`grid-gap/column-gap/row-gap` 生效。
- **落位**：四遍占用位图落位——双轴定值 → 定行 → 定列 → 行优先游标（auto-placement row）。显式放置支持 `grid-column/grid-row` 的起止线号与 `span N`（实现，非仅记账）。`justify-items` 支持 start/center/end（物品在轨道内偏移）；`align-items` 走共享行 cross 口径（stretch 把无定高物品拉到行高）。
- **容量与回退**：MAXGITEM 32、MAXGCOL 16、MAXGROW 32、GD_DEPTH 4；超容量/超深整容器回退块流并计数（[CSS] `display:grid degraded=` 为整容器回退计数，`grid=` 为真布局容器数，`grid-part=` 为部分降级计数，仅 >0 打印）。对照页实测 grid=7、degraded=0。
- **嵌套**：grid 内嵌 grid（gH）已验通（子容器在物品盒内再 prescan）。

## 2. float 绕排

单活动浮动模型（`flt_t`）：`float:left/right` 盒经 `float_begin` 量测（max-content 估计口径，不引入新递归）后贴边放置，后续文本行在 `emit_text` 词循环里按浮动盒边界收窄 wrap（左浮减 bcol、右浮以浮动左缘为界），`page_y` 越过浮动底后共享行恢复全宽。`clear:left/right/both`（`flt_clear_check`）把流推进到浮动盒底之下。浮动盒自身 seal 时回滚 cur_line/page_y 再由 close 统一推进。对照页实测：左右浮＋绕排＋clear 几何全对（[TXT] float=2 clear=1）。

口径注记：UA 规则 `p{margin-top:16px}` 在浮动旁不折叠（与 Chrome 的 margin 折叠不同）——grid3 对照页的期望值按此口径定，属本引擎既有 margin 语义，非 float 缺陷。

## 3. 文本小件逐项

| 项 | 结果 | 口径 |
|---|---|---|
| white-space: normal | ✅ | 既有折叠口径 |
| white-space: nowrap | ✅ | wrap 置 4096 禁换行；208B 行缓冲仍是硬顶（超长行被行缓冲截断，记账） |
| white-space: pre | ✅ | pre_mode 保留空白与硬断 |
| white-space: pre-line | ✅ | 硬断保留、空格折叠 |
| white-space: pre-wrap | 近似 | 按 pre 处理并计数记账（txt-part），不做软换行 |
| text-overflow: ellipsis | ✅ | 块收尾截行尾写 U+2026，tov 计数；对照页验通 |
| word-break: break-all | ✅ | 填满本行再断（像素实测两行均填满） |
| word-break: break-word / overflow-wrap | 等价 | 与既有长词硬断行为等价，未单列计数 |
| text-indent | ✅ | 首行偏移；像素实测口径＝缩进物化为独立槽位行、其后文本行 +32px 起（行流模型的等价实现，非行内首行偏移） |
| letter-spacing | ✅ | 每行像素偏移 linels[] 随行记录，渲染按位图字距展开；链接盒几何用 ls=0 近似（记账） |
| vertical-align | 部分 | 仅 sub/super（visy ±4px）实现并验通；baseline/top/middle 等按基线记账 |
| ::first-letter | ✅ | 经 seg 覆层上色/加粗/放大（仅 fg/bold/scale 生效，var() 不展开）；像素实测红墨命中 |
| ::first-line | ✅ | 同上通道，首行覆层；像素实测绿墨单行带命中 |

[TXT] 串口行汇总 float/clear/tov/nowrap/lsp/fl/fln 与各 part 计数，任一非零才打印。

## 4. 本步三个定案（两个产品 bug＋一个 harness 口径）

1. **fr 轨道物品宽恒 16（产品 bug，已修）**：len_spec 把 LU_FR 打包为带符号位负数（0x8000000A）；`gd_finalize` 列轨/行轨循环的 `spec >= 0` 守卫把 fr spec 误杀进 auto 分支、取量测宽 16。修法：两处守卫改为只比 unit 位段 `((spec >> 28) & 0xF) == LU_FR`（-1 的高 4 位是 0xF，不误判）。教训与 o172 的 :not() 槽位别名同族：打包整数的符号位必须在每个消费点显式处理。
2. **显式放置乱序物品高度 +16（产品 bug，已修）**：gD 中 d5 经 `grid-row:2;grid-column:3` 显式放置，解析序在 d4 之后、列却在 d4 之前。emit_text 共享行模式以 `linecol = 整行列数 − 本格 bcol` 衡量本格内容，d4 已把行写到 32 列，d5（bcol 20）被算出 linecol=12，误判溢出 wrap=10 → 对共享行触发一次假 flush_line，行高被记两行（物品 h=32、行 cross=32、容器 h=48、全页 +16）。表格/flex/自动落位的 bcol 单调递增，从未触发。修法：共享行新增 own-column 锁存（cl_line/cl_bcol/cl_base）——linecol 改从本物品在该行开始写的位置量起；单调场景下 cl_base==bcol、行为逐字不变（门禁 o169 系表格、o170 flex 全绿佐证）。遗留近似：乱序物品的**文本**仍按追加位置落在共享行上（可能偏出本格列区），盒几何与行高正确——记入剩余记账。
3. **grid3 全页 +16（harness 口径，产品无 bug）**：`<p>` 的 UA margin-top 16px 在浮动旁同样生效，harness 期望未计；[BOX] 全链自洽后按此口径改期望并加注，八项全 PASS。

另：pixel 页 break-all/text-indent 两项曾被判「未生效」，离线用 harness 同款算法重数 run8 的 ppm 后推翻——是 harness 簇索引错位，产品实际生效；索引按实测簇位修正后三项全 PASS。终版复跑（run16）pixel 三项直接全过。

验收中段另有一次流程事故：run4 期间被测构建被一次清理构建中途替换，grid3 出现整页灾变形态（fl1 w=784）；run5 同代码恢复 run2 形态，定性为流程事故非产品问题。此后每轮发车前单跑 build.py 核对哈希，未再发生。

同族 halt 第五例出现在 run1（grid2 导航打字期，签名与前四例一致：park-offstack＋bad-faddr=0x3FE66300，串口存档 results/o173-run1-halt-serial.log）；同构建其后 15 轮未复现，按既定安排在布局段收官后单列专步排查。

## 5. 20 站静态抽测（本地镜像口径）

口径同 o161 声明：宿主出网经代理＋证书中间人，公网逐站真握手不作判据；宿主侧抓取静态 HTML＋主 CSS 落本地镜像（上限 1,150,000 B），客机经本地镜像站（:18093）逐站打开，按「能打开且布局完成（盒数/行数/无 halt）／能打开但降级或内容薄／打不开」判读。镜像资产 `~/workspace/.scratch-o61/o173-sites/`，抽测脚本 `tools/qemu_o173_sites_test.py`，原始输出 `~/workspace/.scratch-o61/o173-sites.out`。

| 站 | 镜像字节 | 客机加载 | 布局（ms/盒） | 判读 |
|---|---|---|---|---|
| t01 baidu.com | 730,490 | 730,494（串口实证，加载两次） | 87,160 / 208 | **A**（harness 字节归属错记 0，串口校正） |
| t02 taobao.com | 93,269 | 93,007 | 32,310 / 162 | **A** |
| t03 jd.com | 686 | 548 | 13,620 / 4 | B（JS 壳，静态内容本就薄） |
| t04 bilibili.com | 28,587 | 28,587 | 0 / 1 | B（JS 驱动页，静态盒数 1） |
| t05 zhihu.com | 46,296 | 46,039 | 68,210 / 98 | **A** |
| t06 weibo.com | 9,486 | 9,486 | 0 / 4 | B |
| t07 qq.com | 126,700 | 126,610 | 163,480 / 459 | **A** |
| t08 alipay.com | 6,843 | 6,770 | 230 / 2 | B |
| t09 12306.cn | 1,480 | 1,480 | 0 / 2 | B |
| t10 douyin.com | 2,397 | 2,397 | 0 / 3 | B |
| t11 google.com | 223,034 | 222,096 | 1,150 / 107 | B（flex 降级计数 8） |
| t12 mail.google.com | 1,245,178→截断 1,150,000 | 1,150,000 | 6,100 / 101 | **A**（达抓取上限截断） |
| t13 github.com | 抓取失败（107 错误页） | 107 | 0 / 4 | B（镜像层失败：宿主侧超时/503，非客机问题） |
| t14 youtube.com | 966,385 | 966,039 | 14,320 / 207 | **A**（grid=1 真布局） |
| t15 wikipedia.org | 122,421 | 122,421 | 37,240 / 923 | **A** |
| t16 stackoverflow.com | 5,624（宿主 403 反爬页） | 5,624 | 0 / 5 | B（镜像即反爬页） |
| t17 goofish.com | 11,466 | 11,255 | 9,120 / 5 | B |
| t18 aliyun.com | 157,231 | 156,172 | 67,300 / 305 | **A** |
| t19 sanmina.com | 541,472 | 541,175（串口实证） | ≈330,280 / 799 | B（加载＋布局完成、无 halt；布局耗时超出 harness 等待窗被错记 C，串口校正） |
| t20 oracle.com | 3,987（宿主 403 反爬页） | 未判 | — | 未判（harness 归属错位吃掉其加载行；镜像本身只是反爬页） |

汇总（串口校正后）：**A 8 站、B 11 站、C 0 站、未判 1 站、HALT 0 站**。harness 的字节归属在 t01/t19/t20 三处错位（按导航前后偏移扫描 [BROWSE] 行，慢布局站的完成行被记到下一站名下），判读以串口原文为准——此为抽测脚本的记账缺陷，不影响客机结论，但下次抽测应改为按 URL 回显对账。

与 o161 对照：o161 时 20 站在**公网真握手层全灭**（当时 TLS 能力未解堵）；o163–o166 已把 TLS 1.2/1.3＋CA 真链验证补齐，本步在本地镜像口径下证明的是**布局引擎对真实站点静态快照的鲁棒性**——19/20 站完成加载＋布局、零 halt。**不宣称真实站点可在线使用**：公网逐站真握手、JS 驱动的动态内容、子资源全量加载均不在本步判据内。

## 6. 门禁与验收（终版构建 `4f551b63…`）

| 套件 | 结果 |
|---|---|
| o173 本步验收（run16，干净整轮） | **55/55 PASS** |
| o153 表单 | 3/3 PASS |
| o157 DOM 事件＋XHR | 4/4 PASS |
| o163 TLS 1.2 ECDHE | 9/9 PASS |
| o164 TLS 1.3 | 12/12 PASS |
| o170 flex（rectest 副本，旧 grid 降级断言已按 o173 语义更新） | 74/74 PASS |
| o171 定位/层叠/裁剪 | 43/43 PASS |
| o172 选择器/var/@media | 68/68 PASS |

全程零 FAULT/SFRAME/park-offstack/halting；[STK] hwm tid1=0x4960（与 o173 基线持平；o172 终版为 0x4890，本步 +0xD0 系 grid prescan 栈深，仍在 96KiB JS 栈限与 192KiB 线程栈内）。诊断代码（9 处 O173DBG）与调试期侧表（gd_side）在终版前全部删除并 grep 归零，删除后整轮复跑无回归——fr 模板直达路径（cdelta 结构体拷贝）定案无问题。另注：调试期对水平方向 len_resolve 调用统一传 cbh=-1 的改动保留在终版中；vert=false 时 cbh 不参与 % 基准计算，语义中性，如实记于此。

## 7. 布局段总收官小结（o168–o173）

- **o168 盒地基**：字符行排字机之上建 box_t 盒树（MAXBOX 1024）、CSS 规则池（512KiB/MAXRULES 1024）、style_for 级联、[BOX] 几何串口口径、点击行跨度。销账：无元素几何 → 有盒模型。
- **o169 单位/display/表格**：len_spec 打包单位体系（px/%/em/rem/vw/vh/pt）、display 分派收敛、表格真布局（列宽/跨列、共享行）。保留：vh=600 常量、auto 估算列宽未做、rowspan 未支持、valign 实际 top、% 高依赖定高、负 margin 不支持。
- **o170 Flex**：两遍法 prescan＋共享行落位、点击两相（盒矩形优先）。保留：reverse 按正向、column+wrap 按 nowrap、baseline 按 flex-start、img/input 不作 flex 物品、align 的 dy 不移共享行文本。
- **o171 定位/层叠**：position 四值、absolute/fixed 延迟二遍布局、包含块锚定、z 三趟绘制＋点击比较键、overflow 行粒度裁剪（o168「height 不裁剪」销账）。保留：sticky 未实现、表格/flex 内 abs/fixed 降级、嵌套 abs 包含块近似、fixed bottom 用 600px 参考高、无盒内滚动。
- **o172 选择器与级联补全**：组合子四族、复合选择器＋specificity 全局排序、属性选择器七算子、结构性伪类全族、var() 延后求值、@media（基准宽 784）、@import 原位合并、容量扩容（MAXEL 1024、MAXPATCH 256）。保留：动态伪类只计数、:not() 仅简单选择器、@media 仅 width 类条件、print 等媒体类型记账。
- **o173 Grid＋float＋文本**：见本报告 §1–§3。布局段至此收官：盒模型、单位、表格、Flex、定位/层叠、选择器/级联、Grid、float、文本小件全部从「字符行排字机」基线变为真实现或明确记账的近似。

## 8. 布局段剩余记账全集（o173 时点）

- Grid：rowspan 的行高并入首行轨（跨行物品不撑后续行轨）；fr 行在容器无定高时按内容高；minmax 取 b 值；auto 轨不计多跨物品；inline-grid 按块级 grid 处理；显式放置乱序物品的文本在共享行上按追加位置渲染（盒/行高正确，文本列位近似）。
- Float：仅单活动浮动（同段第二个浮动按流内排）；共享上下文内的 float 留在流内近似；img/input 浮动不支持。
- 文本：text-indent 在 table cell/grid/flex 物品内不生效，主流程口径为独立槽位行；letter-spacing 的链接盒宽用 ls=0 近似；nowrap 受 208B 行缓冲硬顶；pre-wrap 近似 pre；vertical-align 仅 sub/super；::first-letter/::first-line 仅 fg/bold/scale 生效且 var() 不展开。
- Flex/表格/定位（承 o169–o171）：reverse 按正向、column+wrap 按 nowrap、baseline 按 flex-start、img/input 不作物品；表格 auto 估算列宽未做、rowspan 未支持、valign top、border separate 口径；sticky 未实现、表格/flex 内 abs/fixed 降级 flow-part、fixed bottom 600px 参考高、overflow 无盒内滚动。
- 选择器（承 o172）：动态伪类只计数（[SEL] dyn-part）、:not() 仅简单选择器、@media 仅 width 类、@media print 等类型记账。
- 基础口径（承 o168/o169）：根内容宽 784；vh 按 600px 常量；margin auto/%/em/rem 之外的负 margin 不支持；UA 的 p margin 在浮动旁不折叠。

## 9. 证据路径

- 本步验收输出：`~/workspace/.scratch-o61/o173-run16.out`（55/55）、串口 `~/workspace/.scratch-o61/o173-run16-state/serial.log`
- bug 定位轮次：run13/run14 串口（DBGC 序列）`~/workspace/.scratch-o61/o173-run{13,14}-state/serial.log`、run15 输出（修复首验 55/55）
- 门禁输出：`~/workspace/.scratch-o61/o173-gate-{o153,o157,o163,o164,o170r,o171,o172}.out`
- 20 站抽测：`~/workspace/.scratch-o61/o173-sites.out`、串口 `~/workspace/.scratch-o61/o173-sites-state/serial.log`、镜像 `~/workspace/.scratch-o61/o173-sites/`
- 同族 halt 第五例：`results/o173-run1-halt-serial.log`
- 对照站：`~/workspace/.scratch-o61/o173-site/server.py`（:18094）；补丁脚本 `~/workspace/.scratch-o61/o173_patch{1..7}.py`（patch6＝linecol 锁存修复，patch7＝诊断/侧表清理）
