# o171 报告：CSS 定位与层叠（position / z-index / overflow）

- 日期：2026-11-08
- 步：P11 浏览器主线 · CSS 布局段第四步（承 o168 盒地基 / o169 单位与表格 / o170 Flex）
- 改动面：仅 `src/browser.c`（3,866 → 4,294 行）；新增验收 `tools/qemu_o171_test.py`＋对照站 `~/workspace/.scratch-o61/o171-site/`（:18095）
- 开工基线：P10 收官构建 `73e8e2d9…`（核盘一致；同树重构建哈希不同为 PE 时间戳/校验和非确定性，已确证）
- **本步构建 sha256：`e0c3805f830196db32d9eafd0e133a8c233ee4df172996934ee75ae3a0b09dfe`（EFI 5,433,856 B）**
- **验收：qemu_o171_test.py 43/43 PASS（第四轮）；门禁 o153 3/3、o157 4/4、o163 9/9、o164 12/12 全过**

## 1. position 四值实现要点

### 1.1 样式侧
- `cdelta` 新增：`short pos`（-1 unset，0 static 1 relative 2 absolute 3 fixed 4 sticky）、`int off_t/off_r/off_b/off_l`（o169 spec 打包；-1 unset、-2 显式 auto）、`int zidx; bool zset`、`short ovf`（-1 unset，0 visible 1 hidden 2 scroll 3 auto；overflow-x/y 合并同字段）。
- 偏移负值：`parse_len` 按 o169 口径拒负数，故 `parse_off_len()` 在解析前剥符号、求值后以 **OFF_NEG（bit27）** 打包进 spec，`off_resolve()` 解包还原——top/right/bottom/left 支持负偏移（如 `left:-10px`），荒谬值（≥2^27 tenths）解析拒绝。`delta_apply` 对 off 字段把 -2（auto）也算已设。
- `parse_decls` 链尾新增 position/top/right/bottom/left/z-index/overflow 分支，全部走既有级联（specificity/!important/inline 分层不变）。

### 1.2 盒侧与布局机制
- `box_t` 新增：pos、zord（有效层叠序：zset 且 pos>0 时取 zidx、否则 0）、ovf、poff_t/r/b/l（box_begin 时按父盒解析：横向 % 对父 cw、纵向 % 对父 def_h）、visx/visy（视觉坐标）、pos_sx/pos_sy（静态位置）、deferred_ctx、pos_done、sub_hi（子树盒范围尾）。
- **relative**：流内几何（x/y/w/h）完全不动、占位不变；layout 收尾算 `vis = 流位 + 偏移`（left 优先、否则 −right；top/bottom 同理）。边框绘制与点击命中走 vis，内容文本行不随偏移移动（行粒度限制，见 §6 记账）。
- **absolute/fixed：延迟二遍布局**。主流 parse 遇到 pos∈{2,3} 元素时走 `pos_defer()`：整棵子树快照进静态队列 `posq[16]`（每槽 3,072 B），回滚该子树已注册的元素（nels 回退，避免主流脚本/DOM 引用错位），记录伪造父帧所需的样式指针、父盒与静态位置 (sx, sy)。主流 flush 之后 `pos_pass2()` 逐条以伪造父帧（tag "div"、st=快照样式、boxidx=父盒）重 parse 子树；盒在自己的 CB 坐标系内正常流式布局，收尾由 `pos_finalize()` 一次性平移整棵子树盒＋其行范围（line_y/linex 同步平移、行打 linepos 标记）。
- **absolute 包含块（CB）口径**：沿 box parent 链找最近的 pos==relative 祖先，或已完成二遍布局的定位祖先（deferred_ctx 的 abs/fixed）；无则根盒（body）。锚定点是 CB 的 **padding 盒**（cx−padding-left, cy−padding-top 起，即边框内缘）。left 给定→ x = CBpad.x + left + margin-left；仅 right→ x = CBpad 右缘 − right − w；都无→静态位置。y 向同理（top 优先、bottom 反算、否则静态位）。
- **fixed 包含块**：视口——宽 = g_vp_w（根内容宽，与 vw 同口径），高 = 600px（与 o169 的 vh 参考常量同口径，见记账）。渲染时 fixed 行按视口坐标绘制、不受滚动 topy 影响。
- **量测口径**：不引入新递归。尺寸先由二遍布局的流式排布实测（块盒 ch 在 box_block_close 的 pos 分支内定版：def_h 优先、否则流实测高、min/max 钳与普通路径同口径），right/bottom 反算在 finalize 时用已定版的 w/h 完成——与 flex「prescan 先量后落位」同构（先尺寸、后位置），全程迭代、无递归下降。行内 abs（inline 元素）在 layout 后处理循环内 finalize。
- **上下文降级**：表格单元格 / flex 物品上下文内的 abs/fixed 按流内排布并计 `flow-part`（与 o169/o170 的上下文纪律一致）；快照槽满/超长截断同样计 flow-part。sticky 本步按 static 排布并计 `sticky-part`（未实现粘性滚动，记账）。

