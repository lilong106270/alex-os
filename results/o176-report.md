# o176 收官报告 — 拉丁矢量字体（自写 TTF 解析＋扫描线光栅化＋字形缓存）

> 字体段第二步。终版构建 `419e39231b91850e0e005de07a48e3090d395d8c7919d131639a34bdf5e97ad4`
> （EFI 5,590,016 B）。基线 o175 终版 `53c45228…`（5,518,336 B），净增 +71,680 B。
> 本报告的"收官"口径：验收 48/48＋门控回退 31/31＋硬门禁九套全绿＋像素对照完成。
> 20 站静态抽测本轮未立档（§6：四跑皆因环境原因夭折，产品侧部分证据在内）。
> 另：20 站第三跑中现同族 halt 第六例（第五例同签名），§7 已按 o174 口径裁决——
> park-x 首燃即排除 S1；本步代码经 RIP 解析排除在外，不阻塞收官。

## §0 裁决

| 项 | 结果 |
|---|---|
| 验收 run2（矢量 v2，GOP-only） | **48/48 PASS** |
| 门控回退（`FONT_VECTOR=0`，o175 验收 31 项口径） | **31/31 PASS**（第三跑；见 §4） |
| 硬门禁九套 | **全绿**（初跑 4 项待定性，逐项手算重标＋单跑复核后全过；见 §5） |
| 像素对照（矢量 vs o175 位图） | 完成，三类差异逐项说明（§3.3） |
| 字形缓存 | [FONT] hits=39,293 / miss=155 / bytes=25,790（≤1 MiB），命中率 99.6% |
| 零 halt 签名 | 验收 run2 与九套门禁各自串口全零命中（§7） |
| [STK] | 验收峰值 0x9710，与 o175 验收峰值逐字同；门禁各轮峰值 ≤0xC640 |
| 20 站静态抽测 | 未立档（四跑皆环境夭折，§6） |

## §1 设计

### 1.1 TTF 解析（`src/ttf.c` 732 行＋`src/ttf.h`）

- **表目录**：head / maxp / hhea / hmtx / loca / glyf / cmap，全部读取带边界检查；
  初始化状态用 magic cookie（`ttf_magic` 初值 `0x46544C54` 在 .data，解析成功置
  `0x46544C55`、失败置 `0x46544C46`——本启动链 .bss 不清零的既定纪律）。
- **cmap**：format 4（二分查 endCode；idDelta/idRangeOffset 基址按规范推导：
  startCode=base，idDelta=base+nseg\*2，idRangeOffset=base+nseg\*4，
  glyphIdArray 地址＝&idRangeOffset[i]+roff+2\*(cp−sc)）＋format 12。
  本子集只有 format 4 子表（无 format 12），解析器仍实现 12，留待 o177/o179。
- **glyf**：二次贝塞尔轮廓，自适应细分（平坦度 <0.25px 即 16 单位，递归深度 cap 12）；
  简单字形 flags 按字节读；复合字形完整 2×2 变换（`ttf_xf_t` F2DOT14，子变换＝父∘组件；
  偏移仅 `SCALED_COMPONENT_OFFSET`（0x0800）置位时按组件比例缩放）。
- **复合字形实证**（原始字节为准，fontTools 的 flags 报告不可信）：全子集 366 个组件，
  scale 0、x/y-scale 0、2×2 0、point-match 0，`UNSCALED_COMPONENT_OFFSET` 全置，
  `USE_MY_METRICS` 187 个，嵌套复合 28 个、最大嵌套深度 2（递归 cap 4 充裕）。
  `USE_MY_METRICS` 的 advance 一致性已核查：按 glyph-order 索引重查 142 个、**0 个 mismatch**，
  故忽略该 flag 安全。
- **hmtx**：advance＝round(hmtx×px/upem)。实测（upem 2048）：A=1401、i=569、m=1995、
  space=651 → 16px 时 A=11、i=4、m=16、space=5。
- **Y 轴翻转 bug**（宿主单测目视发现，已修）：devpt 曾把字体 y（向上）直接加到设备 y
  （向下），致 'A' 倒置（∇形）、é 重音落在底部；修复为
  `dev_y = oy64 − fy×px×64/upem`，顶层 oy64＝baseline64 − gby×64。

### 1.2 光栅化与缓存

