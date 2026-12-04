# o167 评估：浏览器长线第 ③ 段「CSS 布局」拆步

- 日期：2026-11-08；性质：**只读审计＋拆步建议，未改任何产品代码、未跑 QEMU**。
- 审计对象：`src/browser.c`（1985 行，布局/CSS/渲染全在此文件）、`src/jsdom.c`（1261 行，DOM 绑定侧）、`src/font.h`、`src/cjk_font.h`、`src/console.c`（字形后端）。
- 队列位置：①TLS（o163/o164 ✅）②CA 验链（o166 ✅）③本段 ④Web API 长尾 ⑤媒体 ⑥外壳。定位不变：先静态站＋轻应用可读可用，不追全等 Chrome。

---

## 1. 现状审计（一句话版）

**现在的浏览器不是一个盒模型布局引擎，而是一台「字符行排字机」**：HTML 被单遍流式解析成一串固定行高的文本行（每行一个字节串＋背景色＋对齐＋缩放＋段落着色 overlay），CSS 只能给这些行"染色、加粗、二倍字、居中、留空行、缩进几格、整段隐藏"。页面里不存在任何元素的 x/y/宽高——所以导航栏横排、卡片并排、左右分栏这类现代静态站的基本构图，在当前数据结构下**原理上无法表达**，只能被拍平为自上而下的单列文本流。

### 1.1 布局模型（代码锚点）

- **输出数据结构就是"行"**：`browser.c:45-53` —— `lines[MAXL=8192][LINEBYTES=208]`、`linelen/linebg/linealign/lineh/linescale/lineimg` 平行数组；行宽上限 207 字节，一行装不下的内容只能折行、没有横向延续。另有段落 overlay `segs[MAXSEG=1024]`（`browser.c:55-57`，只记与基色的偏离：链接/显式颜色/粗体，以**行内字节列区间** c0/c1 索引）。
- **布局＝单遍流式排字**：`parse_content()`（`browser.c:1035`）逐标签扫描，文本经 `emit_text()`（`browser.c:780`）按词断行写入当前行，块元素开/闭时 `flush_line()` 结算一行（`browser.c:726`）。没有 DOM 树→盒树的两阶段，**元素样式在解析到开标签的那一刻就已"消费"完毕**，事后无法回溯几何。
- **块级**：`is_block_tag()` 名单 35 个标签（`browser.c:711-715`：p/div/section/…/table/tr/center 等）——块的全部效果是"开标签前 flush 当前行、闭标签后 flush＋按 marb 补 0–2 个空行"。**块没有宽度、没有横向位置、没有边框、没有背景矩形**（背景只是整行的 `linebg`，`flush_line` 于 `browser.c:726-737`）。
- **行内**：`is_styled_inline()` 名单 20 个（`browser.c:716-720`），行内元素只贡献颜色/粗体到 segs。
- **表格＝拍平**：`<td>/<th>` 只在当前行非空时插入 `" | "` 分隔符（`parse_content` td 分支，`browser.c:1249-1252`），所有单元格顺流成一行文本，无列宽、无对齐、无跨行。现代站点大量用 table/flex 做栅格，此处全部塌成一列。
- **图片＝独占整行**：`do_image()`（`browser.c:871`）先 flush 当前行、图片独占一行（`lineimg`），宽高按属性等比缩放、上限 816×480；行内小图（图标、头像、徽标）不可能。整页图片上限 `MAXIMG=10`（`browser.c:36`），第 11 张起连 alt 都不显示（直接丢弃，`do_image` 的 `nbimgs < MAXIMG` 守卫外无回退）。CSS `background-image` 完全不支持。
- **表单**：input 一律渲染为 `[值]` 文本（`parse_content` input 分支，`browser.c:1181-1225`，o153 加了提交链路）；button/select/textarea 同为文本占位。
- **渲染**：`browser_render()`（`browser.c:1669`）逐行从 `scroll_lines` 起画：先填整行背景矩形，再 `draw_text_run` 画基色文本、再按 segs 重绘偏离段＋链接下划线。**没有任何矩形绘制原语被用于页面内容**（console_fill_rect 只画行背景与字形笔画）。
- **点击命中**：先按 y 落到行（`browser_click`，`browser.c:1833` 起累加 lineh），再按行内字节列找 seg/链接——盒模型落地后此路径要整体改按矩形命中（见 §4 风险）。

