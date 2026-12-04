# o196 浏览器外壳段评估：多标签 / 书签 / 历史 / 下载管理 / 页内查找 / 缩放

- 日期：2026-11-12
- 定位：**评估稿**（只读侦察，未改产品代码，未跑 QEMU）
- 基线构建：`35a06c1dd499d6b5ebe227cc3700ddfbd4ec12f27ef96755ca23b2519368753f`（5,953,024 B，o194/o195 收官构建；开工已核对树内 `build/BOOTX64.EFI` sha256 一致）
- 工具链：qemu-system-x86_64 / clang / ld.lld / musl-gcc / go / rustc / ffmpeg 全在，pkg-config 四库对基准（评估未用）
- 前置定案：results/o195-report.md（2026-11-12）——媒体段（o192–o194）收官，主验收 136 项＋门禁 56 项＋install 17 项共 209 项全过；o192–o194 的媒体能力（`<video>` MJPEG、JS 媒体 API、controls 播放条、`<audio>` WAV）全部就绪，是外壳段的复用底座。

## §0 结论（先说）

外壳段可做，分六步实现（o197–o202）＋一段收官回归（o203），**全部可在本地验收**，无 NAS 依赖。现状是一句话：**浏览器只有一个窗口、一个页面、一套全局静态状态**——多标签、书签、持久历史、下载管理、页内查找、缩放六项里，前五项是零或近零，缩放只有 CSS 字号这一半。

- 最现成的两块：①历史栈（`hist[10][256]` 已有前后导航，只缺持久化＋列表页）；②下载引擎（o187 的取回、落盘、改名、sha 全有，只缺管理界面——但注意：当前下载是**同步阻塞**的，进度/取消须先把下载改成异步泵，这是本段最大的一处设计工作）。
- 最难的一块是多标签：不是加一个数组就完事——当前全部浏览器状态都是**文件级静态全局量**（`cur_url`、`page`、`hist`、`scroll_lines`、`els[]`、`links[]`、`lines[]`、媒体 `vids[]`/`auds[]`、JS 堆），标签切换意味着这些状态要按标签分片保存/恢复，或重构为每标签一份。实施步必须先定分片方案（§3 取舍 1），否则验收会在切换丢状态上反复。
- 最便宜的两块：页内查找（文本只存在 `lines[]` 行缓冲里，沿行走一遍即可）和缩放（`layout()` 已有按列宽重排的触发点，字号有 `linefs[]` 每行像素值，只缺一个缩放因子与重算入口）。
- 诚实边界：浏览器窗口是桌面 11 个固定槽位之一（840x500，见 §1.1），标签栏、查找栏、下载架都要从这 500px 高里再切空间；窗口本身不可改大小（`wm_open_app` 固定几何），外壳 UI 必须按“窄条”设计，不能照搬桌面浏览器的宽版式。

## §1 现状逐项表

### 1.1 多标签：零（浏览器＝桌面上的一个固定窗口，一次一个页面）