- **扫描线光栅化**：非零环绕、每像素行 3 垂直子行、每子行水平覆盖精确算、灰度 0..7。
- **字形缓存**：`(cp,px)` LRU、256 项、位图字节上限 1 MiB（kmalloc）；
  空字形（如空格）返回非 NULL 哨兵（曾回 NULL，与"无字形"无法区分，已修）；
  `ttf_round_div` 修正负数舍入。
- **度量口径**：scale＝px/upem；基线在行顶＋ascent×px/upem（ascent 1901/2048≈0.928em）；
  advance＝round(hmtx×px/upem)；降部可超出 px 行盒约 0.16px（真实字体固有属性，
  见 §1.4）；px 钳 1..64；`TTF_MAX_EDGES` 2048。
- **命中率与耗时打串口**：`[FONT] vec hits=… miss=… bytes=… rasterms=…`，
  挂在 `browser_load_inner` 的 `[BROWSE] loaded bytes=` 行之后，仅计数变化时打印；
  光栅耗时用 `sched_ticks_count()`（10ms/tick；run2 rasterms=0 系快于一 tick，如实记录）。

### 1.3 DejaVu 子集

- 生成器 `tools/gen_dejavu_subset.py`（`python3 -m fontTools.subset --no-hinting`，
  源字体宿主 DejaVu Sans；`pyftsubset` 不在 PATH，用模块形式调用）。
- 码点：U+0020–007E、U+00A0–00FF、U+0370–03FF、U+0400–04FF。
- **52,768 B**（与评估实测逐字节一致）；641 字形／582 cmap 项；upem 2048、
  ascent 1901、descent −483；复合字形 217 个；loca 短格式。
- 进 EFI 形式：**源码内嵌表** `src/dejavu_ttf.h`（158,615 B）；子集 TTF 原文件存
  `~/workspace/.scratch-o61/o176/dejavu-subset.ttf`。
- o175 评估时 /tmp 的子集文件已随 VM 换代丢失——本步已重新生成并落盘到 ~/workspace
  持久目录，不再只放 /tmp。

### 1.4 两遍背景修复（run1 后定案，矢量 v2 已含）

- **真因**：行绘制循环每行先画 `rect(cx−10, ly, cw+8, lh, linebg[li])` 再画字，
  下一行的背景矩形会擦掉上一行降部溢出的墨。证据：spill PPM 行剖面墨在相对行 31 处
  硬切断（字形数学应到 37 行）；放大截图 g/j/y/p/Q 降部被齐齐削平。
- **修法**：browser.c 渲染循环拆两遍——先遍所有可见行画背景，再遍画字/图/下划线
  （第一遍镜像第二遍的可见性/定位/越界逻辑，图像行两遍都不画背景）；第二遍删去
  逐行背景矩形。位图字从不溢出（墨在 px 格内），故单遍旧秩序从未暴露此问题。
- spill 页随之改版：第二行由空格 div 改为 "A"（id nx，无降部、cap 顶约在其带内 6px 处），
  溢出墨归因干净；harness 的 spill 检查改为测 nx 带顶 6 行。

### 1.5 wrap 列式换行定案（run1 后）

- wrap 引擎是列式（o168/o175）：`wrap = bb->cw/8` 列，再 `wrap = wrap*16/rfs` 换算为
  本轮自有列；词以 str_cols（字符数，CJK=2）量测。一列＝rfs/2 px，对位图 advance
  （(8\*px+8)/16≈px/2）精确，对矢量 advance 只是近似：24px 下 3 个 'A' 词＝496px 墨
  落进 400px 盒。**因此 wrap 行数与 o175 相同（w24 h=72、w16 h=32），期望纠回 72/32；
  溢出是新差距项，不在本步修**（改 px 式换行须动布局核心的列→px 换算，牵连
  float/表格/grid，需单独一步＋全量重回归）。离线量测 run2 的 pixel_wrap.ppm：
  w24 最右墨 x=627、盒右缘 522、**溢出 105px**（各行 627/607/498）；w16 溢出 **64px**。
  harness 内的在线量测曾扫到 x~1259 的滚动条误报，已把扫描范围限为 x0..x0+800。

### 1.6 其余设计点

- `FONT_VECTOR` 门控（默认 1，`#ifndef` 守卫；`LONGOS_FONT_VECTOR=0` 构建时加
  `-DFONT_VECTOR=0`）；关时 `font_vec_glyph` 回 NULL，全树回位图路径。
