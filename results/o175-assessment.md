# o175 评估稿：字体系统段——矢量／Web 字体，替代两档点阵字

日期：2026-11-09（CST）。本阶段只侦察、不改代码、不跑 QEMU。基线：o174 仪表构建 `7aa4b477…`（sched.c 的 park-x＋SWHIST 常驻，见 results/o174-report.md §5/§7）。
结论先行：**现有字体是两套编译进 EFI 的固定位图字，全树零 TTF/OTF 解析、零 font-family、零 @font-face。**矢量化的主战场不在"画字"（console_text/draw_text_run 两个画字点都很小），而在**度量层**：布局全段（o168–o173）都建立在"拉丁 8px、CJK 16px、行高 16×scale"这组固定度量假设上，可变字宽会动到 wrap、盒几何、点击命中三条链路。建议分五步走，先立度量抽象、再拉丁矢量、再 CJK 矢量、再 family/粗斜体、最后 Web 字体加载；每步都有位图回退点。

---

## 1. 现状：两档点阵字长什么样

### 1.1 两套字形表（都编译进 EFI，没有运行时加载）

| 表 | 来源 | 规模 | 覆盖 | 位置 |
|---|---|---|---|---|
| 拉丁 `font8x16[96][16]` | Terminus 16（Lat15-Terminus16.psf，PSF1），SIL OFL 1.1 | 96 字形 × 16 B ＝ 1.5 KiB | 仅 ASCII 0x20–0x7E | `src/font.h:1` |
| CJK `cjk_cp/cjk_bits` | Noto Sans CJK SC，宿主 PIL 在 16px 光栅化后阈值 1bit | CJK_N＝6896 码点，每字 32 B（16 行 × 2 B）≈ 221 KiB 数据 | GB2312 可编码汉字（U+4E00–U+9FFF 子集）＋CJK 标点＋全角形 U+FF01–FF5E＋少量符号 | `src/cjk_font.h:4`，生成器 `tools/build_cjk_font.py` |

- 两表都是 `static const` 头文件，`build.py` 的源文件清单里没有独立的字体 .c——字体随 `console.c`／`browser.c`／`print.c` 编进 EFI。当前 EFI 5,515,264 B，其中 CJK 表约 221 KiB。
- CJK 表是**排序码点表＋二分查找**（`console.c` 顶部的 `cjk_lookup`）；未命中、畸形 UTF-8 一律回退 `'?'`。
- `tools/build_cjk_font.py` 是现成的宿主侧生成管线：从 `/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc`（index 2＝SC 面）取字、16px 画、阈值、去空字形、输出排序表。**同一管线可复用于矢量子集生成**（见 §5）。

### 1.2 画字点：全系统只有一个光栅器，浏览器另有一个

- **`console_text(x, y, s, color)`（`src/console.c`）**：唯一通用光栅器。逐字节走 UTF-8 解码；ASCII 走 `font8x16`（advance 8）、CJK 走 `cjk_lookup`（advance 16）；行高恒 16；每个 cell 用背景色填底（所谓"背景填充 cell"）；画前按 advance 总和 `mark_dirty`（损伤矩形，o148/o149）。
- **`draw_text_run(x, y, s, n, fg, bold, scale)`（`src/browser.c:6140`）**：浏览器自己的渲染器，不走 console_text 的 cell 填底。按"行程"（run）调 `console_fill_rect` 画墨：每个字形行内连续着墨段合成一个矩形；scale 是**最近邻整倍放大**（每个位图像素画成 scale×scale 方块）；粗体＝同一字形再画一遍、横向偏移 `scale` px（合成双描，非真粗字重）；CJK 16 宽、拉丁 8 宽；`g_ls_px`（o173 letter-spacing）加在每个 advance 后。
- **`print.c`**：第三条独立路径（O36-7 打印子系统，PCL 5＋PWG Raster），直接读 `font8x16` 做 1bpp 条带光栅化；与屏幕路径无关，字体段不动它（除非要印矢量字，记账）。

### 1.3 字号模型：只有 1／2 两档（o167 已定性，o168–o173 未动）