### 1.2 CSS 引擎现状

样式的全部承载体是 `cdelta`（`browser.c:322-331`），共 **9 个字段**：

| 字段 | 来源属性 | 量化方式 |
|---|---|---|
| fg | color | 全色（parse_color 支持 #hex/rgb()/36 个颜色名，`browser.c:407-438`） |
| bg | background-color / background（简写里找颜色 token） | 全色，但只落到"整行背景" |
| bold | font-weight | 二值（≥600 或 bold/bolder） |
| scale | font-size | **只有 1 或 2 两档**：px≥22→2，其余→1（`parse_decls`，`browser.c:465-472`）；关键字 xx-large/x-large/large/small 映射后同样落这两档 |
| align | text-align | left/center/right 三值，justify 落 left |
| hide | display | **只认 none**；其余任何值（含 flex/grid/block）一律"显示"（`browser.c:481-484`） |
| mart/marb | margin / margin-top / margin-bottom | 折算成 **0/1/2 个空行**（px<8→0，8–31→1，≥32→2，`browser.c:485-487`） |
| padl | padding-left / margin-left | px/8 列、上限 12 列，**且 margin-left 与 padding-left 共用同一字段**（`browser.c:488-489`） |

- **完全不存在的属性**（parse_decls `browser.c:439-496` 全量核对）：width/height/min-/max-width/height、margin-right、padding（其余三边与简写）、border 全家、position/top/left/right/bottom、float/clear、overflow、z-index、line-height、letter-spacing、font-family/font-style、text-decoration（下划线只给链接）、vertical-align、white-space、visibility、opacity、background-image/position/size/repeat、box-sizing、flex/grid 全家、transform/transition/animation、cursor、list-style。
- **选择器**（`css_parse_block`，`browser.c:508-550`）：只支持**单个** tag / .class / #id 三种，逗号列表可拆；复合选择器 `tag.cls` 在 v1 **只取 tag 部分后直接丢弃该规则**（`browser.c:545` 的 `if (m < tl) continue;`——实际比注释还弱）；含空格的后代选择器同样被 tag 截断逻辑误伤丢弃；**无后代/子/兄弟/属性/伪类（:hover/:first-child 等）/伪元素/通配符**；class 匹配大小写敏感（class_has `browser.c:551`，与 HTML 规范一致，记为正确）。
- **级联**（`style_for`，`browser.c:565-592`）：固定三趟 tag→class→id→inline，**与文档出现顺序无关、无 specificity 计算**：同为 class 的两条规则按样式表顺序后者胜（碰巧对），但"靠后的 tag 规则"永远压不过"靠前的 class 规则"——与真实级联不一致（真实是 specificity 优先、同级比顺序；现实现是类型优先、类型内比顺序，近似但不等价）。**无 `!important`、无继承**：color/font 等不向后代传播——子元素样式只来自它自己命中的规则＋UA 默认（`style_for` 每次从 `delta_init` 空集起算，`browser.c:566`）。这意味着"给 body 设 color、全文生效"这类最常见的写法**不生效**，只有直接命中每个元素的规则才生效（页面级 bg 是唯一例外：layout() 特判 body/html 规则的 bg 作 page_bg，`browser.c:1001-1004`）。
- **UA 默认**（`style_for`，`browser.c:567-575`）：h1/h2→scale 2＋粗体、h3–h6 粗体、p 上下各 1 空行、blockquote 缩进 4 列、b/strong 粗体、a 链接色。无 h3–h6 字号区分、无 li 序号（li 统一打 `"* "` 前缀）、code 无等宽区分（本来就全等宽）。
- **样式来源上限**：css_prescan（`browser.c:594-653`）只扫文档前 **8 个命中**（<style> 块与 stylesheet <link> **共用** hits<8 计数）、CSS 池 `CSS_POOL=64 KiB`、规则上限 `MAXRULES=128`——现代框架 CSS（Bootstrap/Tailwind 量级数百 KB、数千规则）在入口就被截掉绝大部分。**@规则整类跳过**（`browser.c:519`：`@media/@font-face/@keyframes/@import` 全灭，@import 的外部表根本不会被加载）。
- **JS 侧样式面**：jsdom 的 `el.style` 只暴露 6 个属性（STYLE_PROPS，`jsdom.c:448`：color/backgroundColor/display/fontSize/fontWeight/textAlign），经 `browser_el_set_style_prop`（`browser.c:1528`）走同一 parse_decls 落 patch→重排；`getComputedStyle`、几何只读属性（offsetWidth/getBoundingClientRect 等）**在 jsdom.c 与 browser.c 中均不存在**（全树 grep 零命中）。querySelector(All) 只支持 tag/.class/#id 单选择器（`sel_match`，`browser.c:1467-1471`），与 CSS 引擎同界。
- **DOM 注册表上限**：MAXEL=96 个元素、MAXPATCH=48、MAXSCRIPTS=12（`browser.c:340/360/367`）——现代页面元素数远超此界，超出的元素无 id 注册、JS 不可达（布局本身不受影响）。此项属 ④ 段范畴，本段 o172 顺带扩容。