- `font_advance` 在 FONT_VECTOR 下对 cp<0x800 先走 `ttf_advance`（命中则返回 hmtx
  advance，未命中回退位图 advance）；cp≥0x800（CJK）仍走位图。
- `draw_text_run` 矢量分支：逐像素 `console_blend_pixel`（逻辑色空间混合，经 swz()
  换回逻辑色再混合、写回再 swz；fb_swap 感知；level≥7 走 put_pixel）；粗体双描偏移
  沿用 px≥22?2:1 口径；空字形只 advance；未命中走旧位图路径（'?' 回退不变）；
  letter-spacing 照旧。
- 宿主单测 `~/workspace/.scratch-o61/o176/ttf_host_test.c`
  （gcc −DTTF_HOST_TEST）：**ALL PASS**。12 项 advance 对拍 fontTools 全对
  （含 W@16=16、α@16=11、Ж@16=17——测试初稿的三处期望值 W=15/α=9/Ж=11 是错的，
  已按 fontTools 订正）；希伯来文 U+05D0 与 emoji 正确报 −1；12 个字形渲染均有墨、
  灰度分布 1..7；é 上下两区均有墨（复合字形双组件）；j 的 bx=−1（负 bearing 正确）；
  全字符扫 U+0020..U+04FF：582 ok、0 fail、cache 35,318 B；缓存二次请求 12/12 命中。
  PPM 证据在 `~/workspace/.scratch-o61/o176/host_*.ppm`（host_A16_big.png、
  host_eacute16_big.png 已目视验证）。

## §2 改动清单

| 文件 | 改动 |
|---|---|
| `src/ttf.h`（新建，36 行） | FONT_VECTOR 门控；API：`ttf_ready()`、`ttf_advance(cp,px)`（−1 表无字形）、`ttf_glyph(cp,px,&w,&h,&bx,&by,&adv)`（灰度位图 levels 0..7；bx/by 可为负）、`ttf_stats_print()`、`ttf_cache_hits/miss/bytes()` |
| `src/ttf.c`（新建，732 行） | BE 读取器、表目录解析、cmap 4/12、hmtx、glyf 轮廓收集（简单＋复合）、扫描线光栅化、(cp,px) LRU 缓存 |
| `src/dejavu_ttf.h`（新建，158,615 B） | DejaVu 子集（52,768 B）源码内嵌表 |
| `src/console.c` | 新增 `console_blend_pixel(x,y,color,level)`（level 0..7） |
| `src/fontm.h` / `src/fontm.c` | `font_vec_glyph` 声明与实现；`font_advance` 矢量优先（cp<0x800） |
| `src/browser.c` | `draw_text_run` 矢量分支；渲染循环拆两遍画背景（§1.4）；`browser_load_inner` 挂 `[FONT]` 统计行 |
| `tools/build.py` | files 清单加 `'ttf.c'`（在 fontm.c 后）；`LONGOS_FONT_VECTOR=0` 时加 `-DFONT_VECTOR=0` |
| `tools/gen_dejavu_subset.py`（新建） | fontTools 子集生成器 |
| `tools/qemu_o176_test.py`（新建） | o176 验收 harness（GOP-only，仿 o175 结构） |
| `~/workspace/.scratch-o61/o176-site/server.py`（:18094） | o176 对照站（fs/wrap/i18n/spill/cache/cs/mix/click） |

构建：矢量 v1 `9d373185…`（5,589,504 B，仅 TTF＋集成）→ 矢量 v2
`419e3922…`（5,590,016 B，＋两遍背景修复 512 B，**当前终版**）→ 门控构建
`68924b2e…`（5,589,504 B，`LONGOS_FONT_VECTOR=0`）。备份：
`~/workspace/.scratch-o61/o176/BOOTX64-vector.EFI`、
`BOOTX64-vector2.EFI`、`BOOTX64-gate.EFI`。

## §3 验收（tools/qemu_o176_test.py，GOP-only）

对照站 `~/workspace/.scratch-o61/o176-site/server.py`（:18094）。像素锚定
WINX=300−rx、ytop=(300−ry)+34（与 o175 同口径）；两轮实测 WINX=110、ytop=104 稳定。
状态目录 `~/workspace/.scratch-o61/o176-state`。

