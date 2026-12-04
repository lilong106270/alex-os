# o200 下载管理 — 收官报告

- **基线**：o199 收官构建 `66252235…`（5,965,312 B）
- **终版构建**：`ba26a284447c2686bbb190245f18baa7a4caa4954a6d5e69c51690cef8cfdc4b`（5,991,424 B）
- **签名槽**：CABND `0x5b3290` / FONT `0x5b3310`（fresh map RVA `0x5b5090`/`0x5b5110`＋marker 字节搜索＋PE 节头换算，三法一致；`.data` VA `0x5b5000` raw `0x5b3200`）
- **口径**：o196 评估稿 §3 的 o200 行定版；install 不跑（不改播种）、20 站不跑（不改取回/布局）

## 1. 实现要点（browser.c＋net.c）

**传输层唯一改动：下载引擎异步化。** 新建 `net_dl_pump`（挂 `browser_tick` 的泵链，`net_media_pump` 之后；`net.h` 声明 `net_dl_submit`/`net_dl_pump`/`net_dl_pending`/`net_dl_take_done`/`net_dl_query`/`net_dl_cancel_tag`）。泵三段式：Part A 锁外 DNS＋锁内复核写回；Part B `net_busy` 原子 try-take＋`net_rx_lock`，含 cancel sweep 优先、CONNECT/SEND/DRAIN 三阶段；Part C 锁外收尾＋cookie 落盘。复用 o187 全部下载机械（`http_drain`＋`dl_activate`＋`dl_sink_cb`＋`dl_finish`），不另写第二套路径；`net_http_get_dl` 同步语义保留作底层分块读取。DLP_MAX 4 并行记录；阶段复用 ANET_PHASE_*；SEND 建 GET 请求仿 `anet_build_req`（HTTP/1.0、Host、Cookie、UA、Accept，无缓存/条件头/multipart）；DRAIN 每拍≤8 轮 `net_poll`＋`http_drain`，`http_consumed` 变化即发 TF_ACK（o193-fix2 教训）；deadline 初值 now+12000，下载激活且有新数据时再推 120s（仿 o187 同步路），停滞 600 tick（6s）判失败；完成谓词与同步路一致。进度 beacon `[DL] progress` 每 256 KiB 一行（B14 起带 `tag=`）。

**记录表＋落盘。** 32 条定长记录 `dl_rec_t`（`sizeof`=800 B：url[256]、filename[128]、path[176]、bytes/total/has_total、status 0 进行中/1 完成/2 失败/3 已取消、ts、sha[65]、tag、is_download、hops、attempts、force_name[128]、is_nav、used），落盘 `/WEBDATA/DL.DB`（magic `DLD1`，复用 o181/o197 的 webdata_save/load 口径：magic＋版本＋SHA-256，损坏回退空态）。`dl_save` 每次存全部 32 槽（稀疏表、数组下标稳定，Cancel 链按下标寻址才安全）。重启口径：IN_PROGRESS 且 is_download→FAILED、IN_PROGRESS 且 is_nav 且 !is_download→丢弃（那是一次页面加载）、tag 一律复位 -1（泵 tag 是每 boot 的），随后写回。

**导航/页面竞争。** 导航记录的 sink 用 browser.c 的 `nav_sink`（ctx 传 generation：只接受与当前 `nav_sink_gen` 相符的字节，过时记录的字节丢弃；sink_off 在提交成功后才清零——B2fix：先算候选 gen、submit 成功后再提交 gen＋清零，失败不误杀在途旧导航的 sink）；`dl_nav_tag` 记录最新允许渲染的导航 tag，settle 只对 tag==dl_nav_tag 的导航渲染页面/显示完成页（用户已导航走则只更新 DL 表＋状态行，不抢屏）；任何同步写 `page` 的路径入口先调 `browser_invalidate_nav()`（gen++、dl_nav_tag=-1），不取消泵记录（若它是下载则继续在后台跑；若是页面则其字节被 gen 守卫丢弃、settle 时忽略）。导航记录永不在导航时取消——否则"导航触发下载后去 about:downloads 看进度"的核心场景会被杀掉。全部 HTTP(S) GET 导航与 `<a download>` 都走泵（https 除外：泵只讲明文 HTTP，https 走同步 `fetch_url` 回退）；POST/https/file:// 保持同步。