- 窗口模型：`src/desktop.c:117` `enum { W_FILES=0, W_SYSTEM=1, W_HELP=2, W_BROWSER=3, W_STORE=4, W_EDITOR=5, W_SETTINGS=6, W_TERM=7, W_AI=8, W_USER0=9, W_USER1=10, W_COUNT=11 }`；`desktop.c:118-121` `win_t { x, y, w, h, z; open, minimized; title; key; ... canvas }`，`wins[W_COUNT]` 固定 11 槽；`desktop.c:813` `wins[W_BROWSER] = (win_t){ 110, 46, 840, 500, ... "Browser", "browser" }`——几何写死，不可拖拽改大小（`close_app` 1378、`toggle_maximize` 只改两档，`desktop.c:1392` 明确 `app >= W_USER0` 才自行定尺寸，浏览器不在此列）。
- 打开路径唯一：`src/shell.c:212` `gui browser` / `browser` → `wm_open_app(3)`；桌面磁贴 `desktop.c:1442/1921` 同款。**没有第二种打开方式**——`gui browser` 重复敲只会把同一个窗口提到前面，不会开第二个浏览器窗口。
- 无标签符号：全树 `tab` 一词只出现在三处无关位置——`browser.c:423` GBK/Big5 码表变量名、`jsdom.c:2226-2228` TypedArray 缓冲变量、`table` 家族；**无 `tab_t`、无 `tabs[]`、无 `cur_tab`、无标签栏绘制**。`window.open` / `target="_blank"` 全树零命中——链接永远在当前页导航（`browser_click` 8244/8255 `browser_navigate(links[].url)`）。
- 状态全是全局静态量（切换标签时必须分片的清单）：`cur_url[2048]`（browser.c:46）、`page`/`pagelen`（PAGE_CAP 2 MiB，browser.c:36）、`hist[10][256]`＋`hpos`/`hcount`（browser.c:94，见 §1.2）、`scroll_lines`、`lines[][~100]`/`linelen[]`/`lineh[]`/`linefs[]`（MAXL 8192，browser.c:38）、`els[]`（MAXEL 1024，browser.c:631）、`links[]`（MAXLINK 512，browser.c:40）、`forms[]`、`vids[]`（o192，VID_MAX）、`auds[]`（o194）、`jsdom` 的 JS 堆与 `editbuf[256]`（browser.c:96）。`browser_reset`（browser.c:7425 起）是唯一的状态清零点，导航不建新状态。
- 工具栏现状（`browser_render`，browser.c:7595-7615）：三个 26px 按钮——`<` 后退（x+8）、`>` 前进（x+38）、`R` 重载（x+68），地址栏 `rect(x+100, by+4, w-108, 22)`，显示 `cur_url` 或编辑中的 `editbuf`（超长右截，`(w-116)/8` 字符）；点击分发 `browser_click` 8095-8100（ry 4..28：rx<34 后退、<64 前进、<94 重载、>=100 进地址栏编辑）。内容区 `ctop = by+34`，高 `h-24-34-18`；底部 18px 状态行 `txt(x+8, y+h-17, status, DIMC)`（browser.c:7809，`status[96]`，browser.c:48）。
- 键盘现状（`browser_key`，browser.c:8278-8316）：编辑态只处理地址栏/文件路径（Enter 导航、Esc 取消、Backspace）；非编辑态只有 PgUp/PgDn（400px 跳）、Up/Down（逐行滚动）。**`mods` 参数除 `basc()` 取字符外基本被忽略——无 Ctrl+T / Ctrl+W / Ctrl+Tab / Ctrl+L 等任何快捷键**。
- 缺口清单：标签表（每标签的 URL/标题/历史栈/滚动位置/页面快照或重载策略）、标签栏绘制（窗口 840px 宽内切出一条，标题取 `browser_title()` browser.c:7428）、新建/关闭/切换入口（按钮＋键盘）、切换时的状态保存/恢复（或按标签重载页面的降级方案，见 §3 取舍 1）、标签溢出策略（窗口窄，标签数上限须定）。

### 1.2 书签 / 历史：历史有栈无持久无列表；书签全树为零

- 书签：`grep -rni bookmark` 全树 **0 命中**——无存储、无 UI、无 JS API、无 `gui` 子命令。`about:start` 起始页（browser.c:7076-7089 `START_HTML`）是唯一“常用地址”形态：两条写死的本地测试站链接＋一条 `file:///README.HTM`，不是书签。
- 历史栈存在但很小：`browser.c:94` `static char hist[10][256]`；`browser_navigate`（browser.c:7175-7186）入栈（前进分支截断、满 10 条丢最旧、URL 经 `scopy(...,256)` 截断）；`browser_back` / `browser_forward`（browser.c:7188-7189）只动 `hpos` 后 `browser_load(hist[hpos])`；工具栏 `<`/`>` 即此二者。`browser.c:7986-7991` POST 提交同款入栈。
- 历史**不持久**：`hist` 是纯内存静态数组，全树无任何把它写盘的代码；重启/重进浏览器后 `browser_reset`（browser.c:7425）`hist[0]="about:start", hpos=0, hcount=1`。无 `/WEBDATA/` 历史文件（见 §2 存储口径）。
- 历史**无列表界面**：无 `about:history`、无下拉、无侧栏；唯一能看到历史的办法是反复点 `<`/`>` 逐页回退。无条目标元数据——只存 URL 字符串，无标题、无时间、无访问次数（`desktop.c:163-176` 的 `hist_text[8][48]` 是**通知历史**，与浏览历史无关，不要混淆）。
- JS 侧同样为零：`jsdom.c` 中 `history` / `window.find` **0 命中**——无 `history.back()/forward()/length`，无 `location` 之外的导航 API。
- 缺口清单：书签存储（增/删/判重/按 URL 查）＋书签页（`about:bookmarks`，点击打开）＋入口（工具栏星标按钮或地址栏内按钮，见 §3 取舍 2）；历史持久化（落盘＋启动读回＋损坏回退空态）＋历史页（`about:history`，按时间倒序、点击打开、清空按钮）＋条目上限（建议 64 条，见 §3）。