### 1.3 文本与字体

- **字形来源＝两套固定位图字体**：拉丁 `font8x16[96][16]`（Terminus 16 PSF1，仅 ASCII 0x20–0x7E，`font.h:1-3`）；CJK `cjk_font.h`（Noto Sans CJK SC 抽取，CJK_N=6896 个字形、16×16、每字 32 B，码点约 0x00A7–0xFF5E 区段）。**无字体文件加载、无 font-family 概念、无矢量字体**；font.h 的另一消费者 print.h 已有 ×4 整数放大先例（仅打印路径）。
- **字号＝整数倍缩放**：scale∈{1,2}，`draw_text_run`（`browser.c:1618`）按 scale 把每个位图像素放大成 scale×scale 填充矩形——2 倍即马赛克放大。行高 `lineh = 16×scale` 写死（`flush_line`）；**无行高可调、无基线对齐概念**：一行只有一个 scale（取块级 scale，`linescale`），行内混排不同字号不可能，h1 内的行内元素也被整行拉成 2 倍。
- **宽度模型＝列**：ASCII/拉丁 1 列＝8px、CJK 2 列＝16px。二分界在 `cp < 0x800`（`str_cols` `browser.c:258-262`、`draw_text_run` 的 gw 判定）——**0x800 以下的宽字符（如部分符号）与 0x800 以上的窄字符（如半角假名 U+FF61–FF9F，字形表里有）都被算错宽**；`cp_cols`（`browser.c:257`）含恒假条件 `(cp >= 0x800 && cp < 0x800)`，是死代码（str_cols 实际没调它）。emoji、组合字符、变宽拉丁（比例字体）均无概念——所有拉丁字符恒 8px 等宽。
- **断行**：按 ASCII 空白分词整词搬行（`emit_text`），超长词逐字硬拆；CJK 无空格文本被当作一个"词"，靠 `wcol > wrap` 的逐字拆分路径断行（`browser.c:831-843`）——能断，但无禁则（标点不能落行首之类的 kinsoku）、无两端对齐（justify 落 left）。
- **混排**：中英混排可读（宽度口径统一在"列"上）；但 GBK/Big5 文档先整体转码 UTF-8（`prepare_doc`，`browser.c:270-321` 按 charset 查表），转码后与 UTF-8 同路。粗体＝同字形横向重绘偏移 scale px（`draw_text_run` 的 reps=2 叠画），非真粗字重。

### 1.4 容量与既有症状（o150/o157b/o161 线索回收）