### 1.3 诊断
- `[BOX]` 转储 x=/y= 改为视觉坐标 visx/visy（无定位页与旧值恒等，o169/o170 harness 不受影响）；pos>0 或 zord≠0 的盒行尾追加 `pos= z=`。
- 新增计数行（任一非 0 时打印）：`[CSS] position:relative=R absolute=A fixed=F sticky-part=S flow-part=P clip=C`。

## 2. 层叠（z-index）与 render / 点击的衔接

- **绘制**：文本行仍按行流绘制（行带 linepos 标记区分 abs/fixed/static）；**盒边框段改为三趟**——pass0：定位且 zord<0；pass1：zord==0（文档序，含全部非定位盒）；pass2：定位且 zord>0（zord 升序、同值文档序）。后绘覆盖先绘，重叠区视觉归上层。坐标用 visx/visy，fixed 不减滚动偏移。
- **点击**：o170 两相结构不变，盒相比较键升级为 **(zord, 面积, 文档序)**——zord 大者胜，同 zord 沿用「面积最小＋后出现者胜」；包含测试用 visx/visy（fixed 盒按视口坐标换算点击 y）。`[CLICK]` 行尾在胜出盒 zord≠0 或 pos>0 时追加 ` z=%08X`（既有 harness 只按 rx/ry/li 取数、不受影响）。DOM 分发后新增 seg 守卫：盒相胜出者是二遍定位元素（deferred_ctx）时直接吞掉点击返回——覆盖层压住下层链接/表单，不再穿透触发。
- **实证**：z 页 under（z=1）与 over（z=5）重叠——截图上 over 的绿色边框完整、且其左右竖边穿过 under 的下边框行（后绘覆盖）；重叠区点击 beacon 归 over、`[CLICK] … via=box z=00000005`；非重叠区点击归 under。

## 3. overflow 裁剪落点

- 落点在 **layout 收尾（epilogue）**，不改渲染管线结构：ovf∈{hidden, scroll, auto} 的块盒遍历其行范围 [line0, line1]——`line_y ≥ cy+ch` 的行整行隐藏（linehide_arr，render 时跳过绘制但仍推进流光标），其余行的行宽上限收紧为盒内容右缘（lineclip_arr，render 的 base pass 与 segs 着色段同钳、图片行同规则）。定位行（linepos 标记）不被祖先裁剪（记账）。
- scroll/auto 与 hidden 同等裁剪；**盒内滚动交互未做**（记账）。纵向裁剪为行粒度（跨界行整行绘制），横向为字形格粒度。
- o168 记账「height 不裁剪溢出」**就此销账**：clip 页定高 52px 的盒内 5 行文本只绘 3 行（clip 计数 4，含 #wide 的横向收紧），截图上 L4/L5 应出现的带内零墨迹像素、L1/L2 正常绘制（见 §5）。

## 4. 死函数删除确认

- `fx_in_row_item()`（o170 守卫回滚遗留）：删前全树 grep 确认仅 `src/browser.c` 一处定义、**零调用方**；已删除，源码仅剩一条 o171 说明注释提及函数名（browser.c:2760）。构建无相关警告。

## 5. 验收与门禁结果

**本步验收（tools/qemu_o171_test.py，GOP-only rig，对照站 :18095）——第四轮 43/43 PASS**（证据：results/o171-run4-harness.log、results/o171-serial.log）：

| 页 | 内容 | 结果 |
|---|---|---|
| rel | sib1/rel/sib2 几何（rel 视觉 (24,44)、流位不变、sib2 y=76）、relative=1 计数、红边框像素、自校准窗口原点 | 全过 |
| abs | 定位祖先 (404×204) 内四角：a1 左上 (12,12)、a2 右上 (342,12)、a3 左下 (12,162)、a4 右下 (342,162)（right/bottom 反算）、a5 宽 50%→cw=200、无祖先 free 落根右上 (724,0)、流内后继 after y=204（脱流不占位）、absolute=6 计数 | 全过（10/10） |
| fixed | bar (h=28, pos=3)、fixed=1、PageDown×3 前后视口顶带内绿色边框像素同为 3248（不动）、两帧确实不同（页面真滚动） | 全过 |
| z | under/over 几何与 z 值、边框行定位、over 相对 under 下移 20px、under 下边框行被 over 竖边穿过（覆盖绘制）、重叠区点击归 over（beacon＋via=box z=5）、非重叠区点击归 under | 全过 |
| clip | #clip (204×52)、clip 计数 ≥2（实测 4）、L1–L3 文本行定位、L4/L5 带内墨迹像素 = 0（裁剪生效）、L1/L2 盒内正常绘制 | 全过 |
| 全局 | 零 FAULT/SFRAME/park-offstack/halting；[SWIN] 在位 | 全过 |