### 1.3 下载管理：引擎完整（o187），管理界面为零

- 引擎现状（o187，全部可用）：
  - 触发：`Content-Disposition: attachment`（`net_http_req_cb` 扫描，net.c:2733）或 `<a download>` 强制（`browser_click` 8243/8254 → `browser_download`）；`link_t.dl` / `dlname[96]`（browser.c:77）。
  - 取回与落盘：`net_http_get_dl`（net.c:2962）流式边收边写 `/DOWNLOADS/<name>`（`fs_mkdir("/DOWNLOADS")` net.c:2181/2231；文件名清洗禁穿越；同名改名 `-1` 起）；`dl_result_t`（net.h:约 110-124）：`active/failed/forced/filename[128]/path[176]/bytes/total/has_total/status/sha[65]`；单文件上限 `DL_MAX (64u*1024u*1024u)`（net.c:1634，超限置 `dl_failed`，net.c:2179）。
  - 完成页：`show_download_page`（browser.c:8038-8073）按 `dl` 合成一段完成/失败 HTML（`Download complete / Saved to <path> / <N> bytes`），替换当前视图；`browser_download`（browser.c:8075-8093）先 `scopy(status,"Downloading...",96)` 再 `fetch_url(..., &dl, ...)`，完成后调 `show_download_page`。
- 管理界面**缺失项**（逐项核对过，全无）：
  1. **无下载列表**：没有任何代码读 `/DOWNLOADS/` 目录（无 `readdir`/`fs_list` 调用点）；完成页是单次、一次性的——导航离开即丢，无处回看已下载文件。
  2. **无进度显示**：`browser_download` 是**同步阻塞**调用——整段下载期间浏览器不响应输入、不重绘，`status` 只写死 `"Downloading..."`，无字节数/百分比/速率；`dl_result_t.bytes/total` 只在完成后被 `show_download_page` 读一次。
  3. **无取消/暂停/恢复**：`net_http_req_cb` 无取消钩子；下载中途无法中断（除非关机）；失败的半成品会被删除（`dl.failed` 时 partial file removed，net.h 注释），但用户无从触发。
  4. **无“打开/打开所在位置”**：完成页只印路径文本，不是链接；无与 Files 应用（W_FILES）的接线；文件只能事后在 shell/Files 里找。
  5. **无跨次状态**：`dl_result_t dl` 是 `browser_download` 内的**栈上局部量**，调用结束即消失；下载记录不进任何持久存储。
- 既有遗留（o187 报告原样承接，不在本段重定）：HTTPS 下载未接（`net_https_get` 无 drain 钩子）、POST 响应不触发下载、单文件 64 MiB 上限、同名改名上限 `-99`。
- 缺口清单：下载记录表（内存＋落盘，见 §2）＋`about:downloads` 列表页（文件名/大小/状态/时间，点击打开所在位置或直接打开）＋**异步化改造**（下载走 `net_async` 泵或独立 `net_dl_pump`，进度每拍更新、取消置标志位让 drain 提前返回——这是本段唯一的传输层改动，见 §3 取舍 3）。

### 1.4 页内查找：零