### 3.1 run1（矢量 v1）：44/48

通过：启动/解锁/浏览器、阶梯几何 8/8、墨迹跨度 8/8、AA 中灰像素（32px 454、16px 215）、
i18n 几何＋墨迹（gk 1528、cy 1297、l1 1895 ink px）、cache [FONT] hits=39223/miss=155/
bytes=25790/rasterms=20、cs beacon 精确、mix CJK、click 盒 w=93＋导航、零 halt 签名、
[STK] max 0x9710。失败 4 项：①#w24 h=72（期望 96——期望本身错：wrap 是列式而非 px 式，
见 §1.5）②#w16 y/h（同因）③#blank h=0（空格 div 塌陷，测试设计缺陷）④降部溢出 0 行
（**真缺陷**，见 §1.4 两遍修复）。证据存
`~/workspace/.scratch-o61/o176/run1-evidence/`（pixel_fs/i18n/spill.ppm、serial.log）＋run1.log。

### 3.2 run2（矢量 v2）：48/48 PASS

全部通过：阶梯几何 8/8（y/h 与 o175 逐字同）、墨迹跨度 8/8（run2 的墨行数比 run1
多 1–4 行／带首行从 2–6 变为 0——正是上一行降部溢出存活的特征）、AA 中灰
（32px 501、16px 233）、wrap 72/32、i18n 墨迹（gk 1528 与 run1 逐字同、cy 1345、
l1 1907——cy/l1 的增量是上一行降部溢出落入本带顶行，亦为修复生效的旁证）、
spill **4 行**（≥2 行通过）、[FONT] hits=39293/miss=155/bytes=25790/rasterms=0、
cs beacon 精确、mix、click 盒 w=93＋导航、零 halt、[SWIN]、[FONT] 行在位、
[STK] max **0x9710**（与 o175 验收峰值逐字同）。证据在
`~/workspace/.scratch-o61/o176-state/`（pixel_fs/i18n/spill/wrap.ppm、serial.log）＋
`~/workspace/.scratch-o61/o176/run2.log`。

### 3.3 像素对照（矢量 run2 vs 位图）

与 o175-run4 PPM 对照（窗口 Y 差约 3px，对齐有噪声）：矢量每带墨行数多 1–4 行。
与**门控跑 pixel.ppm 的精确对照**（同 WINX=110、ytop=104）：ladder 区
（x110–500，y104–277）墨并集 10,681 px、**差异 8,829（82.7%）**，其中矢量独有
5,144、位图独有 3,685；**中灰像素矢量 2,525、位图 0**（位图渲染纯二值、无抗锯齿）；
#e 行（32px "AgjypQ 32px"）文本宽矢量 203px vs 位图 176px（手算：矢量 advance 和 204、
位图 11×16=176）。差异三类：①比例 advance（窄字更窄、宽字更宽，不再是固定 8px/2）
②抗锯齿灰边 ③降部溢出。行几何 y/h 不变。

## §4 门控回退验收（FONT_VECTOR=0，o175 harness 31 项口径）

- **门控跑 1**：2026-11-09 22:00 UTC 启动后约 1 分钟，**宿主 VM 被换代**
  （uptime 1min），QEMU＋harness 同死，串口停在 [UHCI] 后、无 READY；非产品故障。
  恢复：recover.sh → RECOVERY-DONE；运行库 --reinstall → LIBS-DONE；探针库手工补编
  （rebuild-probes.sh 在 gtkhello 处中断——libgtk-3-dev 缺失，已知冲突；
  手工编 p\*bin 59 个＋wlkeymap 64755 PROBES-OK；gtkhello/pixprobe/qthello 未建，
  本步验收不依赖）。EFI 均在 ~/workspace 未丢。
- **门控跑 2**：**28/31 PASS**。失败 3 项全在 wrap.html 一页：两次 nav 均 0 字节加载
  （站侧 requests.log 有两次 /wrap.html 请求；前后页 fs/cs/mix/click 均正常加载）。
  click 盒 w=88（位图值，与矢量 93 对照，门控生效的铁证）、阶梯墨迹为位图值
  （#e (26,4,29) vs 矢量 (29,0,31)）、cs beacon 精确、零 halt、[STK] max 0x9710。