- **页面容量已不是瓶颈**：PAGE_CAP 2 MiB、MAXL 8192 行（o157b 修复，`browser.c:30-33`）；616 KiB 页可整页载入布局（o157b 验收，results/o157b-report.md）。但注意 MAXL×LINEBYTES 已约 1.7 MiB 静态数组，盒模型化后内存口径要重估（见 §4）。
- **段/链/图上限先于布局触顶**：MAXSEG=1024（o-long 页后段的链接/着色会被静默丢弃——`line_append` 注释自陈其史，`browser.c:770-776`）、MAXLINK=96、MAXIMG=10、MAXEL=96、CSS 64 KiB/128 规则/8 来源。现代长页（如文档站、博客全文）会先被这些上限啃掉交互与样式，然后才是排版问题。
- **o150 时的页面长相**：审计中的静态页"能读"指的是**文本内容按源码顺序完整呈现**（标题、正文、链接可点），但版式是单列纯文本流：导航横条变竖列、并排元素变顺序行、表格塌成一串 `|` 分隔文本（results/o150-report.md 能力表；o150 的 JS/表单/cookie 缺口已在 o153–o157 逐项补掉，与本段无关）。
- **o161 定性**：20 站全灭于 TLS 握手层（已由 ①② 段解决大半），其能力表把"完整 CSS 布局、现代 DOM/Web API"列为仍"无"（results/o161-report.md:43）——本段就是消这一行。
- **布局耗时无仪器**：browser.c 无布局计时打印（只有 `[IMG] decode ms=`，`browser.c:883`）；单遍流式布局本身近线性，616 KiB 页在 TCG 下的实际布局耗时未测过——o168 第一步应顺带加 `[LAYOUT] ms=` 串口计时（sched_ticks_count 现成），给后续各步留性能基线。

---

## 2. 差距清单（按"静态站可读可用"贡献排序）

难度口径：小＝在现有 cdelta/流式框架内加字段即可；中＝要新子系统但不改骨架；大＝必须先有盒模型骨架（§3 的 o168/o169）。"前置"指不做它、后面的项做不了或要返工。

| # | 差距项 | 现状 | 难度 | 前置关系 | 贡献 |
|---|---|---|---|---|---|
| 1 | **盒模型骨架**（元素盒 x/y/w/h、块宽高、margin/padding 四边 px 化、border） | 只有"行"，块无几何（§1.1） | 大 | **全段前置**：#2–#8 全部依赖 | ★★★★★ 地基 |
| 2 | **display 语义化**（block/inline/inline-block；flex/grid 至少先"识别并降级"） | 只认 none（§1.2） | 中 | 依赖 #1 | ★★★★★ 现代 CSS 的总开关：不识别 display:flex 的页面现在连"本想横排"都不知道 |
| 3 | **Flex 单行/换行布局** | 无 | 大 | 依赖 #1、#2 | ★★★★★ 导航栏、卡片行、按钮组、页眉页脚——现代静态站第一构图手段 |
| 4 | **position**（relative/absolute/fixed＋top/left） | 无 | 中 | 依赖 #1（absolute 需包含块概念） | ★★★★ 角标、悬浮按钮、固定顶栏、下拉层全靠它 |
| 5 | **级联修正＋继承＋复合/后代选择器＋!important** | 类型优先近似级联、无继承、复合选择器丢规则（§1.2） | 中 | 独立可先行（不依赖盒） | ★★★★ 决定"作者 CSS 是否按作者意图生效"，不修则后续布局全是在错样式上排版 |
| 6 | **单位体系**（%、em/rem、vw/vh、auto、min/max-width/height 约束） | 只有 px 裸数且被量化掉（§1.2） | 中 | 依赖 #1（% 需参照宽） | ★★★★ 响应式与定宽版心（max-width+margin auto 居中）全靠它 |
| 7 | **表格真布局**（列宽、单元格盒、valign） | 拍平成 `\|` 分隔文本（§1.1） | 中 | 依赖 #1 | ★★★ 数据表、老站、文档站常见；无它数据页可读性差 |
| 8 | **Grid**（template-columns 为主） | 无 | 大 | 依赖 #1、#2 | ★★★ 相册/卡片墙/仪表盘；静态站占比低于 flex |
| 9 | **float/clear** | 无 | 中 | 依赖 #1 | ★★ 老站与图文环绕；现代新站已少用 |
| 10 | **字体/文本升级**（多档字号、行高、font-family 降级链、粗斜体区分） | 2 档整数缩放位图字（§1.3） | 中–大 | 独立（与盒弱耦合：行高入盒高计算） | ★★★ 可读性与"像个网页"的观感；全量矢量字体属另一座山（见 §4 不做项） |
| 11 | **overflow/裁剪＋z-index/绘制序** | 无（内容一律顺流） | 中 | 依赖 #1、#4 | ★★ 弹层/横滚区/遮挡关系；先做裁剪，z-index 随 absolute 一起 |
| 12 | **CSS 输入容量**（池 64 KiB→、规则 128→、@import、@media 基础） | 入口截断（§1.2） | 小–中 | 独立 | ★★ 框架 CSS 进不来则 #5 白修；@media 只需"按视口宽选规则"一档 |
| 13 | **变量 var()/calc()** | 无 | 中 | 依赖 #5 | ★ 主题站常用 var()；calc 次之。可只做 var() 文本替换级 |
| 14 | transform/transition/animation | 无 | 大 | — | ★ 纯观感，本段**明确后置**（见 §4） |