- 全树无 `find` 语义：`browser.c` 的 `find` 只出现在两处无关位置——CSS 自定义属性查找注释（browser.c:979 `find a custom property`）与解析器 `find '<'`（browser.c:2561）；`jsdom.c` 零命中。
- 无查找栏、无 Ctrl+F（`browser_key` 无此分支，见 §1.1）、无 `window.find` JS API、无匹配计数、无高亮绘制（行背景 `linebg[]` 是 CSS 背景色，无“搜索命中”着色通道；`browser_render` 的背景遍（browser.c:约 7650 起）只按 `linebg[]` 画）。
- 文本所在位置（查找的实现底座是现成的）：页面文本只存在行缓冲 `lines[][~100]`（`linelen[]` 每行长度）与元素表 `els[].st` 样式文本里；没有 DOM 文本索引，没有跨行归一化文本流。行内链接/表单段有 `segs[]`/`links[]`，但纯文本查找沿 `lines[]` 走一遍即可覆盖可见文本。
- 缺口清单：查找栏 UI（Ctrl+F 弹出、输入框复用 `editbuf` 编辑态机制、Esc 关闭）＋搜索执行（沿 `lines[]` 顺序匹配，大小写敏感/不敏感二选一，见 §3）＋上一个/下一个（跳转 `scroll_lines` 到命中行）＋命中计数与无结果提示＋命中行高亮（复用 `linebg[]` 临时着色或行首标记，关闭时还原）。

### 1.5 缩放：零（只有 CSS 字号这一半）

- 字号机制存在（o175）：`FS_DEFAULT 16`（browser.c:821，根字号 px）；`g_root_fs`（browser.c:822，rem 基准）；`linefs[MAXL]` 每行字号 px（browser.c:55，`u16`）；`style_for`/`style_resolve` 按 CSS `font-size`（em/rem/px）算出每行 `fspx`（browser.c:2517-2520、2861，上限 4096）；`line_text_px` / `draw_text_run` 按 `linefs[]` 计量与光栅化（browser.c:6427、6439、7727）。
- 但**没有页面缩放**：全树无 `zoom` 符号；`browser_key` 无 Ctrl+`+`/`-`/`0`（`mods` 被忽略，见 §1.1）；`browser_wheel`（browser.c:8318-8323）只做滚动（`scroll_lines += dz*3`），无 Ctrl+滚轮分支；无缩放因子状态量、无缩放持久化、无“仅文字缩放 vs 整页缩放”的区分。
- 可复用的重算入口：`browser_render`（browser.c:7613-7618）已有“列宽变化 → `layout()` 重算”触发（`last_cols != newcols` 时 `cols_w = newcols; layout();`）；缩放只需在字号计量处乘一个因子后走同一重算。`fontm` 度量层（src/fontm.c/h，o175）是字号换算的单点。
- 缺口清单：缩放因子状态（建议 `g_zoom` 百分比，50–200%，步进 10%）＋入口（Ctrl+`+`/`-`/`0` 与工具栏按钮二选一，见 §3）＋字号与布局的联动（只缩放字号会改换行，不缩放布局盒宽会留白——口径见 §3 取舍 4）＋缩放持久化（每会话即可，本段不做跨重启持久，见 §4）。

## §2 外壳相关资产盘点