- **门控跑 3（复跑）**：**31/31 PASS**。wrap.html 正常加载——跑 2 的 wrap 失败定性为
  对照站瞬时抖动（o172 同款先例），非产品故障。门控回退至此证实：同一棵树关矢量
  即回位图，o175 验收逐字复现。证据：`~/workspace/.scratch-o61/o176/gate-run2.log`、
  `gate-run3.log`、`gate-pixel.ppm`（门控位图 fs 截图）、`gate-serial.log`。

## §5 硬门禁（九套）

链：`CHAIN_EXTRA_TOOLS="go rustc" run-chain.sh`，状态目录
`~/workspace/.scratch-o61/o176-gates-state/`（日志 gates.log／chain.log），
顺序 o153/o157/o163/o164/o170/o171/o172/o173/o175。

| 套 | 链初跑 | 复核后 | 备注 |
|---|---|---|---|
| o153 表单 | 3/3 PASS | — | 首跑即过 |
| o157 DOM 事件＋XHR | 4/4 PASS | — | 首跑即过 |
| o163 TLS 1.2 ECDHE | 9/9 PASS | — | 首跑即过 |
| o164 TLS 1.3 | 11/12 | **12/12**（单跑） | 串口交错 artifact（§5.1） |
| o170 Flex | 70/74 | **74/74**（重标后单跑） | 4 项期望重标（§5.2） |
| o171 定位/层叠 | 43/43 PASS | — | 首跑即过 |
| o172 选择器＋var＋@media | 68/68 PASS | — | 首跑即过 |
| o173 Grid＋float＋文本小件 | 52/55 | **55/55**（重标后单跑） | 3 项期望重标（§5.3） |
| o175 字体度量 | 30/31 | **31/31**（重标后单跑） | 1 项期望重标（§5.4） |

### 5.1 o164 11/12——串口交错 artifact，非产品故障

失败项 round4-12-ecdhe：suites=[]。串口原文证明握手实际成功：`[TLS] handshake ok
suite=0x` 后被 beat 线程的 [VGPU] dmg 行插断，下一行续 `0000C02F pinned=1`；
服务端日志确认 ECDHE-RSA-AES128-GCM-SHA256/TLSv1.2；fetch 精确 73 字节。
o164 harness 要求套件 hex 与行同行，解析失败。属串口行交错（与 o164 run30 的
第 4 轮失败同族）。单跑复核 **12/12**（round4 suites=['0000C02F'] 干净解析）。
harness 债：o164 套件解析应容忍串口行交错（已记差距清单）。

### 5.2 o170 70/74——四项逐项手算重标

- **#cc2** x=173 cw=53（原 180/40）：`HELLO` @16 矢量 advance 12+10+9+9+13=**53**，
  居中 (400−53)//2=**173**，手算与实测一致。
- **#ibB** x=110（原 80）、**#ibC** x=220（原 160）：`AAAAAAAAAA`/`BBBBBBBBBB` @16
  各 10×11=**110**，行内块行按内容宽推进；盒 cw 仍 80（CSS 宽）不变。
- **"flex not degraded, grid still degraded"**：**过期断言**。o173 已实现 Grid，
  degraded= 只计整容器回退（o173 报告明言对照页 grid=7、degraded=0）；
  flex1 的 #gr0 仅 1 个文本项、永不超 MAXGITEM 32，degraded=0 正确。
  o173 门禁当时用的就是 rectest 副本（断言已按 o173 语义更新），主 harness 从未更新。
- 处置：`qemu_o170_test.py` 与 `qemu_o170_rectest.py` 均已重标
  （cc2/ibB/ibC＋degraded 检查改 o173 语义 flex=0/grid=0/grid=1），附手算注释；
  单跑复核 **74/74**。

### 5.3 o173 52/55——三项逐项定性

- **#e1** cw=110（原 80）、**#e2** x=110 cw=674（原 80/704）：纯 advance 重标。
  e1=`AAAAAAAAAA` @16 矢量 10×11=110（auto track＝内容量测）；e2 x=110、
  cw=RW−110=674（RW=784）。