**差距前三（给主线的一句话版）**：①没有盒（几何不存在）——其余一切布局差距的总根；②display 只认 none——现代 CSS 的总开关没接；③级联/继承/选择器系统性偏离——作者样式按错误规则生效，版式对了颜色字体也会错位。

---

## 3. 分步序建议（o168–o173，共 6 步）

排步原则：先地基后构图、先"识别"后"实现"、每步独立可验收且不回退旧验收集（o157/o163/o164 浏览器 harness＋bigprobe 大页）；每步的验收都用**本地对照页**（扩 o150-site 夹具，服务端记日志模式现成）＋双通道断言（见每步"验收构想"；手段纪律见 §3.7）。

### o168 第 1 步：盒模型地基＋级联修正（不改视觉构图）
- **做**：①引入盒树：parse 时同步建元素盒（x/y/w/h、margin/padding/border 四边 px），行盒降级为盒内文本排版的内部产物；渲染改按盒遍历绘制（背景矩形、边框 1px 实线起步）；点击命中改盒矩形优先、行列回退。②cdelta 扩容：width/height（px＋auto）、margin/padding 四边、border-width/color/style、line-height。③级联修正：specificity 计分＋同分比顺序＋`!important`，color/font-size/font-weight/text-align/line-height 五属性继承。④顺带：布局计时串口行、CSS 池扩到 512 KiB、MAXRULES 1024、prescan 命中上限 8→32、MAXSEG/MAXLINK 扩容（4096/512）。
- **不做**：flex/grid/定位（盒先全按块流排，与旧观感同构）。
- **验收构想**：对照页组 A（定宽块、padding/margin/border、嵌套背景、继承色、specificity 对抗用例——同一元素被 tag/class/id/!important 四路设色）；断言：串口 `[BOX]` 几何转储逐盒比对期望 x/y/w/h＋GOP-only 截图查边框/背景像素。旧 harness 全绿＋大页不回退为门禁。
- **风险标注**：全段最大手术（见 §4），单独成步、不与任何构图能力捆绑。

### o169 第 2 步：单位与约束＋display 语义化＋表格
- **做**：①单位：%/em/rem/vw/vh 解析与求值（% 参照包含块宽、em 参照自身字号、rem 参照根字号）；min/max-width/height 钳制；`margin: 0 auto` 版心居中。②display 取值落语义：block/inline/inline-block 真实现；flex/grid 先**识别＋记账**（按 block 降级排版，串口打 `[CSS] display:flex degraded` 计数——给第 3/4 步留真实页面分布数据）。③表格真布局：按列分配宽（先等分＋colspan 占位）、单元格盒、行高取行内最大、valign top/middle。
- **验收构想**：对照页组 B（50% 双栏块、max-width 居中版心、em 嵌套字号、数据表 4×4 含长文本单元格）；`[BOX]` 几何断言＋截图查分栏/居中/表线。

### o170 第 3 步：Flex
- **做**：flex-direction row/row-reverse/column、flex-wrap、justify-content（start/center/end/space-between/space-around）、align-items（start/center/end/stretch）、gap、子项 flex-grow/flex-shrink/flex-basis 的常用子集；单轴模型，不做多行 align-content 全集（只 wrap＋start/center）。
- **验收构想**：对照页组 C（导航栏：logo 左＋菜单右 space-between；卡片行 wrap 三列；按钮组居中；侧栏 column 布局）；几何断言逐子盒＋截图查横排成立。真实页抽测：一个 flex 排版的文档站首页文本顺序与横排关系成立（串口 BOX 转储比对）。