**settle `browser_dl_settle()`。** `browser_tick` 内在 `jsdom_pump()` 之后调用，全程持 `js_lock`；循环 take_done：重定向（3xx＋location，hops<7）经 `resolve_url` 重提交（同条 DL 记录更新 url/tag/hops）；重试（done=-1 且 attempts<3 时重提交）；导航下载完成→填 DL 记录＋dl_save，tag==dl_nav_tag 时调既有 `show_download_page`（o187 兼容：它印 `[BROWSE] loaded bytes=`）；导航页面完成→layout()＋状态＋印 `[BROWSE] loaded bytes=`（脚本经 layout 尾的 scripts_pending 触发）；显式下载完成→只更新 DL 表、不渲染页面。另每拍刷新在途记录的进度/激活态（新激活时 filename 落定即 dl_save 一次）。

**browser_tick 改动。** 早退守卫加 `!net_dl_pending()`（否则下载在途时 tick 不跑、泵永不推进）；泵挂在 `net_media_pump()` 之后；settle 在 `jsdom_pump()` 之后。`browser_ensure` 加 `dl_load()`（在 `bkm_load()` 之后）。START_HTML 加一条 about:downloads 链接（不加工具栏按钮，避免挤地址栏、动门禁点击坐标）。

**`about:downloads` 合成页。** 列表＋进度（渲染时经 `net_dl_query` 实时读）＋取消按钮（`about:downloads-cancel-<下标>` → `dl_cancel_action` → `net_dl_cancel_tag`；泵 Part C 的 `dl_cancel_finish` 删半成品＋印 `[DOWNLOAD] cancelled`）＋"打开所在位置"（`file:///DOWNLOADS/` 目录列表页）。**file:// 目录列表是本步新增功能**：`browser_load_inner` 的 file:// 分支先 `fs_path_info` 判目录，再用 `fs_list`（`fat32_dirent_t`，attr&0x10 判目录）合成 HTML 列表，文件链到 `file://<路径>`、目录链到 `file://<路径>/`，并补与 HTTP 路径一致的 `[BROWSE] loaded bytes=` 行（B7）。未选"链到 Files 应用"：Files 窗口跟 vfs cwd 走、无 set-path API，改 cwd 会副作用到用户终端；浏览器内文件视图同样真实可用。

**`<a download>` 点击。** o187 的 `browser_download(url, suggested)` 保留（同步回退路径）；http 时先走新 `browser_dl_submit_file`（异步提交＋跳 about:downloads 展示进度），泵/表满（tag<0）时回退同步。命名冲突修补：B1 新 helper 曾与 o187 的同名 `browser_download` 重名，已改名为 `browser_dl_submit_file`。

**编译修补记录。** ①B2 补丁用了非 raw Python 字符串，`\"` 被吃掉致 file:// 块两处 C 语法错误（B5 用 raw 字符串修复）；②browser.c 无 kmemset/kmemcpy（net.c 的是 file-local static），改加 `dl_bzero`/`dl_bcopy` 三参 file-local 助手；③settle 局部变量 `status` 遮蔽全局 `status[96]`（改 `http_st`）；④`vfs_list` 未包含 vfs.h，改用 fs.h 已有的 `fs_list`；⑤dl_load 漏了逐条 `[DL] rec` 行（B6 补）；⑥B7 给 file:// 目录分支补 loaded-bytes 行。

## 2. 主验收 RESULT

新 harness `tools/qemu_o200_test.py`（复用 o187 站 `:18701`，31 项→重组后 33 项）：下两个文件（小文件＋约 3 MiB 大文件）→下载进行中页面仍可交互（导航/点击有响应）→about:downloads 列表显示进度→取消一个，半成品被删→重启后记录表仍在（已完成条目在、进行中条目按失败或取消记）→DL.DB 损坏回退空态；halt 八模式扫描。

