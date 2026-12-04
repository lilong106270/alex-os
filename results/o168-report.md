# o168 报告：盒模型地基＋级联修正（浏览器长线③段第一步）

- 日期：2026-11-08
- 构建：`bf56dca85a390ec2ca97a72d920ce931b497f9339d4966c8adcf4ce2e7d359d1`（开工基线 o166 终版 `22e25d22…` 已先核对）
- 改动面：仅 `src/browser.c`（jsdom.c 一字未动）；新增验收资产 `tools/qemu_o168_test.py`、`tools/qemu_o168_navctl.py`、对照站 `~/workspace/.scratch-o61/o168-site/server.py`（:18098）
- 裁决：**本步收官**——自身验收 20/20、门禁 o153 3/3＋o157 4/4＋o163 9/9＋o164 12/12 全过（o157 的传输抖动见 §6）

## 1. 盒树地基

- `box_t` 静态池 **MAXBOX 1024**（禁深递归，全迭代）：字段 elidx/parent/tag、边框盒 x/y/w/h、内容盒 cx/cy/cw/ch、有效 margin 四边、有效边框宽/色、is_block、computed display、行跨度。`els[]` 新增 `box` 索引与盒互引。
- 包含块＝最近块级祖先的盒（根盒为 body，cx=0、cw=cols_w×8）。水平几何在元素开启时算：`x = 父cx + margin-left`；`cw = width 属性（px）或 父cw − (左右 margin+padding+border)`；`cx = x + border + padding-left`。
- **垂直几何走既有行流物化**（本步关键设计）：margin/border/padding 都变成行流里的 spacer 行（任意 px 高），盒的 y/cy/ch/h 由布局游标 `page_y` 与逐行 `line_y[]` 实测得出——盒几何与实际渲染按构造恒等，滚动/点击/渲染不可能与盒脱节。行内盒在 layout 后处理按元素行跨度（line_y/lineh 求和＋文本宽）定几何。
- margin 保留**旧引擎的丢弃语义**（有意保留、且是门禁几何的命根）：margin-top 只在前一行有内容时物化（页/父盒顶部的块不产生顶 margin，与旧 `add_blank_if_content` 行为一致）；margin-bottom 按补 padding 前的行状态判定、其后物化。UA 默认改 px：h1–h6/p 的 margin 为 16（＝旧 1 空行）、blockquote padding-left 32（＝旧 4 列）。
- 每行新增 `linex[]`＝所属块盒的 content x：渲染与点击命中都按 linex 偏移文本，**行字节内不再塞缩进空格**（旧 padl 塞空格已删）；emit_text 的换行宽度改为最内层块盒的 cw/8。边框在 browser_render 里从盒树按视口裁剪绘制（仅作者边框）。

## 2. 级联修正

- `cdelta` 扩为真几何集：margin/padding 四边（px）、border（宽/样式/色）、width/height、line-height、display 枚举，另加每规则/每 inline 的 **!important 副 delta**（parse_decls 按尾缀 `!important` 分流）。
- 级联顺序（style_for 重写）：UA 默认 ＜ 作者普通（**specificity 升序、同级按来源序**）＜ inline 普通 ＜ 作者 !important ＜ inline !important。specificity 标量：tag 1、class 10、**tag.cls 复合 11**、id 100。
- 复合选择器 tag.cls 不再丢弃：css_parse_block 解析出 kind=3（sel=tag、sel2=class，两段都须匹配）；带空格的后代选择器仍丢弃（o172 范围，未提前做）。
- 继承：全级联后仍未设的可继承属性（color/bold/scale/align/line-height）从父元素**已计算**样式填入（父＝元素栈顶）。验收实证：`body{color:#112233}` 对无规则的 span 生效（JS 读回 beacon 112233）。
- JS 侧：el.style 写入同样走 !important 分流；getComputedStyle 的 display 返回记录的真实关键字（flex/grid/inline-block 等）。

## 3. CSS 入口扩容与内存账

| 项 | 旧 | 新 | 静态增量 |
|---|---|---|---|
| css_pool | 64 KiB | **512 KiB** | +458,752 B |
| MAXRULES | 128 | **1024** | crule 72B→196B（含 sel2＋双 delta），池 9,216→200,704 B，**+191,488 B** |
| prescan 来源上限 | 8 | **32** | — |
| 外链 CSS 抓取上限 | 256 KiB | **512 KiB**（=CSS_POOL） | —（复用 imgfetch 3MiB 缓冲） |
| MAXSEG | 1024 | **4096** | +49,152 B |
| MAXLINK | 96 | **512** | +109,824 B |
| boxes 池（新） | — | 1024×76B | +77,824 B |
| linex[]/line_y[]（新） | — | 2B/4B × 8192 行 | +49,152 B |
| **静态总量增量** | | | **≈ +936,192 B（约 0.89 MiB）** |

EFI 文件 5,348,352 → 5,362,688 B（+14,336，增量基本在 BSS 不占文件）；装载镜像约 +0.9 MiB，SELFIMG_CAP 8 MiB 仍有余量。实证：92 KiB／1002 条规则的样式表整张吃下（串口 `[CSS] rules 000003EA pool 000157E7`），第 1001 条规则 `#tgt{color:#123456}` 实际生效（JS 读回 beacon）。

## 4. display 记账（只识别、不假装）