### o171 第 4 步：定位与层叠
- **做**：position static/relative（偏移自身）/absolute（最近定位祖先为包含块）/fixed（视口，滚动跟随）；top/right/bottom/left；z-index 绘制序（同层按文档序）；overflow hidden/scroll 的**裁剪**（scroll 先只裁不滚，内滚留 ⑥ 段外壳评估）。
- **验收构想**：对照页组 D（固定顶栏＋正文不被遮、卡片右上角标 absolute、relative 偏移不占位移兄弟）；断言含**滚动后** fixed 盒位置不变（滚动前后两帧的 dmg 矩形/截图比对）。

### o172 第 5 步：选择器/级联补全＋变量＋@media 基础＋DOM 注册表扩容
- **做**：①后代/子选择器（空格、>）、复合 tag.cls/.a.b、多类、属性选择器 [attr]/[attr=v]、:first-child/:last-child/:nth-child(数值) 三个结构性伪类；②var()（含 fallback、元素级定义继承）；③@media 只做 (min/max-width) 按当前视口宽过滤、@import 拉取合并；④MAXEL 96→1024、MAXPATCH 48→256、querySelector 同步支持新选择器（与 ④ 段 Web API 交界，只做到"选择器口径一致"，其余 API 归 ④）。
- **验收构想**：对照页组 E（后代 vs 子选择器着色对抗、nth-child 斑马纹表格、var 主题色一键切换经 JS 改变量、窄/宽两档 @media 在两种窗口宽下分别命中）；断言以 getComputedStyle——无此 API，用 JS 读 el.style＋串口样式转储代偿（getComputedStyle 本体留 ④ 段）。

### o173 第 6 步：Grid＋float＋文本收官
- **做**：①grid-template-columns（px/fr/百分比列定义）、grid-auto-flow row、gap、子项按格落位；不做 areas 命名区/auto-fit 全集（minmax 只支持定值）。②float left/right＋clear（文字绕排走行盒缩窄）。③文本：字号扩到 4 档（scale 1/2 之间补半档需渲染侧支持非整数行高——若成本高，只补 line-height 属性与 text-decoration underline/line-through、letter-spacing，三项小件先行，字号档位维持 2 档并在报告中记账）。
- **验收构想**：对照页组 F（三列 fr 相册格、图文左浮环绕、网格仪表盘）；几何＋截图断言。段收官另跑一轮 20 站静态抽测（承 o161 站表，TLS 已通前提下看"能读"档位变化，输出对照 o161 的增量表）。

### 3.7 验收手段纪律（各步通用，避已知坑）

- **virtio-gpu 套件的 screendump 拍的是 std VGA、不是 virtio scanout**（AGENTS.md o149 实锤）：o150 harness 自带 virtio-gpu＋`-vga std`＋screendump，其像素断言在此配置下全假。布局验收二选一：**(a) GOP-only 启动**（去掉 virtio-gpu、走 GOP 帧缓冲，screendump 才拍到真画面）做像素断言；**(b) 不看截图、看串口**：`[VGPU] dmg x/y/w/h` 矩形流（virtio_gpu.c:314-317，flush_rect 逐矩形打印）＋本段新增的 `[BOX]` 几何转储行做数值断言。推荐 (b) 为主（可自动比对、可进 run-chain）、(a) 只在每步收官抽一帧人眼核对。
- 每步独立状态目录、故障串口先拷 results 存档（o150 教训，AGENTS.md 已有条目）。
- 对照页一律走本地测试站（o150-site 模式），不拿公网站点当验收门禁（外网变量与 TLS 变量会污染布局裁决）；真实站只作收官抽测、不作单步门禁。

---

## 4. 风险与边界