| 轮次 | 构建 | 结果 | 备注 |
|---|---|---|---|
| run1 | B7 `8221e390…` | 被换代杀掉（31.8 分钟） | 日志重定向进 BASE 被 rmtree 删（教训：日志放 BASE 外）；D1/D2 双路推进实证 |
| run2 | B7 | 15/31 | #16 调度器 fault（SVC sleeper，`sched_common+0x1746`），run 作废 |
| run3 | B7 | 被换代杀掉（3.7 分钟） | 仅到浏览器打开 |
| run4 | B8 | 21/31 | 楔死 #17 首现；B8 修 `resolve_url` file://；harness 三 bug 已修 |
| run5 | B8b | 被换代杀掉（72.8 分钟） | 楔死再现（更早）；harness 扫掠楔死早退＋B9 仪表 |
| run6 | B9 | 无 RESULT | harness H2 双删崩溃＋#16 fault 复现（逐字节同签名）；B10 修 `browser_navigate` file:// |
| run7 | B10 | 24/31 | 楔死第三次；B9 定位成功（12 行 spin 全是 where=0xD2）；boot2/boot3 全绿 |
| run8 | B11 `cbc53faa…` | **31/31 PASS** | bounce 修复后首轮全绿；零 spin 行 |
| run9 | B12 `ae5b2989…` | 18/31 | 楔死复现一次（见 §4 B15 节：B11 被 `dlp_enter_drain` 的 kmemset 静默抹掉） |
| run10 | B12＋仪表 | **31/31 PASS** | 楔死未复现 |
| run11 | B13 `99672cc0…` | 23/31 | B13 打印改动致 harness 按名计数失效（产品全对，见 §4） |
| run12 | B13＋B14 | 24/31 | tag 等待已通；取消扫掠跑输下载（D2 先跑完） |
| run13 | 同上 | 24/31 | 同上；D2 在扫掠点到 Cancel 链接前 30 行串口处跑完 |
| run14 | 同上 | 32/33 | 取消命中（像素 y=244 idx=1）；仅 D2 started tag 等待失败（B15 根因） |
| **run15** | **B15 `ba26a284…`** | **33/33 PASS** | **终版主验收全绿**：取消 y=244 idx=1；D1/D3 sha 正确；D1 等待 239s→39s；零 spin 行；三 boot halt 全 0 |

run15 明细（`~/workspace/.scratch-o61/o200/run15-RESULT.txt`，串口存档 `results/o200-run15-boot{1,2,3}-serial.log`）：D1 big.bin 完成 3,145,728 B sha `afc1870a…`（与宿主一致）；D2 第二路 big.bin（存为 big-1.bin）被像素取消，半成品已删；D3 plain.bin 完成 1024 B sha `d2af14…`；进度行 big.bin=10、big-1.bin=5；boot2 记录 done/cancelled/done（期望集）；boot2 load ok n=3；boot3 损坏回退 show n=0；三 boot halt 签名全 0；`[NETRX]` spin 行 0。

## 3. 门禁六套＋o187 复核（终版 B15 构建 `ba26a284…`）

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS（单跑复核，见 §5） |
| o181 | 11/11 PASS |
| o182 | 17/17 PASS |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |
| **o187 下载套件复核** | **14/14 PASS**（dl-basic，`~/workspace/.scratch-o61/o200/o187-recheck.log`；串口存档 `results/o200-o187-recheck-serial.log`） |

门禁状态目录 `~/workspace/.scratch-o61/o200-gates2-state/`（六套 `.pass` 全在 `done/`）。o187 的两次内容点击已 +24px（PLAIN_CLICK (140,191)→(140,215)、CUSTOM_CLICK (140,222)→(140,246)，仅改 harness）。

## 4. 本步修掉的真产品 bug