| 资产 | 位置 | 外壳段复用点 |
|---|---|---|
| 桌面窗口系统 | desktop.c：`wins[W_COUNT]`（:121）、`wm_open_app`、`close_app`（:1378，仅 X 按钮与 GUI IPC 触发）、`render_all` / `wm_redraw`、`desktop_tick`（:2390） | 标签栏/查找栏/下载架都画在浏览器窗口内（`browser_render` 的 `x,y,w,h` 参数内），不另开窗口；**注意**：2026-11-12 实机反馈已定案——下层窗口自刷无视 z 序（`desktop_tick` 里 W_SYSTEM 每拍直写帧缓冲）、且无命令/键盘关窗路径；外壳段新增的任何常驻自刷 UI（下载进度条）必须走 `render_all` 式 z 序合成，不要学 W_SYSTEM 的直写 |
| `gui` 命令表 | shell.c:208-218（`gui` / `gui files/system/help/browser/store/term/settings/ai`、`edit`） | 外壳段可加 `gui downloads` / `gui bookmarks` 之类的直达命令（与窗口管理批的 `gui close` 建议同线，但那一批排在浏览器收尾之后——外壳段只加自己需要的命令，不抢修窗口管理批） |
| 浏览器工具栏 | browser.c:7595-7615（三个按钮＋地址栏）、8095-8100（点击分发） | 标签栏放在工具栏**上方**（窗口标题栏 y+24 之下、工具栏 by+4 之上无空位——须从内容区高度里切，见 §3 取舍 5）；新按钮（书签星标、下载、查找）复用 26px 按钮格，地址栏随之缩短 |
| controls 播放条 | browser.c:63 `linectl[MAXL]`、3241-3259（行级控制行登记）、7705 起（40px `>`/`\|\|` 按钮＋indeterminate 进度轨＋`"f N"` 文字）、8206（点击分发） | **外壳段控件的唯一现成模板**：行级控件＝`lineXXX[]` 登记＋`browser_render` 分支绘制＋`browser_click` 分支分发；下载进度条、查找栏都可仿此做成“行级控件”，不碰盒布局；注意 controls 的 JS setter 是 no-op（o193 已知边界）——外壳控件的状态以 C 侧为准 |
| 媒体状态 | browser.c `vids[]` / `auds[]`、net.c `media_tab`、`med_evq`（o193） | 标签切换时媒体状态必须随标签分片（见 §3 取舍 1）；否则切走标签再切回，视频会停在旧帧或事件错乱 |
| 存储口径（o181） | net.c:1130-1200 `webdata_save` / `webdata_load`（:1145/:1157）：`[magic 4B][u32 ver=1 LE][u32 count LE][count × rec_len 定长记录][SHA-256 32B]`；损坏整文件丢弃回退空态（fail-closed）；`/WEBDATA/` 先 mkdir；**锁纪律：两个 helper 都会 sleep（fs_lock），绝不在 `net_rx_lock` 自旋锁下调用** | 书签/历史/下载记录三者全部走此口径：`/WEBDATA/BKM.DB`（magic `BKM1`）、`/WEBDATA/HIST.DB`（magic `HST1`）、`/WEBDATA/DL.DB`（magic `DLD1`）；cookie jar（`CKJ1`，MAXCOOKIE 128）与 LS.DB（MAXLS 128）是容量参照——书签建议 64 条、历史建议 64 条、下载记录建议 32 条；记录定长化（URL 256B＋标题 64B＋时间戳 u32 之类），不定长字段不进文件 |
| 起始页 | browser.c:7076-7089 `START_HTML`（`about:start`） | `about:bookmarks` / `about:history` / `about:downloads` 三个内部页仿此做成 C 侧合成 HTML（`show_download_page` 同款手法，browser.c:8038），不走网络；`about:` 前缀已有 `browser_navigate` 直通（browser.c:7177） |
| 测试站与 harness | `~/workspace/.scratch-o61/o192-site/`（:19201，MJPEG＋o193 三页）、`~/workspace/.scratch-o61/o194-site/`（:19401，音频三页）、tools/qemu_o19X_test.py 系列 | 外壳段验收复用同一批站＋同款 beacon 机制（页面内 JS 经 `/beacon` 回传断言）；多标签验收需一个多页站点（o150-site 的静态页即可）；下载管理验收复用 o187 站（:18701，大文件＋CD 头） |

## §3 分步序（o197 起）