- **text-indent 检查**：harness 簇索引错位＋位图阈值。实证（o173-run16 pixel.ppm
  与 run14/15 位图版逐簇对照，簇结构相同）：
  * 本轮滚动位置使 F0 滚出扫描顶，簇索引整体移一位：cls[5]=ba1 L2 "BBBB"
    （矢量 4×11=44，墨右缘 x0+42）、cls[6]=ind1 L1（起于 x0+34，缩进正确）。
    检查的后半（i6 右缘≤40）量的是 ba1 L2 不是缩进槽，40px 界是位图 "BBBB"
    （31px）标定的。
  * 缩进本身正确：ind1 L1 起于 x0+34（32px 缩进＋2px bearing），与位图版 x0+33 一致。
  * 处置：`qemu_o173_test.py` 的 text-indent 检查改为**按内容锚定**
    （找起于 x0+28..40 且宽>100 的带＝ind1 L1，断言位移；删 filler 半段并注明原因；
    另断言次行不起始于缩进）。复跑 **55/55**：ind1=(156,400)、ind2=(123,278)、x0=122。
- **附带发现（既存、非 o176 回归）**：o173 像素检查的簇索引依赖滚动位置
  （run8 标定）；letter-spacing 检查同样错位（拿 ind1 L2 当 ls1 与 ls0 比、靠运气通过），
  且 ls1/ls0 像素逐字同——span 上的 letter-spacing **从未渲染**（linels 只取块样式，
  span 的 lspx 到不了行；位图版亦同）。已在 harness 内加注（该 PASS 不可当作
  letter-spacing 生效的证据），记入 §9，不在本步修。

### 5.4 o175 30/31——一项重标

- **#lk** w=93（原 88）：`ClickMeLink` @16 矢量 advance
  11+4+4+9+9+14+10+9+4+10+9=**93**（link box 按行字号量测，o175 既有语义）。
  复跑 **31/31**。

## §6 20 站静态抽测（本地镜像口径）——本轮未立档

四跑皆因环境原因夭折，**无产品侧失败证据**，档位未立。产品侧部分证据：
t01 首跑取回 730,302 B＋两份 CSS＋标题"百度一下，你就知道"；t02 取回 93,007 B＋CSS。
如实记录四跑经过：

1. **首跑（前台）**：20 站全 0 字节 status 0。站侧无错，客机连不上 :18093。
   最可能：o175 复跑的 :18093 旧站刚 terminate、本站 bind 撞上（stderr 弃 DEVNULL、
   静默失败）。o173-sites 脚本缺 o175 harness 的"清端口＋预检"纪律——harness 债，
   见 §9。
2. **第二跑（sites-run1.out）**：死于 make_ext2_root 缺 libEGL.so.1
   （约 00:12 UTC 本机重启/换代窗口；/tmp 探针清空）。其站未起。
3. **第三跑（sites-run2.out）**：t01 加载中现同族 halt 第六例（§7），客机停机，
   抽测中断。站本身已验 200/730KB。
4. **第四跑（sites-run3.out）**：t01 判 C、t02 判 C 后 QEMU 成僵尸（宿主
   MemAvailable 仅 466MB，客机 OOM 被杀）；t01 的 C 是 harness artifact
   （见下），t02 同理未及判读。
   * t01 的 C：首次尝试取回 730,302 B＋CSS、标题已置，但页内大量 https 外链
     `resolve` 失败拖慢加载，150s nav 预算耗尽；重试时 PS/2 打字丢键（已知现象），
     URL 被打成 `http://0.0.2.2:18093/t01/`（丢了一个 "1"），取回 0 字节，
      grading 取了重试的 0。产品侧取回与解析均正常。
   * t02 的 C：首次尝试取回 93,007 B＋CSS，进行中预算耗尽；同理。
-  carry：宿主有余量时重跑立档；给 o173-sites 脚本补"清端口＋预检"纪律
  （与 o175 harness 同款）；nav 预算与重试打字校验另议（harness 债）。

## §7 栈与 halt 健康

### 7.1 [STK] 复核

- 验收 run2 峰值 **0x9710**，与 o175 验收峰值逐字同；run1 同值。
- 门禁各轮峰值：o170 0x49b0、o171 0xC640、o172 0x49b0、o173 0x49b0、o175 0x9710；
  o153/o157/o163/o164 harness 不打印 [STK] hwm（非布局页）。
- 均在 o175 基线包线内（o175 20 站峰值 0x1B130 未在本轮触及——抽测未跑完）。
- 结论：矢量光栅化与缓存未推高栈水位。

### 7.2 同族 halt 第六例（20 站第三跑，t01 加载中）