- **o200-F1（B8b）**：`cabnd.h` 签名槽偏移自 o200 起陈旧 0x400（写的是 0x5b2490/0x5b2510）。地面真值：marker 字节搜索 CABND 0x5b2890 / FONT 0x5b2910；fresh map RVA 换算一致。`install.c` 经 `g_selfimg + SIG_OFF` 读签名，而 `g_selfimg` 是 EFI 文件平读入内存的字节镜像，故 SIG_OFF 是**文件偏移**，marker/节头值为准。build.py 只断言 marker 存在、从不与 cabnd.h 比对（o190-F1 同类），陈旧值静默通过构建；install 验签必失败。o200 从未跑 install 故未暴露。**教训：凡动布局必重推导，与是否跑 install 无关。**
- **B8**：`resolve_url` 不认 `file://` 为绝对 scheme，`about:downloads` 的"打开所在位置"链接被拼成 `about:downloads/file:///DOWNLOADS/`。关闭 o197 已知边界中 file:// 一项。
- **B10**：`browser_navigate()` 对非 http/https/about 的点击 URL 一律前置 `http://`，文件夹链接变成 `http://file:///DOWNLOADS/`（run6 串口 3333 行），取回 host "file"、多出第 4 条记录、污染历史。B8 只修了 `resolve_url`，点击入口在 `browser_navigate`。
- **楔死 #17（B11＋B13＋B15 三段修复，见下）。**
- **o200-F2（B12）**：QuickJS 栈顶是每线程的。o200 的异步泵把页面加载 layout（及 `JS_NewRuntime`）移到 beat 线程，运行时 `stack_top` 记录的是 BEAT 栈；原生点击在 SHELL 线程求值 onclick 时 sp 低于 `stack_top - 96 KiB`，首次 `JS_Eval` 即抛 `SyntaxError: stack overflow`（o157 D2，三次确定性复现；D1/X1 通过因其 JS 跑在 beat 线程；o199 通过因加载是 shell 线程同步的）。B12diag 仪表定位（`[DIAG] onclick EVAL failed / exc name=SyntaxError msg=stack overflow`，已回退）。修复 B12：每次最外层 `js_lock()` 获取（depth 0→1，新取或窃取）时调 `JS_UpdateStackTop(js_rt)`——所有 JS 入口的 choke 点，浅 C 栈处重记，无他线程在执行 JS 故安全；重入获取保持最外层栈顶。验证：o157 单跑 4/4 PASS、串口零异常。
- **B11→B15 的教训（本步最重要的一课）**：B11 的 bounce 缓冲曾被 `dlp_enter_drain()` 的 `kmemset(&r->d, 0, …)` 静默抹掉——该函数在记录进入 DRAIN 时清零整个 `http_drain_t`，而 `net_dl_submit` 早已在该结构上装好了 bounce 字段（`dl_bounce`/`dl_btag`/`dl_bbuf`/`dl_bcap`/`dl_boff`）。后果：①run9 以与 B11 前完全相同的 where=0xD2 签名楔死（泵下载实际仍在锁内直接写盘）；②run14 的 D2 started 行印出 tag=0（`dl_btag` 被清零）。B15 修复：在 kmemset 前后保存/恢复六个 bounce 字段（保存/恢复而非重初始化，使假想的二次进入也能保留在途 bounce 字节）。run15 验证：零 spin 行、D1 等待 239s→39s、started tag 正确（D1=0、D2=1）。

### 楔死 #17 全案

**现象**：run4/run5/run7 三次（另 run9 一次，系 B11 被抹掉所致）：双路 3 MiB 下载在途＋第三路提交时泵零进展、无 finish/fail；beat（tid 2）持 `net_rx_lock` 不放，shell（tid 1）＋SVC（tid 4）在其上自旋；tick 全冻（run7 0x6F04≈284s、run9 0x3F54）；`[NETRX]` spin 诊断 20 行打满。

**死锁链（已定案）**：beat 在 Part B 持 `net_rx_lock`（自旋锁）调 `http_drain` → `dl_sink_cb` → `fs_write_range` → `fs_lock()`；`fs_lock` 是递归睡眠互斥，等待循环为 `thread_sleep_ticks(1)` **tick 轮询睡眠**（fs.c:19-35）；shell 释 `fs_lock` 后转旋 `net_rx_lock`（其自旋跑在 IF=0 的 LX syscall 上下文）→ HPET（只路由 BSP）饿死 → tick 冻结 → beat 的 tick 睡眠永不醒 → beat 永持 `net_rx_lock` 长睡 → shell 永旋。静态上 Part B 各调用都有界（net_poll guard 96、rtl_tx 20 万转、drain 循环≤8、rtl_rx_poll guard 96），故卡点只能是 `fs_lock` 睡眠。o187 时代的注释（"no fs_lock holder ever takes net_rx_lock"）是错误的心理模型——它只考虑了锁顺序、漏了 tick 饿死这一环；B11 已订正该注释。