| 步 | 内容 | 改动范围 | 验收口径 |
|---|---|---|---|
| **o197** | 历史持久化＋历史页 | browser.c：`hist` 10→64 条（URL 256B＋标题 64B＋时间 u32 定长记录）；启动读回＋导航后写回（`webdata_save/load`，`/WEBDATA/HIST.DB`，`HST1`）；`about:history` 合成页（倒序、点击打开、清空按钮）；后退/前进语义不变 | 新 harness：导航 12 页→后退链与前进链逐项对；重启后历史页仍列出 12 条（损坏文件时回退空态）；清空后 0 条；halt 扫描；门禁六套 |
| **o198** | 书签 | browser.c＋net.c：书签表 64 条（`/WEBDATA/BKM.DB`，`BKM1`，同款落盘）；工具栏星标按钮（当前页加/取消，状态随 `cur_url` 变）；`about:bookmarks` 合成页（点击打开、删除按钮）；判重（同 URL 只存一条） | 验收：加 8 条→重启后 8 条都在→删 2 条剩 6→重复添加仍 8→点一条打开到正确页；halt 扫描；门禁六套 |
| **o199** | 多标签核心 | browser.c：标签表（建议上限 8，见取舍 1）；标签栏绘制（标题＝`browser_title()`，活动标签高亮）；新建（按钮＋Ctrl+T）、关闭（按钮＋Ctrl+W）、切换（点击＋Ctrl+Tab）；每标签分片保存 `cur_url`＋`hist`＋`scroll_lines`（页面体按需重载，见取舍 1） | 验收：开 3 标签各导航不同页→切换后 URL/滚动位置/历史栈各自正确→关中间标签→新标签为 `about:start`→8 个上限第 9 个拒绝并有提示；halt 扫描；门禁六套 |
| **o200** | 下载管理 | net.c＋browser.c：下载异步化（`net_dl_pump` 或复用 `net_async` 泵，进度＝`dl.bytes/total` 每拍更新）；下载记录表 32 条（内存＋`/WEBDATA/DL.DB`，`DLD1`）；`about:downloads` 列表页（文件名/大小/状态/时间、取消按钮、完成后“打开所在位置”链到 Files 应用）；取消置标志让 drain 提前返回并删半成品 | 验收：o187 站并行 2 个下载→列表页两进度都在涨→取消其中一个（半成品删除、记录标 cancelled）→另一个完成（sha 逐字对）→重启后记录仍在；halt 扫描；门禁六套 |
| **o201** | 页内查找 | browser.c：查找栏（Ctrl+F 弹出，复用 `editbuf` 编辑态；Esc 关闭）；沿 `lines[]` 顺序匹配（大小写不敏感，见取舍 6）；上一个/下一个（`scroll_lines` 跳到命中行）；命中计数＋无结果提示；命中行临时着色（`linebg[]`，关闭还原） | 验收：长页找高频词→计数与宿主 grep 一致→下一个循环回到首个→无结果词有提示→Esc 关闭后着色还原；halt 扫描；门禁六套 |
| **o202** | 页面缩放 | browser.c＋fontm：`g_zoom`（50–200%，步进 10%，默认 100%）；入口 Ctrl+`+`/`-`/`0`（＋工具栏按钮二选一，见取舍 4）；字号计量处乘因子后走现有 `layout()` 重算触发；状态行显示当前百分比 | 验收：缩放 150% 后行数增多、字形 px 变大（截帧量 `line_text_px` 或串口量行数）→缩到 50% 行数减少→Ctrl+0 回 100%→导航后缩放保持（会话内）；halt 扫描；门禁六套 |
| **o203** | 外壳段收官回归 | 全量复核 o197–o202 主验收＋标准门禁六套＋20 站＋install 17/17；段总账（各步验收数、已知边界清单） | 报告 results/o203-report.md；全轮零 halt；段收官结论 |

- 步号说明：o197–o202 各为一小步（一次一个改动、按序推进）；o203 为段收官回归（仿 o190/o195）。
- 依赖链：o197 与 o198 相互独立（只共享存储口径）；**o199 依赖 o197 的历史模型**（每标签一份历史栈——o197 若把历史做成全局单表，o199 要返工，故 o197 的记录结构须按“可装进标签”设计）；o200 依赖 o187 引擎但**不依赖** o199（下载是浏览器全局动作，不归属标签）；o201、o202 各自独立，可与 o197/o198 并行思想但仍按序做（单线）。
- 20 站与 install：o197–o202 不改取回/布局/播种（o202 动字号计量但不改 CSS 解析），一般不跑（o203 段收官时统一跑）；若某步动了 layout/fetch 公共路径，须在该步内补跑受影响的门禁。

## §4 关键设计取舍（供实施步参考，不在本评估稿定案）