**门禁（同构建）**：o153 **3/3 PASS**；o157 **4/4 PASS**（D2 原生点击仍走 via=box）；o163 **9/9 PASS**；o164 **12/12 PASS**。四套串口均零 SFRAME/park-offstack/halting、[SWIN] 正常。

**[STK] hwm**：o171 验收串口 tid1 取值 {0x2C38, 0x4630 ×4, 0xC640}，max 0xC640（fetch-beacon 页 JS 导航型，与 o163/o164 门禁页型的 JS 栈口径同族）；纯布局页 0x4630 与无脚本页基线 0x45xx 同级，无异常增长。门禁 o157 串口洁净判读同上。

**验收过程的真实记录（不掩盖）**：
- 第一轮 25/39：核心定位（rel/abs 四角/fixed 滚动）全过；rel 页 sib2 期望值是 harness 手算错误（写 72、引擎 76 正确——rel 盒 h=44 含上下边框、流推进按全高，o168 语义），已订正。其后 z 页导航前整机触发**同族 halt**（`park-offstack`＋`[SFRAME] bad-faddr faddr=0x3FE66300`，与 o170 那次 faddr 逐字相同、发生在 z.html 开始加载之前、即本步代码路径之外的导航/打字阶段），证据 results/o171-halt-serial.log；z/clip 后半程因此未测、连带 FAIL 为假象。**第二、三、四轮同构建重跑均未复现**（第二轮跑满五页、第三/四轮全绿），按 o170 先例并入既有差距条目观察（P10 本地回归 80 份串口零命中亦未复现），不阻塞本步。
- 第二轮 37/39、第三轮 41/42 的剩余 FAIL 均为 **harness 视觉检查自身的坐标/色彩口径错误、引擎无误**，逐项取证后修正：①z 页重叠检查原按错误的窗口原点偏移取样——实测边框行证明 over(绿) 完整绘制且相对 under(红) 恰下移 20px、并穿过 under 下边框行，改按边框行定位断言；②clip 检查把桌面背景色 (24,36,46) 误当字形墨色（字形墨色实为亮色 (216,226,234)），且首行文本实际绘制位置比 harness 预估低约 28px（窗口 chrome 估算偏差，o170 已知 xoff 同类）——改为「定位 L1–L3 文本行→其后 L4/L5 带零墨迹」的相对断言后全过。修正只动 harness 检查、不动产品代码；第三轮截图已离线复算验证新断言成立。

## 6. 保留 / 记账项（未做子集，如实）

1. **sticky 未实现**：按 static 排布，计 `sticky-part`。
2. **表格/flex 物品上下文内 abs/fixed 降级**为流内排布，计 `flow-part`；快照队列 POSQ_MAX 16 槽 × 3,072 B，溢出截断内文并计 flow-part。
3. **正文文本不做逐字 z 重排**：文本行按行流绘制，层叠只对盒边框与点击严格成立；relative 元素的内容文本行不随视觉偏移移动（行粒度限制，与 o170 flex align dy 不移共享行文本同类）。
4. **overflow**：纵向行粒度（跨界行整行绘制）、横向字形格粒度；scroll/auto 无盒内滚动交互；定位祖先的 abs 后代不被祖先 overflow 裁剪。
5. **fixed 口径**：bottom 锚定用 600px 参考高（与 vh 常量同口径）；无偏移轴的 fixed 另一轴用静态位置近似（scroll-0 口径）。
6. **嵌套 abs 近似**：内层 abs 的 CB 几何取外层 finalize 前的占位值（外层自身再被平移时内层相对位置可能有小偏差，未专项构造反例页）。
7. 静态位置 sy 为近似（当前行待 flush 的一行高估算）。
8. 行内 abs 元素边框不绘制（边框段只画块盒，引擎既有口径）。
9. **同族 halt 观察项新增一例**（见 §5）：与 o152/o158-hunt 家族签名一致、faddr 与 o170 例逐字相同、出现在本步代码路径之外；既有差距条目继续观察。

## 7. 证据路径

- 验收 harness 日志：`results/o171-run4-harness.log`（43/43）、`results/o171-run1-harness.log`（首轮 25/39 与 halt 上下文）、`results/o171-run3-harness.log`（41/42）
- 客机串口：`results/o171-serial.log`（第四轮全程）、`results/o171-halt-serial.log`（第一轮同族 halt 存档）
- 门禁日志：`~/workspace/.scratch-o61/o171-gate-o153.log`、`o171-gate-o157.log`、`o171-gate-o163.log`、`o171-gate-o164.log`（串口在各测试自有 state 目录）
- 构建：`build/BOOTX64.EFI` sha256 `e0c3805f830196db32d9eafd0e133a8c233ee4df172996934ee75ae3a0b09dfe`