串口已存档：`results/o176-halt-serial.log`（546 行）。触发：t01 baidu 730KB 加载中，
`[SFRAME] halting`。

**签名与 o174 四例同**：park-offstack（12 行）＋bad-faddr
（tid=0x42 faddr=0x43F3E60 rip=0x33817802 rsp=0x43F3F18）→ halting。
这是第六例（第五例同签名；o143 P8 demo 例为异签名，单列）。

**新证据（逐项）**：

1. **faddr 0x43F3E60 与 o173-run1 的致命 faddr 逐字节同**（rsp 0x43F3F18 亦同；
   落在 th[5] 栈 [0x43C4000, 0x43F4000) 内、距栈顶 0x1A0）。同一地址两次致命，
   不是随机野指针——该帧址有固定来源。
2. **RIP 解析**（mapscratch EFI 与被测构建仅差 PE 时间戳/校验和 6 字节，
   锚点 `[L151] begin anchor=0x33A0D4F0`＝`jsdom_begin_page`）：
   0x338E5D13＝`ap_idle_fn+0x33`、0x33817802＝`thread_yield+0x2`——
   **调度器/空闲路径，o176 代码（ttf/fontm/browser 绘制）全不在内**。
3. **park-x 首燃即裁决 S1 排除**（o174 仪表设计目标达成）：
   cpu1 park-x `me=1 aux=1 lap=1 cs=8 rsp=0x43F3F18 curhome=1`；
   cpu3 park-x `me=3 aux=3 lap=3 cs=8 rsp=0x4296FC8 curhome=0`——
   身份全自洽（aux==me、LAPIC==me），RDTSCP/LAPIC 误读假说（S1）排除。
4. **SWHIST**：cpu1 上 0x42↔0x05 两帧互换（0x42 的帧存于 th[5] 栈 0x43F3E60、
   0x05 的帧存于 0x42 栈顶 0x4226F10）、cpu3 上 0x05↔0x44 同理；
   16 条环全是已互换态——错位源头在环窗口之前。S2（更早某次 resume 已把
   线程送进外来帧）实质支持，但源头切换未捕获（环深 16 不足）。
   建议后步：加深 SWHIST 环或加"首次互换"标记。
5. 受害者是 idle/ yield 路径的线程（tidx 0x42＝AP idle、0x44＝AP idle、0x05），
   与 o174 的"H5 受害者是 th[0] 本人：排除"一致——仍是 idle 系。

**影响**：20 站抽测未完成（停于 t01）；o176 验收 run2 48/48 与九套门禁各自串口
零 halt 签名——halt 不阻塞 o176 收官（按 o174 口径 B：已知未决族＋本步代码
已排除），但如实入报告并计第六例。o174 的排查专步结论不变（口径 B，未定案），
本例新增的裁决是 **S1 排除**。

## §8 体积与容量账

- EFI：5,518,336 → **5,590,016 B（+71,680 B）**：子集 52,768 B＋ttf.c 代码约 18 KB＋
  两遍背景修复 512 B。门控构建 5,589,504 B（比矢量 v2 小 512 B）。
- 字形缓存：位图字节上限 1 MiB；实测验收 25,790 B、全字符扫 35,318 B。
- 新增上限：TTF 字形缓存 1 MiB、TTF_MAX_EDGES 2048、LRU 256 项、px 钳 1..64、
  复合嵌套递归 cap 4（实测最大深度 2）、贝塞尔细分递归 cap 12。
- 宿主单测与验收的缓存数字一致（miss=155 两轮同值——同一组页面同一组字形）。

## §9 剩余记账（o177 队列与本步遗留）

1. **列式换行对矢量 advance 只是近似**：宽字文本溢出盒右缘（实测 w24 溢出 105px、
   w16 溢出 64px）。须 px 式换行后续步修（动布局核心列→px 换算，牵连 float/表格/
   grid，需单独一步＋全量重回归）。——本步新增，o177 之前须有定案。
2. **o170/o173/o175 harness 重标明细**：见 §5.2–§5.4（cc2/ibB/ibC、e1/e2、#lk、
   degraded 检查、text-indent 内容锚定）。重标文件：
   `tools/qemu_o170_test.py`、`tools/qemu_o170_rectest.py`、
   `tools/qemu_o173_test.py`、`tools/qemu_o175_test.py`。