1. **标签状态分片：全量快照 vs 轻量重载**。全量快照（每标签存 `page` 2 MiB＋`lines[]`＋`els[]`＋JS 堆）最保真，但 8 标签 × 2 MiB 页面缓冲即 16 MiB，且 JS 堆无法快照——**不可行**。轻量方案：每标签只存 `cur_url`＋`hist[10]`＋`scroll_lines`＋标题，切换时 `browser_load(url)` 重载页面并恢复滚动位置；代价是切换有一次网络往返（本地站约 1 拍可接受）、表单未提交内容与媒体播放进度丢失（**如实写进已知边界，不做假恢复**）。建议轻量先行。
2. **书签入口：工具栏星标 vs 地址栏内按钮**。工具栏已有 3 按钮＋地址栏（browser.c:7599-7604），再加星标会把地址栏从 `w-108` 压到 `w-134`（840px 窗口内仍够约 88 字符）；地址栏内按钮则要动 `editbuf` 绘制。建议工具栏星标（改动面小），书签状态（已收藏/未收藏）用 `*` / `+` 字符区分，不画位图。
3. **下载异步化：复用 `net_async` 泵 vs 独立 `net_dl_pump`**。`net_async`（o182）已有 1 活动＋FIFO 待办（NET_ASYNC_MAX=4）与 sink 逐块回调（`cap_sink_cb` net.c:2341），下载可挂一个异步槽、用 sink 写盘；但 `net_async` 的完成语义是“整包进 `cap_buf`”，下载要改成“sink 直接写盘、不攒包”，且取消要能在 drain 循环里提前返回。独立泵改动面更干净（仿 `net_ws_pump`/`net_media_pump` 的专用槽模式），但多一套泵。实施步二选一，**验收口径不变**（进度可见、可取消）。
4. **缩放联动：只缩放字号 vs 字号＋布局盒宽**。只缩放字号（`linefs[]` × 因子）会改换行但盒宽（`cols_w` 由窗口宽定，browser.c:7613）不动——150% 时行变短、右侧留白大；盒宽同缩则要动 `box_begin` 的宽度分派（o168–o173 的盒机）。建议 o202 只做字号缩放＋换行重算（诚实口径：这是“文字缩放”，不是整页缩放），整页缩放留网络现代化之后再议。
5. **标签栏的垂直预算**：浏览器窗口高 500px，标题栏占 24px（`by = y+24`）、工具栏占 34px（`ctop = by+34`）、状态行 18px，内容区只剩约 424px。标签栏一条约 24px——从内容区切（内容区 424→400px）或从工具栏合并（标签栏与工具栏并排会挤掉地址栏）。建议从内容区切，验收页按 400px 内容高算行数。
6. **查找大小写**：建议大小写不敏感（与主流浏览器默认一致，少一个开关）；精确匹配需求留后续。

## §5 明确不做的项

- 跨重启的标签会话恢复（标签只在会话内存在；重启后回到单标签 `about:start`——o199 验收写明此口径，不做假恢复）。
- 书签/历史同步、多设备同步（无账号体系，见 o180 已定为不做）。
- 隐私/无痕模式（无 cookie 分区机制，见 o181；不敢做假分区）。
- 扩展、插件、用户脚本（无扩展 API 底座）。
- 标签分组、标签固定、标签搜索（标签数上限 8，够用即止）。
- 下载调度、断点续传、BT/磁力（`net_http_get_dl` 是单流整包下载，无 Range 续传接口）。
- PDF 阅读器、打印（无打印后端）。
- 开发者工具（无 DOM 检查器底座；串口 `[BROWSE]` 行即调试面）。
- 收藏夹导入/导出（HTML 导入须解析器支持文件上传到书签表，留后续）。

## §6 已知边界（进段收官时复核）

- 标签切换轻量重载：表单未提交内容、媒体播放进度、JS 运行时状态不随标签保留（§4 取舍 1 的诚实口径）。
- 历史 64 条、书签 64 条、下载记录 32 条——超限丢最旧（与 cookie jar 128 条同款环形口径，不静默失败）。
- 下载仍走同步取回直到 o200 落地；o200 之前下载大文件期间浏览器无响应（o187 既有属性）。
- 缩放只是文字缩放（§4 取舍 4），不是整页缩放；`g_zoom` 只在会话内保持。
- 桌面窗口 840x500 固定几何：标签栏＋工具栏＋查找栏同时出现时内容区最窄约 376px，验收页须按此算行数。
- 实机输入路径毛病（2026-11-12 Chromebook 3 实证：PS/2 打歪行、字符替换）会影响地址栏打字验收——harness 须凭 beacon/串口裁决，不凭 typed 文本；与 o190 的打字损坏同款处置。
- 2026-11-12 实机定案的窗口管理批（下层自刷无视 z 序、无命令关窗、焦点串）仍排在浏览器收尾之后修——外壳段新增 UI 若依赖窗口管理修向，须在实施步里写明等待项，不得先斩后奏。