- `font-size` 解析后只留两档：`scale = fs >= 22 ? 2 : 1`（`browser.c:1132-1133` 解析时、`:2153` `style_resolve` 后）；关键字 xx-small…xx-large 映射到 9/10/13/16/19/24/32px 后同样落这两档。
- UA 默认：h1 scale 2＋bold、fs 32px；h2 scale 2＋bold、fs 24px；h3–h6 只 bold（`browser.c:2078-2080`）。`fspx`（解析后 px 值）已算出并存着，但**只用于 em/rem 换算与行高推导，不决定字形大小**。
- 行高：`lineh = 16 × linescale[line]`（`browser.c:2482`，除非 line-height 显式指定）；**一行只有一个 scale**（取块级 scale），行内混排不同字号不可能。
- `getComputedStyle().fontSize` 只返回 `"32px"` 或 `"16px"`（`browser.c:6105`）；`el.style` 的 STYLE_PROPS 只有 6 项（`src/jsdom.c:448`），有 `fontSize`／`fontWeight`，**无 `fontFamily`／`fontStyle`**。

### 1.4 度量假设：固定字宽渗透到布局、点击、编辑器三处

| 位置 | 假设 | 影响 |
|---|---|---|
| `line_text_px`（`browser.c`，渲染器旁） | advance＝(cp<0x800 ? 8 : 16)×scale＋ls | 盒宽、居中/右对齐、链接下划线、overflow 裁剪的 px 口径 |
| `str_cols`（`browser.c:262`） | cp<0x800 占 1 列、否则 2 列 | wrap 断行、列宽、浮动绕排、表格列宽全部以"列"为单位 |
| `lines[MAXL=8192][LINEBYTES=208]`（`browser.c:45`） | 行是字节缓冲、207 字节封顶 | nowrap 受 208B 行缓冲硬顶（o173 记账）；可变字宽不改变字节数，但改变"列→px"换算 |
| `linescale[MAXL]`（`browser.c:50`） | 每行一个 scale | 行内多字号要动数据结构 |
| `box_begin` 等盒几何（o168–o173） | 盒宽由列数×8 推导（`pcw = cols_w * 8` 等） | 可变 advance 会改变 max-content 量测、flex/grid 轨道分配 |
| 点击命中（o170/o171） | 盒矩形＋行跨度，x 由 `line_text_px` 累加 | 字宽一变，点击 x 坐标跟着变，门禁页的点击断言须重标 |
| `editor.c:287,300`、shell（`shell.c:238`）、ai.c、desktop.c | 光标／分段 x＝列×8、行 y＝行×16 | 编辑器／终端／AI 输入是固定网格，**矢量字进来后这些界面要么保持等宽假设、要么另做度量** |

---

## 2. 字体文件格式与加载路径：现在是"零加载"