**修复三段**：
- **B11 bounce 缓冲**（`patch_B11.py`＋`patch_B11b.py`：DLP_MAX 定义上移）：`http_drain_t` 加 `dl_bbuf/dl_blen/dl_bcap/dl_boff/dl_bounce/dl_btag`；`dl_sink_cb` 的 bounce 分支只进内存（初 64 KiB、翻倍增长、上限 256 KiB，超限返 false→记录失败→settle 重试至多 3 次）；bounce 缓冲由静态分槽数组 `dlp_bb[DLP_MAX]`/`dlp_bb_cap` 持有（NOT 在 `dlp_rec_t` 里——后者在 submit/take 时被 kmemset，会丢指针泄漏），`http_drain_t` 只带工作副本，增长时经 `dl_btag` 写回静态数组；submit 时置 `dl_bounce`、懒分配按槽复用；Part C 新增 flush 循环（锁外建文件＋`fs_write_range`，在 finish 循环之前；取消不刷；失败不推进不清空）。kmalloc/kfree 用自旋锁 `heap_lock`（无睡眠），故 Part B 内增长安全。同步路 `dl_bounce=false` 显式（栈结构），anet 记录 kmemset（false）。B11 只动泵路径；o187 同步路、NAV 记录、WS/异步/媒体泵均不受影响。
- **B13 推迟路径解析**（`patch_B13.py`）：`dl_pick_path()` 在 `dl_activate()` 内查盘（`fs_path_info` → `fs_lock`），而 `dl_activate` 在 `http_drain` 内持 `net_rx_lock` 执行——B11 漏掉的第二条同族路径。修复：`dl_activate` 按现成的 `dl_bounce` 标志分支——同步路（o187）照旧立即解析；泵路只记 sanitized 名（`dl_fname`），路径在 Part C 解析（flush 循环首次创建前；`dl_finish` 的 0 字节兜底），两处均无锁。`dl_out->path` 在解析时填（settle 读之前）。`[DL] progress` 与 `[DOWNLOAD] started` 改印 `dl_fname`（激活时已定）。边缘变化：泵路"无空闲名"（100 次碰撞）时不再退回页面加载、改为下载失败（settle 重试 3 次后报失败；实践中不可达）。
- **B15 保存/恢复**（`patch_B15.py`，见上）：`dlp_enter_drain` 的 kmemset 前后保存/恢复六个 bounce 字段。
- **B14 诊断 tag**（`patch_B14.py`）：`[DL] progress` 与 `[DOWNLOAD] started` 行前缀泵 tag（`dl_btag`；同步路 -1/ffffffff）。起因：B13 后两路同名下载都印 `dl_fname`，harness 按名计数认不出 D2，run11 连锁 8 项失败而产品全对。finished/failed/cancelled 行不动（它们印 `dl_basename(dl_path)`，Part C 解析后已区分）。o187 安全：其检查是子串 `"[DOWNLOAD] started"` 与 finished 行前缀正则——不受影响。

**B9 定位仪表**（`net_dbg_where`，已常驻）：0xA1 异步泵/0xA2 WS 泵/0xB0 下载泵 Part B 入口/0xB1 cancel sweep/0xD1 drain net_poll/0xD2 drain http_drain/0xD3 drain tcp_send ACK/0xD4 drain 终态/0xE1 Part C；`[NETRX]` spin 诊断行附带 `where=`。B13diag 的 beat 心跳（各 browser_tick 阶段码＋http_drain 子码）为临时仪表，已回退（`patch_B13diag_revert.py`，grep 验证无残留）。

## 5. 门禁链轮次账

- **链 1（B10 构建）**：被 VM 换代 SIGTERM 杀掉（~11.2 分钟）。o153 2/3（T2 POST 未复现，偶发）、o157 3/4（D2，即 F2）、o181 跑到一半被杀。恢复 #5 后重发。
- **链 2（B11 构建）**：o153 3/3、o157 3/4（F2）、o181 10/11（B1 beacon 时序，见下）、o182 17/17、o163 9/9、o164 12/12。
- **链 2b（B15 构建，恢复 #7 后续跑）**：o153 3/3、o157 1/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12。
  - o157 链 2 的 1/4：D1 beacon 实际已到服务端（`BEACON test=dom result=pass` 在 requests.log，串口 556 行已取回），harness 固定 3 秒睡眠＋单次读日志读早了；D2/X1 的 beacon 导航根本没来得及完成。根因与 o182 相同：nav() 的 `wait_for("[BROWSE] loaded bytes=")` 会误 match 上一个测试的 beacon 页 loaded 行（beacon 检查读日志、不等 beacon 页加载完，下一个 nav 的 `m` 在那行落盘前已取）→陈旧 load→检查读早。
  - o182 链 2 的 12/17：beacon 全对、服务端日志证明每个 GET 都到了；5 项失败全是 nav() 的 `fetched=` 单次读日志读早（同上竞态）。
  - harness8 修复（测试侧）：nav() 先等 URL 专属的 `"[BROWSE] open <url>"` 行；o157 beacon 检查改 30 秒轮询（`wait_beacon`）；o182 fetched 检查改 15 秒轮询；o157 补一次浏览器打开重试；o181 B1 检查改 30 秒轮询（见下）。链 2b 后 o182 17/17。
  - o157 链 2b 的 1/4：**内核 halt，非测试问题**。串口仅 312 行，浏览器打开（about:start）后即停机：`[SMP-DIAG] park-offstack`＋`[SFRAME] home-corrupt tid=5 faddr=0x47DCE60 rip=0x333FE292`＋SWHIST park-offstack 振荡——o174 同族（halt 候选第 17 例），与 B10/B11 时代的实例同签名；B12–B15 均不碰 sched.c，无致率上升的机制。按 o174 口径立档、不阻塞收官。串口存档 `results/o200-gates-o157-halt-serial.log`。单跑复核：**4/4 PASS**（`~/workspace/.scratch-o61/o200/o157-rerun2.log`；`.pass` 据此补记）。
  - o181 链 2 的 10/11（B1）：harness 固定 2 秒睡眠的时序竞态——330 字节是 /ls.html 自身，beacon 导航提交后仍在途、boot1 被 stop 时还没完成（服务端从未收到请求、缓存零命中）。o200 异步泵使导航延迟变长，2 秒不再够用。harness 修复：`beacons("ls")` 轮询至多 30 秒（两处分支同改）。链 2b 后 11/11。