parse_decls 把 display 记录为枚举（block/inline/inline-block/flex/grid/none/other），none 仍派生 hide。flex/grid 元素按块流降级渲染，每次 layout 计数并打印 `[CSS] display:flex degraded=N display:grid degraded=M`，盒转储带 `d=` 值（flex=3/grid=4）。验收页实证 f1 的 d=3、g1 的 d=4。真 flex 在 o170、真 grid 在 o173。

## 5. 诊断

每次导航预算 6 次：`[LAYOUT] ms=<布局耗时> boxes=<盒数>`＋最多 64 个 `[BOX] i= tag= id= x= y= w= h= cx= cy= cw= ch= d=`（全 hex）。本步页样本 ms=0–30（10ms tick 分辨率）。这套转储即 o169+ 的数值断言通道。

## 6. 验收与门禁结果

**自身验收（tools/qemu_o168_test.py，GOP-only rig，RESULT: 20/20 PASS，证据 results/o168-serial.log＋o168-box.ppm）**：
- 盒几何数值断言全中：#outer（margin-left 40/padding-left 24/border 4/width 400）＝ x40 y32 w432 h92 cx68 cy52 cw400；#inner（嵌套、margin 16/padding 8/border 2/width 200）＝ x84 y84 w220 h36 cx94 cy94 cw200，与手算逐一吻合。
- GOP 截图像素断言：外框红边 4128 px、内框绿边 1008 px；绿框相对红框偏移 dx=44 dy=52（与盒几何差分一致）；红顶边横贯 432 px（＝#outer 的 w）。
- 级联 beacon 五连：ff0000（tag）→ ffff00（复合压 class）→ 0000ff（id 压复合）→ ff00ff（!important 压 id）→ 112233（继承）。
- 大样式表、flex/grid 记账、零 FAULT/SFRAME/park-offstack/halting、[SWIN] 正常，均 pass。

**门禁四套**：
- o153（表单提交）：**3/3 PASS**（写死座席点击 200,160 命中、GET/POST 都通——页首 margin 丢弃语义保住了行几何）。
- o157（DOM 事件/XHR）：**4/4 PASS**（第 4 轮）。前三轮签名均为环境抖动：第 1 轮 xhr2 页 `[NET] http 000` 取页失败、第 2 轮打字整体没落地（串口零 [NET]）、第 3 轮仍是 xhr2 页 http 000；dom/domclick（布局/点击敏感项）在页面送达的每一轮都 pass。宿主争用下单轮时长已涨至约 290–415s，属 o157b 已记档的接收停滞类 flake，非本步回归。
- o163：**9/9 PASS**。o164：**12/12 PASS**。

**[STK] hwm（如实给数＋定性）**：本步验收场 tid1 峰值 **0x9148**，高于 o157b/o164 场的 0x4400。已做对照实验定性（tools/qemu_o168_navctl.py，证据 results/o168-navctl-serial.log）：一张**零 CSS、零 o168 特性**、脚本只有 `location.href=` 导航的页，同样把 tid1 推到 **0x9118**（与 0x9148 差 48B）——峰值来自既有的「JS 同步导航嵌套」（eval→location→load→嵌套 begin_page）机制，与本步布局/级联代码无关，本步每帧增量仅百字节级。绝对水位 37,192B 占 192KiB 线程栈 19%，且每 runtime 的 JS 96KiB 预算仍独立生效；判定为既有机制的首次被测（o157b/o164 场次的页面不做 JS 发起导航），非本步引入的回归。

## 7. 与评估口径的偏差（及理由）

1. **点击分发未改盒矩形优先**（o167 §3 构想）：点击仍按元素行跨度解析（o157 已验通路径）。普通流里行跨度与盒的行范围同源，矩形命中只有在横向构图（o170 flex/o171 定位）出现后才有意义；els↔box 互引已就位，切换留到那时。本步动它只会给门禁点击几何引入无谓风险。
2. **margin/padding 以 spacer 行物化进既有行流**，而非独立的纯几何树：盒的纵向几何定义为实际渲染几何（WYSIWYG 口径），滚动/点击/行高三者按构造一致；代价是 margin 保留旧丢弃语义（见 §1），这同时是 o153/o157 门禁几何的前提。
3. margin 简写 `auto` 按 0 处理（居中是 o169 的单位步）；`%`/em/rem/vw 单位由 px_val 拒绝（o169）；inline-block 只记账、布局仍按标签性质（横排盒语义留 o170）；dashed/dotted 边框按实线绘制；height 只写盒 ch 不裁剪溢出内容（overflow 是 o171）。
4. 锚点订正（o167 对照现树）：prescan 外链 CSS 走 fetch_binary（上限 262144→已改 CSS_POOL），不是评估转述里的 fetch_url_alloc；其余锚点（cdelta 9 字段、style_for 三趟、prescan 8 来源、池 64KiB/128 规则）与现树一致。另：o153/o157 现行 harness 是 HMP 监视器＋maker 显式 --efi/--out 口径，本步 harness 按现行 o153 rig 镜像（仅去掉 virtio-gpu）。

## 8. 遗留与下一步

- o169 按既定序：单位（%/em/rem/vw、min/max、margin auto）＋display 语义化＋表格真布局。
- 本步新增长尾：inline 盒的 x 取包含块 cx（行内横向位置未细分，待 o170 横向构图时细化）；盒池 1024 与 MAXEL 96 的关系（JS 可见元素仍 96，盒可先满——超限元素无盒、几何断言查不到，已在 [BOX] 计数里可见）。