- **全树 grep 零命中**：`ttf|otf|woff|font-face|@font|glyf|cmap|hmtx|loca|freetype|stb_truetype` 在 `src/` 与 `tools/*.py` 中无任何真实命中（仅无关注释）。即：无 TTF 解析器、无 WOFF 解码、无 @font-face 概念（o167 已记：`@media/@font-face/@keyframes/@import` 在 `css_prescan` 全灭；@import 是 o172 后才拉取的，@font-face 仍跳过）。
- **字体不走卷上文件**：EFI 里没有 /FONT* 这类文件；`make_ext2_root.py` 拷进测试盘的 DejaVu TTF（`/usr/share/fonts/truetype/dejavu/*.ttf`，见 maker :583-585）是给 LX 侧 GTK 程序用的（o113 的 fontconfig 数据），内核浏览器从不读它们。
- **但"卷上文件运行时加载"的先例已打通两条**：
  1. `fs_read_file(path, buf, cap, &n)`（`src/fs.h:15`）——内核可按路径读卷上任意文件；
  2. install 时播种：`install.c` 的 `cabnd_seed()`（P10）把随镜像携带的 /CA.BND 验签后 `ext2_create_file` 写盘并回读比对。**同一模式可播种 /FONT/*.ttf（或子集文件）**：宿主生成子集 → 随镜像携带／install 验签写盘 → 运行时 `fs_read_file` 加载。是否验签、放哪个槽位，是实施步要定的事（CA.BND 用了 Ed25519 分离签名槽；字体文件可复用同一槽位机制或只做完整性哈希——实施时定）。
- **网络字体下载的现成件**：`fetch_binary(url, out, cap)`（`browser.c:217`）走 `net_http_get_cb`，调用点已用于 @import 的 CSS（cap＝CSS_POOL 512 KiB，`browser.c:1938`）与图片（`imgfetch`）；jsdom 的 `fetch` 上限 FETCH_CAP 512 KiB（`jsdom.c:888`）。即**单文件 ≤512 KiB 的字体可直接用现有下载路径**（子集 TTF/WOFF 够，完整 CJK 不够）。注意：`fetch`/XHR 目前不支持 https（o158 遗留）；@font-face 若走 https 须先补这一缺口，或首版只接受 http／同源。

---

## 3. 浏览器文本渲染调用点全图

```
browser_render()                                    src/browser.c:6210
  ├─  chrome（地址栏/按钮）: txt() → console_text()   scale 1 固定
  ├─  正文行：draw_text_run(tx, ly, lines[li], drawlen, FG, false, scale)
  │     └─ segs 覆层（链接/颜色/粗体）：draw_text_run(..., bold, scale) ＋下划线 rect
  ├─  盒边框：三趟 z-order rect（与字无关）
  └─  图片行：bimg_t 解码后 rect 逐行（与字无关）
layout() → emit_text / flush_line                    行流：str_cols 计列 → linescale 定行高
style_for / style_resolve                            级联：font-size→scale（1/2）、bold 二值
```

其他调用 `console_text` 的界面（全部 scale 1、固定 8/16 advance）：

| 调用方 | 用途 | 字宽假设 |
|---|---|---|
| `kernel.c:107,137-142` | 开机画面 | 固定坐标 |
| `shell.c:225,238` | 终端命令行 | `40+len*8` 光标 |
| `editor.c` | 编辑器（8 KiB） | 列×8、行×16，`txt()` |
| `ai.c` | AI Chat 界面＋输入行 | 固定坐标，`dy += 16` |
| `desktop.c` | 桌面磁贴／设置页 | 固定坐标 |
| `store.c` | 商店界面 `txt()` | 固定坐标 |
| `process.c:2078,2975,3123` | 进程 tty／fault 横幅 | 固定坐标 |
| `usb_diag.c`／`usb36_diag.c` | 诊断（已门控，屏幕段关） | — |
| `print.c` | 打印光栅化 | 直接读 font8x16 |

**结论：浏览器是唯一需要可变字宽的地方；其余界面可长期停留在位图等宽模型上。** 字体段的改动面应收敛到 `browser.c`＋新增 `src/font*.c`，不要去动 shell/editor/ai/desktop 的固定网格（除非某步明确要统一）。

---

## 4. 差距清单（相对"主流浏览器字体"，按实施步归属）

1. **无 font-family**：`font-family` 全树零处理；无通用族（serif/sans-serif/monospace）概念，无降级链。
2. **无 font-style**：`font-style`／italic／oblique 全树零命中；斜体无合成、无真斜体。
3. **字号只有两档**：16px 与 32px 之间无任何档位；`fspx` 已算出但未用于字形。
4. **粗体是合成双描**：`draw_text_run` 的 reps=2 横向偏移画两遍；无真粗字重、无 weight 梯度（≥600 即 bold 二值）。
5. **脚本覆盖缺口**：拉丁文补充（U+0080–U+00FF，如 é ü ñ）与希腊／西里尔／希伯来／阿拉伯在浏览器里一律 `'?'`——`draw_text_run` 按 `cp < 0x800` 走拉丁分支、只认 32–126；CJK 表里虽有 ±°×÷§·— 等少数 Latin-1 符号，但浏览器分支根本到不了 `cjk_lookup`。另：`console_text`（终端／编辑器）走 UTF-8 解码＋`cjk_lookup`，那几个符号能画（16 宽）——**两条路径行为不一致**，实施时顺手统一。
6. **CJK 只有 GB2312 子集**：6896 字，超出即 `'?'`（繁体／生僻／emoji 全灭）；16px 位图在 scale 2 下是 32px 马赛克块。
7. **无基线／行盒概念**：行高＝16×scale，无 ascender/descender、基线对齐只靠 `vertical-align: sub/super` 特判（o173 记账）。
8. **无 @font-face／Web 字体**：无字体下载、无缓存、无回退（见 §2）。
9. **无抗锯齿／灰度**：1bit 位图＋fill_rect，矢量化后要决定灰度级（建议 4 级或 8 级灰度，见 §5）。
10. **打印路径独立**：`print.c` 自读 `font8x16`，字体段不覆盖它（记账，不阻塞）。

---

## 5. 矢量字体评估

### 5.1 方案：自写 TTF 解析＋扫描线光栅化，不引外部引擎

- 项目既定路线是主体全自研（唯 JS 用现成 QuickJS）；FreeType/stb_truetype 均不引入。TTF 解析器自写，工作面：`head`／`maxp`／`loca`／`glyf`（二次贝塞尔轮廓）＋`hmtx`（advance）＋`cmap`（format 4/12）＋`name`／`OS/2`（度量）。WOFF（zlib 解压）与 WOFF2（Brotli 解压）**首版不做**——WOFF2 须移植 Brotli 解码器，是另一座山；Web 字体首版只接受原始 TTF／OTF（CFF 版先不做，见 §6）。
- 光栅化：轮廓 → 扁平化贝塞尔（固定步数细分）→ 非零环绕扫描线填充 → 灰度位图（建议 8 级灰度：每像素 3bit，缓存友好；或 1bit 先行、灰度后补——实施步定）。只做填充，不做 hinting（hinting 是字节码解释器，明确不做；小字号用灰度＋轻微 oversample 补偿）。
- **缓存是必须的**：TCG 下逐字形光栅化不可接受。设计：`(font_id, cp, px_size)` → 灰度位图＋advance，LRU 定额（如 256–512 项、总额 ≤1 MiB）；命中率由浏览器验收的重复字形覆盖（正文高频字）保证。缓存放内核堆（`kmalloc`，256 KiB 块增长，见 §5.3）。

### 5.2 文件体积（宿主侧实测，fontTools 4.46.0，`--no-hinting --desubroutinize`）

| 子集 | 大小 | 口径 |
|---|---|---|
| DejaVu Sans，ASCII＋标点 | 13,788 B | pyftsubset 实测 |
| DejaVu Sans，ASCII＋Latin-1＋希腊＋西里尔 | 52,768 B | pyftsubset 实测 |
| Noto Sans CJK SC，300 常用汉字 | 87,844 B | pyftsubset 实测（`--font-number=2` 取 TTC 的 SC 面） |
| → CJK 推算：6896 字 × ~293 B/字 | **≈ 2.0 MB** | 按 300 字样本外推，实施时以整表实测为准 |
| NotoSansCJK-Regular.ttc 全量 | 19 MB | **不嵌入**（会把 EFI 翻四倍） |
| DejaVuSans.ttf 全量 | 744 KiB | 可整包嵌入，但子集更划算 |

- 拉丁矢量字体便宜（几十 KiB）；CJK 矢量是体积大头（~2 MB 子集）。**分步序的经济理由**：先拉丁、后 CJK；CJK 子集走 install 播种（§2 的 cabnd 模式）而非编进 EFI，避免 EFI 膨胀；拉丁子集可直接编进 EFI（几十 KiB 无感）。
- 宿主侧生成管线现成：`fontTools` 已装（4.46.0），`pyftsubset` 可用；`tools/build_cjk_font.py` 的字符集口径（GB2312 汉字表）可直接复用为 CJK 子集的码点清单。

### 5.3 内存与性能预算

- 客机内存：harness 固定 `-m 1024`（`tools/qemu_o173_test.py:220`），1 GiB；内核堆 `kmalloc` 按需 256 KiB 块增长（`src/memory.c:90-103`），无固定上限（受 PMM 管辖，PMM 上限 0x3FE47000 一带）。
- 预算建议：字体文件常驻（拉丁 ~53 KiB＋CJK 子集 ~2 MB，若放堆）＋字形缓存 ≤1 MiB＋解析器静态表（cmap 索引等，<100 KiB）。总量 ~3 MiB 级，对 1 GiB 客机无压力；但要与浏览器侧既有上限同框：PAGE_CAP 2 MiB（整页）、FETCH_CAP 512 KiB（单次下载）、CSS_POOL 512 KiB——**Web 字体文件须单独设上限**（建议单文件 ≤1 MiB，实施时定；超过则回退系统字体并记账）。
- 性能：TCG 下光栅化一个 16px CJK 字形约数百微秒量级（估算，实施时实测）；缓存命中后是纯 blit，与现有 `console_fill_rect` 行程同级。验收须含光栅化耗时串口行（`[FONT] raster ms=` 之类，实施时定）与缓存命中率，避免"首屏巨慢"悄悄发生。
- 风险：`lines[MAXL][LINEBYTES=208]` 行缓冲与 `str_cols` 的"列"模型——可变 advance 下，"列"不再等于 px；wrap 与盒宽须改走 px 累加。**这是字体段最大的回归风险**：o169–o173 的全部几何断言（表格列宽、flex 轨道、grid 轨道、点击 x）都以 8/16 固定 advance 标定过；改度量后须逐页重标期望值（验收设计见 §7）。

### 5.4 与布局段的交互（必须逐项处理）

- `line_text_px`／`str_cols`：改走字体度量 API（`font_advance(cp, px_size)`）；CJK 仍等宽 1em、拉丁变宽——wrap 从"列数"改为"px 宽"累加，但行缓冲仍按字节计（208B 顶不变）。
- `linescale`：每行一个 scale 的模型要升级为**每行一个 px 字号**（或保留 scale 作缓存键、另存 fspx）；行高＝`line-height` 或 `fspx × 系数`（ascent+descent+leading），不再是 16×scale。
- `draw_text_run`：字形来源从两张静态表改为度量 API＋缓存位图；粗体／斜体合成保留在渲染器（粗体＝加粗描边或偏移重画二选一，实施时实测选；斜体＝x 剪切）。
- `box_begin`／flex／grid 的 max-content 量测：走同一度量 API，量测与渲染同口径（否则"量出来放得下、画出来溢出"）。
- 门禁页重标：o170/o171/o172/o173 的对照页期望值（[BOX] 几何、[TXT] 计数、像素簇位置）须在度量切换步后整轮重跑并更新期望——**不是"跑过就不用跑"，是口径变了必须重标**。

---

## 6. Web 字体评估（@font-face）

分两层，**先做本地 @font-face（同源／卷上文件），再做远程下载**：

1. **CSS 侧**：`css_prescan` 目前跳过全部 @ 规则；@font-face 须新解析：`font-family` 名＋`src: url(...)`（＋`format()` 提示先只认 `truetype`／`opentype`，`woff2` 明确拒绝并记账）＋`font-weight`／`font-style` 描述符。`font-family` 属性本身也要进级联（`parse_decls`＋`cdelta` 扩字段＋继承：family 是可继承属性）。
2. **加载侧**：`src: url()` 相对页面 URL 解析（复用 @import 的 URL 合并逻辑，`browser.c:1938` 附近）；本地文件走 `fs_read_file`，http(s) 走 `fetch_binary`（512 KiB 上限——子集 TTF 够，完整 TTF 不够，超限回退并记账）；https 须先补 fetch/XHR 的 https 缺口（o158 遗留，见 §2）。
3. **缓存与回退**：已加载字体按 family 名缓存（上限建议 4–8 个，实施时定）；未命中／加载失败／超限 → 按 family 降级链回退系统字体（sans→系统拉丁＋CJK 位图／矢量）；`font-display` 首版不做（同步加载，页面加载时阻塞——与现有 fetch 同步传输口径一致，如实声明）。
4. **不做**：WOFF2（须 Brotli）、CFF 轮廓（OTF with CFF）、可变字体（fvar）、`unicode-range` 精细子集（首版整文件加载）、字体加载 API（FontFace／document.fonts，归 Web API 段）。

---

## 7. 实施方案：分五步（建议步号 o175–o179）

> 步号按主线既定队列：字体系统段内连续编号。每步独立收官（报告＋验收＋门禁），每步都有回退点；任何一步验收不过不进入下一步。

### o175 — 字体度量抽象层＋多档字号（地基步，不换字形）
- **做**：新增 `src/fontm.c/h`：`font_advance(cp, px_size)`、`font_lineheight(px_size)`、`font_glyph(cp, px_size, *bitmap)` 三个 API，首版后端仍是两张位图（advance 仍 8/16，但按 px_size 做最近邻缩放取整）；`line_text_px`／`str_cols`／盒量测／点击 x 全改走该 API；`linescale` 升级为每行存 fspx（行高＝fspx 或 line-height）；`font-size` 从两档放开为连续 px（字形仍就近取 scale 1/2 渲染，**先让布局量到真字号、渲染随后跟上**）；`getComputedStyle().fontSize` 返回真 px；`el.style` 补 `fontFamily` 占位（解析进 cdelta 但暂不生效，记账）。
- **验收**：多页渲染对照（o170/o171/o172/o173 对照页重跑，几何期望按新口径重标——须逐项说明每个变了的数字为什么变）；字号对照页（9/12/16/24/32px 行高与盒高单调）；门禁 o153/o157/o163/o164＋o170/o171/o172/o173 核心页抽跑；零 halt 签名（park-x＋SWHIST 常驻，见 o174 §7.1——任一串口出现 park-offstack 即按 o150 纪律存档 `o175-halt-serial.log`）。
- **回退**：`fontm.c` 是新增文件，旧路径保留在 `fontm_bitmap` 后端内；回退＝恢复 `browser.c` 的度量调用点（补丁逐段落盘，单步可逆）。

### o176 — 拉丁矢量字体（自写 TTF 解析＋光栅化＋缓存）
- **做**：`src/ttf.c/h`：cmap（format 4/12）＋glyf（二次贝塞尔）＋hmtx 解析；扫描线填充光栅化（灰度 8 级）；`(cp, px)` 字形缓存（LRU，定额 ≤1 MiB，命中率串口行）；宿主生成 DejaVu Sans 子集（ASCII＋Latin-1＋希腊＋西里尔，~53 KiB，`pyftsubset` 管线进 `tools/`）；子集编进 EFI（或随 install 播种，实施时选——建议先编进 EFI，简单）；拉丁分支改走矢量，CJK 仍位图；`'?'` 回退保留。
- **验收**：字形对照页（ASCII／Latin-1／希腊／西里尔逐字渲染＋像素抽查：灰度墨存在、advance 与 hmtx 一致）；缓存命中率＋光栅化耗时串口行；多页渲染对照（拉丁页几何重标）；门禁同 o175。
- **回退**：`FONT_VECTOR` 编译期门控（同款 `#define` 门控，见 d36／usb_diag 先例）；关即回位图。

### o177 — CJK 矢量子集＋统一度量
- **做**：宿主 `pyftsubset` 生成 Noto Sans CJK SC 子集（GB2312 字符集口径，~2 MB，实测定最终体积）；install 播种 /FONT/NotoSansCJKsc-subset.ttf（复用 cabnd 模式：随镜像携带＋写盘＋回读比对；验签与否实施时定）；运行时 `fs_read_file` 加载＋同一缓存；CJK 分支改走矢量；`cjk_font.h` 位图降级为回退（字体文件缺失／加载失败时用）；两条路径的 Latin-1 符号行为统一（§4 第 5 项销账）。
- **验收**：CJK 对照页（常用字＋标点＋全角形，像素抽查＋advance 一致）；缺失字体文件时的回退验收（删 /FONT 文件重跑，须回退位图、不崩）；体积账（EFI 增量／安装镜像增量实测）；门禁同 o175。
- **回退**：字体文件缺失即自动回退位图（产品行为，非编译门控）；另保留 `FONT_VECTOR` 总门控。

### o178 — font-family＋粗斜体合成
- **做**：`font-family` 进级联（解析＋继承＋降级链：指定族 → 通用族映射 → 系统默认）；`font-weight` 从二值扩为 100–900 映射（真粗体待字体文件有对应字重时用，否则合成加粗分级）；`font-style: italic/oblique` 合成（x 剪切，系数实施时实测定，约 0.2–0.25）；`::first-letter`／`::first-line` 的 scale 覆层改走真 fspx；`el.style` 的 `fontFamily`／`fontStyle` 接通。
- **验收**：family 对照页（serif/sans/monospace 降级＋未知族回退）；weight／style 对照页（像素：斜体剪切角、粗体描边增量）；门禁同 o175。
- **回退**：family/style 各自独立门控；回退即恢复 UA 默认。

### o179 — Web 字体加载（@font-face）
- **做**：`css_prescan` 解析 @font-face（family／src／weight／style 描述符）；`src: url()` 加载（本地 `fs_read_file` 优先，http 走 `fetch_binary`，https 缺口先补——若补 https 成本大，首版可只做 http＋本地并记账）；单文件 ≤1 MiB 上限、超限回退；family 缓存（4–8 个）；加载失败回退系统字体并记账；`format("woff2")` 明确拒绝（串口行记账，不静默）。
- **验收**：@font-face 对照页（本地字体文件＋http 同源字体，像素确认字形确为下载字体——用下载字体独有的字形／度量作区分断言）；失败回退页（404／超限／woff2 各一）；门禁同 o175。
- **回退**：@font-face 解析门控；关即忽略 @font-face 规则。

### 各步通用验收口径
- 浏览器多页渲染对照：**像素＋几何双口径**——GOP-only 启动 screendump 像素簇断言（o173 pixel 页先例）＋串口 `[BOX]`／`[TXT]` 几何数值；对照页复用 o168–o173 的测试站（`:18096`–`:18098` 一带）＋新增字体对照页。
- 硬门禁每步必跑：o153 3/3、o157 4/4、o163 9/9、o164 12/12，＋o170/o171/o172/o173 核心页抽跑（期望按新度量口径重标，重标理由逐项写进报告）。
- 零 halt 签名：每轮串口扫 park-offstack／bad-faddr／SFRAME／halting；命中即按 o174 §7.1 存档并用 park-x＋SWHIST 裁决 S1／S2，不掩盖、不阻塞已全绿的收官（诚实铁律）。
- 报告每步必含：体积账（EFI／安装镜像增量实测）、耗时账（光栅化 ms、缓存命中率）、容量账（新增静态／堆上限）、剩余记账。

---

## 8. 环境备注（o174 §6 的遗留）

本机 `libgtk-3-dev` 因 libzstd 定制版（`+hatch1`）与仓库 `libzstd-dev` 的精确版本依赖冲突未装回，`gtkhello`／`pixprobe` 两个探针未重编。字体段的浏览器验收不依赖 GTK 探针（走 QEMU＋串口＋screendump），**不阻塞 o175 开工**；但若某步想用 GTK 探针做宿主侧字形对照，须先处理该冲突——先例：本地重打包放宽依赖（P10 回归与 o172 两次实证，见 `~/AGENTS.md`），或 `--reinstall` 对应 dev 包后 `pkg-config --modversion gtk+-3.0` 核验。发车前仍按既定纪律自检工具链（`recover.sh`＋`which`＋`pkg-config` 逐项）。

---

## 9. 风险总表与不做项

| 风险 | 缓解 |
|---|---|
| 可变 advance 动到全部几何断言（最大） | o175 地基步先行，量测与渲染同口径；对照页期望逐项重标并写理由 |
| TCG 光栅化慢、首屏卡 | 字形缓存＋命中率串口行；缓存未命中只发生在新字形首次出现 |
| CJK 子集 ~2 MB 拖大安装镜像 | 走 install 播种而非 EFI；体积账每步实测 |
| Web 字体 https 缺口 | o179 再议；首版 http＋本地即可收官 |
| 行缓冲 208B 与可变字宽的交互 | 行仍按字节计，wrap 改 px 累加；nowrap 硬顶不变（记账） |
| o174 仪表常驻 | 保留，不得回退；字体段验收串口继续攒 halt 样本（o174 §7.1） |

**明确不做（记入差距清单，不阻塞本段）**：WOFF2／Brotli、OTF-CFF 轮廓、字体 hinting 字节码、可变字体（fvar）、`unicode-range`、FontFace／`document.fonts` API（归 Web API 段）、打印路径矢量化（`print.c` 仍读 `font8x16`）、emoji 彩色字形、竖排／复杂文本塑形（ shaping，阿拉伯／印度文连写）。