## 6. 轮次账（主验收 run1–run15）

run1 被换代杀（D1/D2 双路推进实证）→ run2 15/31（#16 fault）→ run3 被换代杀 → run4 21/31（#17 首现）→ run5 被换代杀（#17 再现）→ run6 无 RESULT（harness H2 双删＋#16 复现；B10）→ run7 24/31（#17 第三次，B9 定位 where=0xD2；boot2/boot3 全绿）→ **run8 31/31（B11）** → run9 18/31（#17 复现，B11 被抹掉所致）→ run10 31/31（B12＋仪表）→ run11 23/31（B13 打印改动致 harness 按名计数失效；产品全对）→ run12 24/31（取消扫掠跑输下载）→ run13 24/31（同上；D2 在扫掠点到 Cancel 链接前 30 行串口处跑完）→ run14 32/33（取消命中；仅 D2 started tag 等待失败，B15 根因）→ **run15 33/33（终版 B15）**。另 run11（第一次）被换代杀（仅到 D1 提交）。今晚 VM 换代共 7 次（约 17:50、18:03、19:50、22:1x、00:41、03:1x、05:2x），恢复 #1–#7 均走 `recover_o183.sh`＋独立核验（工具＋pkg-config 基准＋探针＋wlkeymap 64755＋EFI 哈希）。

**harness 演进（测试侧，均已验证）**：日志重定向不得放进脚本会 rmtree 的 BASE 目录（run1 教训）；HALT_RES 不得含裸 `\[FAULT\]`（改计 "kernel fault - halted" 单行）；debugfs write 覆盖已存在文件须先 rm；part_file() 抽的是副本、改完须 dd seek=2048 写回（H2）；pf 与 pf2 是同一路径只删一次（H2b）；Cancel 像素点击 y 有约 -24px 系统性漂移（直达 URL 兜底）；扫掠段楔死早退（120s 无进度）；扫掠提速 2s→0.75s、finished 也算进度、fallback 不再被误报阻塞、导航返回限时 20s；**harness7 重组**：取消段移到 D2 首次进度之后（D3 之前），D2 剩余 ~4 分钟（约 3.5 倍余量），碰撞覆盖与像素 UI 测试保留；进度检查仍在 D3 之后（读串口历史）。

## 7. halt 扫描（全步）

| 例 | 出处 | 签名 | 定性 |
|---|---|---|---|
| #16 | run2、run6（复现，逐字节同） | SVC sleeper tid=4 fault，faddr=0x40110E0，RIP `sched_common+0x1746` | 调度器层，待内核 hunt，不在 o200 范围；收官不阻塞 |
| #17 | run4/run5/run7（楔死）＋run9（B11 被抹掉） | tick 冻结＋beat 持 `net_rx_lock` 卡在 `http_drain`（B9 where=0xD2） | 已定案并修复（B11＋B13＋B15）；run15 零 spin 行验证 |
| #17 候选 | 门禁 o157 链 2b | park-offstack＋SFRAME home-corrupt tid=5 faddr=0x47DCE60 | o174 同族，未定案、不阻塞；串口存档 `results/o200-gates-o157-halt-serial.log` |