3. **span 上的 letter-spacing 从未渲染**（o173 既存缺口）：linels 只取块样式，
   span 的 lspx 到不了行；ls1/ls0 像素逐字同（位图版亦同）。o173 的
   "letter-spacing widens the run"检查因簇错位靠运气通过，不可当作生效证据。
   需单独一步修（渲染与量测都要跟）。
4. **o173 像素检查的簇索引依赖滚动位置**（harness 债）：F0 滚出扫描顶即整体移一位；
   text-indent 检查已改按内容锚定，其余像素检查（letter-spacing 等）仍用固定簇索引，
   待后续按内容锚定重构。
5. **o173-sites 脚本缺"清端口＋预检"纪律**（harness 债）：起站只睡 1 秒、无端口清理、
   无应答验证、stderr 弃 DEVNULL——bind 静默失败即全站 0 字节（§6 跑 1）。
   按 o175 harness 同款补。
6. **o164 套件解析应容忍串口行交错**（harness 债）：[VGPU] 行插断 [TLS] 行致
   suites=[] 误判（§5.1）。
7. **SWHIST 环深 16 不足**（o174 仪表后续）：本次互换态在环窗口之前已稳定存在，
   源头切换未捕获；加深环或加"首次互换"标记（见 §7.2）。
8. **o177 CJK 矢量子集**→o178 family＋粗斜体合成→o179 Web 字体 @font-face
   →Web API 长尾→媒体→外壳→网络现代化→多进程沙箱→JS JIT（开工时提醒用户备 GPU 机）
   →GPU（WSL2 独显机）。——P11 既定队列不变。
9. o175 遗留 9 条（见 o175 报告 §9）未动；o169–o173 保留项未动。

## §10 环境备注

- 本机两次 VM 换代切断本步收尾：①门控跑 1 启动后约 1 分钟（uptime 1min）；
  ②20 站第二跑前后的约 00:12 UTC 重启窗口（/tmp 探针清空、造盘撞缺 libEGL）。
  恢复均按既定流程：recover.sh → RECOVERY-DONE、运行库 --reinstall、
  探针手工补编（p\*bin 59 个＋wlkeymap 64755 PROBES-OK）。libgtk-3-dev 冲突未解
  （gtkhello/pixprobe/qthello 未建），本步验收不依赖。
- 20 站第四跑期间宿主 MemAvailable 仅 466MB，QEMU（-m 1024）疑似 OOM 被杀
  （成僵尸、串口停在 t02 CSS 取回中）；此后可用内存 540MB，未再强行重跑。
  抽测重跑须等宿主有余量。
- 草稿卫生：已裁决轮次的大盘镜像（boot.raw/ext2-data.raw/ext2root-*）已清，
  只留 serial.log 与裁决/像素证据；磁盘 33G→28G（150G 盘，19%）。

## 附：串口与裁决

- o176 验收 run2：`~/workspace/.scratch-o61/o176-state/serial.log`（48/48）、
  `~/workspace/.scratch-o61/o176/run2.log`；像素证据
  `~/workspace/.scratch-o61/o176-state/pixel_{fs,i18n,spill,wrap}.ppm`。
- o176 验收 run1：`~/workspace/.scratch-o61/o176/run1.log`、
  `~/workspace/.scratch-o61/o176/run1-evidence/`。
- 门控跑 2/3：`~/workspace/.scratch-o61/o176/gate-run2.log`、`gate-run3.log`、
  `gate-pixel.ppm`、`gate-serial.log`。
- 硬门禁链：`~/workspace/.scratch-o61/o176-gates-state/chain.log`、
  `qemu_o*.log`；单跑复核：o164（12/12）、o170（74/74）、o173（55/55）、
  o175（31/31）——各轮 stdout 已核。
- 同族 halt 第六例：`results/o176-halt-serial.log`（546 行，t01 加载中停机）。
- 20 站四跑输出：`~/workspace/.scratch-o61/o176/sites-run1.out`（造盘失败）、
  `sites-run2.out`（halt 中断）、`sites-run3.out`（OOM 中断，t01/t02 判 C）；
  首跑（前台）输出随会话清理丢失，定性依据为当时串口复核（全站 0 字节 status 0）
  与本报告 §6。
- 宿主单测：`~/workspace/.scratch-o61/o176/ttf_host_test.c`、
  `host_*.ppm`（ALL PASS）。