### 明确不做（本段边界外，防 scope 蔓延）
- 完整打印布局（@media print、分页）、复杂动画/过渡/关键帧、transform 3D、滤镜/混合模式、SVG 内嵌渲染、canvas 2D/WebGL、writing-mode/竖排、双向文本（bidi）算法、字体微排版（kerning/连字/OpenType 特性）、全量矢量字体引擎（TTF 光栅化是可独立立项的另一座山，不塞进 o173）。
- 完整 CSSOM：getComputedStyle、几何只读属性（offset*/getBoundingClientRect）归 **④ 段 Web API 长尾**——但注意 §3 o172 已把"选择器口径一致"提前，④ 段接手时以 o172 的选择器实现为准，别再造一套。

### 牵动面
- **o168 是全段唯一的大手术**：盒树与现有三套机制同体——(1) jsdom patch 重排（layout 重跑 parse_content 并在流中套 patch，`browser.c:998-1034` 的补丁回放逻辑挂在解析流上；盒化后 patch 的落点要从"解析时拦截"改到"盒树节点"）；(2) 点击分发（o157 已通的 DOM click 按元素行跨度找 best 元素，`browser_click` 于 `browser.c:1863-1888`；盒化后改矩形命中，o157 验收须复跑防回退）；(3) 表单提交坐标（o153 的 [FORM] 串口几何是按行/列打的，盒化后口径要迁移）。此三处是 o168 的既定回归清单，验收门禁须含 o153/o157 harness 复跑。
- **QuickJS/DOM 侧耦合有限但真实**：布局引擎本身不进 QuickJS；耦合点只有 els 注册表（MAXEL）与 patches——o172 扩容时 jsdom.c 的 style_cache[MAXELC] 等平行数组要同步扩（`jsdom.c:208` 的 MAXELC 与 browser.c MAXEL 的对应关系改一处漏一处就是内存越界）。每步凡动 MAXEL/MAXPATCH，回报里要写明两文件同步点。
- **内存**：盒树按元素数线性增长；给上限（建议 MAXBOX 与 MAXEL 对齐、1024 量级）并定义超限降级（超限元素只出行盒、不入盒树，与现 MAXEL 超限行为同构）。lines[] 1.7 MiB 静态数组在盒化后仍保留（行盒是盒内产物），总量可控。
- **性能量级（估算，须 o168 实测校准）**：现流式布局近线性、616 KiB 页未测耗时（无仪器，见 §1.4）；盒化后多一遍盒树构建＋绘制遍历，量级仍是 O(n) 但常数变大；真正的耗时大头历来是绘制侧的字形逐像素 fill_rect（`draw_text_run`）与图片缩放，TCG 下 640×480 JPEG 解码已实测约 1.25 s/帧（o160）——布局本身预计不是瓶颈，但**重排频率**是：JS patch 每次触发整页 layout()（现状已如此），flex/盒化后单次重排更贵，长页面＋高频 timer 的组合要观察。o168 加的 `[LAYOUT] ms=` 计时就是为此留的基线；若某步后大页布局 >数秒级，先记账再优化，不在功能步里顺手做性能手术。
- **最大风险（一条）**：**o168 盒化重构与 jsdom patch/click 两条已验通链路（o153 表单、o157 事件）同体，回退风险最高且故障形态会很像"JS 坏了"而非"布局坏了"**——历史上 o150 的 #GP 就出在这片交界（根因是栈溢出、表象是脚本路径崩，见 AGENTS.md o151 条）。对策已写进 o168 步内：门禁含 o153/o157/o163/o164 四套 harness 复跑＋[STK] hwm 哨兵复核，新盒树分配走静态池不走深递归（防再踩线程栈）。

---

## 5. 结论速览

- 现状一句话：字符行排字机——文本内容完整、版式几何为零；CSS 是 9 字段的"行染色"子集。
- 差距前三：①无盒（几何不存在）②display 只认 none ③级联/继承/选择器系统性偏离。
- 分步序：**o168 盒地基＋级联 → o169 单位/display/表格 → o170 Flex → o171 定位/层叠 → o172 选择器/变量/@media → o173 Grid/float/文本收官**，共 6 步，步步有对照页＋[BOX] 几何断言验收。
- 最大风险：o168 与 patch/click 链同体，回退面最大，门禁与防栈溢出对策已在步内写明。