run15（终版）与 o187 复核：halt 八模式全 0（park-offstack、bad-faddr、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、SFRAME、`[FAULT]`）。`[FAULT] vec=0x0E` 加载器风暴（既有现象）与 0x0D 族区分；本步各轮 `[FAULT]` 计数均为 0（串口起录较晚的轮次除外，不作定论）。

## 8. 已知边界 / 遗留

- 同步取回入口 `net_http_req_cb` 见 `net_busy` 即回 -1（POST 路径无重试，撞上泵的拍内持锁会瞬时失败，概率低、用户重试即可；与既有 anet-vs-sync 竞争同类）。
- 槽位争用：WS 最多 4＋media 2＋anet 1＋下载 4 超过 7 槽时下载排队等槽。
- about:downloads 进度是"每次渲染时的快照"，不自动刷新（须重进页面）。
- 历史/书签 64 条满栈未验收；`[NETRX]` 自旋诊断在泵提交瞬间会打约 20 行短暂争用 burst（run1 实证，非洪泛）。
- 取消链接的 y 位置逐轮漂移（run8 命中 y=304、run12/13 约 y=258）：布局随渲染时进度文本变化；扫掠须全范围扫描，harness7 的重组（提前取消）是现行解法。
- 泵路"无空闲名"（100 次同名碰撞）时不再退回页面加载、改为下载失败（B13 边缘变化，实践中不可达）。
- `dl_cancel_action` 对已完成记录静默返回（无 `[DL] cancel idx=` 行）——harness 侧已据此处理（取消只对进行中记录）；产品语义上"取消已完成项无操作"是合理的。
- WS 泵两处 consume 消费不发 ACK（net.c:4347/4394，o193 已记账，未修）——与本步无关。
- **o187 两起静默冻结**（run3 下载中途、run5 畸形 URL 后）：现可由 #17 同族机制解释（B11/B13/B15 之前）；o189 已证伪其中"畸形 URL"假说。本步验收中未再出现。
- **#16 调度器 fault 待内核 hunt**（run2/run6 复现，`sched_common+0x1746`，faddr=0x40110E0）。**o174 同族 halt 未定案**（仪表常驻攒样本）。

## 9. 资产

- 检查点 `~/workspace/.scratch-o61/o200/checkpoint.md`（run1–run15 全账）
- 补丁脚本 `~/workspace/.scratch-o61/o200/patch_*.py`：B8、patch_B8b（F1）、patch_B9、patch_B10、patch_B11、patch_B11b、patch_B12、patch_B12diag（已回退）、patch_B12diag_revert.py、patch_B13、patch_B13diag（已回退）、patch_B13diag_revert.py、patch_B14、patch_B15；harness：patch_harness.py、patch_harness2.py、patch_harness3.py、patch_harness4.py、patch_harness5.py、patch_harness6.py、patch_harness7.py、patch_harness8_o157.py、patch_harness8_o182.py、patch_o181_harness_B1wait.py、patch_o187_clicks.py
- 恢复日志 `recover.log`/`recover2.log`/`recover3.log`/`recover4.log`/`recover5.log`/`recover6.log`/`recover7.log`
- run 日志 `run2-harness.log`、`run3-harness.log`、`run4-harness.log`、`run5-harness.log`、`run6-harness.log`、`run7-harness.log`、`run8-harness.log`、`run9-harness.log`、`run10-harness.log`、`run11-harness.log`、`run11-harness-killed.log`、`run12-harness.log`、`run13-harness.log`、`run14-harness.log`、`run15-harness.log`、`o157-rerun.log`、`o157-diag.log`、`o157-b12.log`、`o157-rerun2.log`、`o187-recheck.log`、`gates-chain.log`、`gates-chain2.log`、`gates2-chain.log`、`gates2-chain2.log`、`gates2-chain3.log`（均在 `~/workspace/.scratch-o61/o200/` 内）
- 串口存档 `~/workspace/longos-419/results/o200-*-serial.log`（run1–run15 各 boot、o187 复核、门禁 o157 halt）
- 测试站复用 `~/workspace/.scratch-o61/o187-site/server.py`（:18701）
- 门禁状态目录 `~/workspace/.scratch-o61/o200-gates2-state/`（六套 `.pass` 全在 `done/`）

## 10. 下一步

o201 页内查找（外壳段第五步），然后 o202 缩放 → o203 外壳段收官回归。
