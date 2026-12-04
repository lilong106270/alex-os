# o187 文件下载 — 报告

**终版构建**：`6d416ce98934ea5076284291304de06c3799510ffcb245d64efb111f8e1b09a8`（5,849,600 B）
**基线**：o186 终版 `09d6b3ec0e3ae3b30abf05b0e8a25407ec639148ded46c4d2d55570fa206ea14`（5,836,288 B）
**主验收**：`RESULT: 14/14 PASS`（run6，干净终版构建）
**门禁六套**：见 §4（进行中，链跑完后填）

## §0 结论

文件下载落地：`Content-Disposition: attachment`（`filename=` 与 `filename*=`）触发下载；无该头时按 URL 末段作文件名回退；`<a download>`（无值与带建议名两种）强制下载。下载落盘独立目录 `/DOWNLOADS/`（运行时按需创建，不进 install 播种），流式边收边写（不拼内存），上限 64 MiB，同名改名（`-1` 起），文件名清洗禁路径穿越。串口给 `started`/`finished`/`failed` 三态（含字节数与 sha256）。

主验收 14/14 全过（run6）：小文件逐字对、大文件 3 MiB 流式逐字对（317.1 s，9.7 KiB/s）、CD filename 生效、URL 回退生效、`<a download>` 两形态生效、穿越文件名清洗、空文件 0 B、同名改名、404 回错不崩；盘上 debugfs 读回 8 个文件逐字对、无 `/EVIL.TXT` 逃逸；[STK] 0x4e70（< 0x18000）；全轮零 halt 签名。

两起未复现的静默冻结（run3、run5）如实立档于 §8，不阻塞收官：run3 楔在 B 下载中途，run5 楔在畸形 URL 取回后；三轮带标记诊断复现均未再现，静态排除已做，机制未定案。

## §1 范围与定案

按 o180 §5.3 与任务书：

- 触发：`Content-Disposition: attachment`（先 `filename*=` 仅 utf-8 字符集 %XX 解码，再 `filename=` 引号含 `\` 转义或裸 token）；无该头时按 URL 末段回退；`<a download>` 强制下载（无值→URL 回退，带值→建议名）。
- 落盘：独立目录 `/DOWNLOADS/`，运行时 `fs_mkdir` 按需创建，不进 install 播种（与 `/WEBDATA/`、`/IDB/` 同口径）。
- 文件名清洗：只留 `[A-Za-z0-9._-]`，其余→`_`，去首部 `.`，空→失败；超长截 96 字符。
- 同名口径：**改名**（`-1`、`-2`…插扩展名前，至 `-99` 止，失败则不激活、走普通 sink），不覆盖。
- 大文件：流式落盘，边收边写，不一次性拼进内存；上限 **64 MiB**；验收用 3 MiB 文件实测。
- 状态：串口/状态行给 started/finished/failed 三态（含字节数）；失败不崩、删残片，与 o181/o182/o185 存储路径互不干扰。
- 不做：下载管理 UI（多任务列表/暂停续传归浏览器外壳段）、wss（o188）、o189 小项、HTTPS 下载（fetch_once 的 https 分支走 `net_https_get` 的 512 KiB 静态缓冲，无 drain 钩子，见 §9）。
- 规避（不扩修，只记账）：HTTP 请求行路径上限 376 字节（o186 §7）：下载 URL 与文件名回显都可能撞上限；本步验收 URL 全短，beacon 只报名字＋尺寸，完整 sha 走服务端日志＋debugfs 读回核对。

## §2 实现

### P1–P1c — net.h/net.c（下载引擎）

- `net.h`：`dl_result_t{active,failed,forced,filename[128],path[176],bytes,total,has_total,status,sha[65]}`；`long net_http_get_dl(url, sink, ctx, dl, force_name)`。`force_name!=NULL` → 强制下载；`force_name=""` → URL 文件名回退；`force_name==NULL` → 仅 attachment 头触发。
- `net_http_req_cb` 加 `(dl_result_t *dl, const char *force_name)` 形参；6 个既有 wrapper 传 `NULL/NULL`（行为零变）。
- `http_drain_t` 加 `dl_out/dl_force_name/dl_active/dl_forced/dl_fname[128]/dl_path[176]/dl_off/dl_hash/dl_open/dl_failed`（同步路逐字段初始化，异步路靠 `kmemset` 全零）。
- `http_scan_cd_to`：行首匹配 `content-disposition:`（大小写不敏感），值以 `attachment` 开头；先 `filename*=` 再 `filename=`。`dl_sanitize`：只留 `[A-Za-z0-9._-]`，其余→`_`，去首部 `.`，空→失败；URL 回退取 `req_path` 末段去 `?/#` 再 sanitize，空→`"download"`。
- 激活（http_drain 头解析后，`rec_status==200` 时）：定名（force 名 / CD 文件名 / URL 回退）、`fs_mkdir("/DOWNLOADS")`、同名改名（`dl_pick_path` 从 n=0 原名起，n=1 → `-1`）、打 `[DOWNLOAD] started name=.. total=..`。
- 体路由：`dl_active` 时 chunked 与非 chunked 一律走 `dl_sink_cb`（ctx=d）：懒建文件（首块 `fs_create_file("",0)`）、`sha256_update`、`fs_write_range(path, dl_off)` 追加；超 DL_MAX 64 MiB 或写失败 → `dl_failed=1` 返回 false（→`d->bad`，传输失败）。`cap_buf` 捕获在 `dl_active` 时跳过。
- 收尾（req_cb 循环后、锁外）：`dl_active && !dl_open && !dl_failed` → 建空文件（0 字节下载）；失败（`result<0/dl_failed/d.bad`）→ `fs_unlink` 残片、`[DOWNLOAD] failed`；成功 → `sha256_final`→hex、`[DOWNLOAD] finished name=.. bytes=.. sha256=..`。304 分支与 `cache_store` 在 `dl_active` 时跳过。
- P1c：`net_http_req_cb` 内原有局部 `u64 dl`（发包 ACK 截止）与新参数 `dl_result_t *dl` 撞名 → 局部改名 `ack_dl`（2 处）。
- 锁纪律：`http_drain` 在 `net_rx_lock` 内调 sink；下载 sink 沿用 store.c `inst_sink`（O14/O15）同款写法（sink 内直接 `fs_write_range` 流式写盘＋sha256 增量哈希，16 MiB 上限已随产品跑），不引入新锁顺序——无任何 `fs_lock` 持有者会取 `net_rx_lock`；异步泵的 `mp_fill` 按 o186 口径只在锁外调。o181 落盘刻意避开 drain 是另一条路（变更后写回），不是对 store 写法的否定。

### P4 — 进度感知总帽（run1b 根因修复）

run1b 的 B（3 MiB）三次尝试均精确停在 1,326,894 字节：drain 循环 120 s 平顶总帽（为页面加载而设）误杀健康慢速下载（~11 KiB/s 客机时，3 MiB 需 ~285 s）。修复：下载进行中且有新数据到达时，`overall` 每次后推 120 s（6 s 停滞规则仍为存活探测，DL_MAX 64 MiB 仍限总字节）。

### P4c — 印最终落盘名

`[DOWNLOAD]` started/finished/failed 三行＋`dl_out->filename` 一律印最终落盘名 `basename(dl_path)`（`-1` 后缀可见）。

### P2 — browser.c 接线

- `link_t` 加 `short dl; char dlname[96];`（3 处创建点初始化）；`<a>` 解析处 `has_attr(download)` 记 dl（`has_attr` 需处理无值属性；`get_attr` 要求 `name=` 形，裸 `download` 匹配不到），`get_attr` 取建议名；点击分发两处（行内段＋行回退）在 `browser_navigate` 前判 dl → `browser_download(url, dlname)`。
- `fetch_once`/`fetch_url` 加 `(dl_result_t *dl, const char *force_name)` 形参，http 分支走 `net_http_get_dl`（`dl==NULL` 时走旧 `net_http_get_cb`；HTTPS 分支 dl 保持惰性）。`browser_load_inner` 在 fetch 成功后判 `dl.active` → `show_download_page`（小 HTML：名/字节/路径＋状态行；失败则错误页）。`browser_download(url, suggested)`：不推 history、不动 hist，`fetch_url(force=suggested)` → 同款完成/失败页。POST 路径不接下载（记账）。
- 前置声明 `static void show_download_page(dl_result_t *dl, int st);`（定义在 7092 行晚于使用处 6243 行）。

### 构建哈希链

- P1+P1b+P1c+P2 → `ddb71cec5effbb4b286464074643db324267e954b9f5cf1f9fa01d6149f488fa`（5,849,600 B）
- P4/P4c/P4d/P4e 后 → `459ccbee2550064d0c569d14b9a403b49295a273f25d6ec7297d3f160a62ab31`（5,849,600 B）
- P5-diag（临时诊断，见 §8）→ `1c6e89cf…` / `cd556e27b5d3255aae3c7ee2dc011df8fe56fe83b20b500594c78bcb1be32061`
- P5-revert 后终版 → **`6d416ce98934ea5076284291304de06c3799510ffcb245d64efb111f8e1b09a8`（5,849,600 B）**
- 构建非确定性实证：同树连建两次仅差 2 字节（偏移 129 与 2865937，PE 时间戳），故终版哈希与 459ccbee 不同属正常；尺寸同为 5,849,600 B。P5-revert 经 4 段 assert 逐段逆向（先去 diag2 的 `tick=`，再去 diag1 的整块），`net.c` 内 DLDBG 计数 0。

## §3 主验收

新 harness `tools/qemu_o187_test.py`（dl-basic，14 项检查）＋测试站 `~/workspace/.scratch-o61/o187-site/server.py`（:18701，`ThreadingHTTPServer`，确定性固件：HELLO 527 B、BIG 3 MiB、PLAIN 1024 B、NAME 276 B、EVIL 23 B、EMPTY 0 B；端点 /index.html、/dl/hello.txt、/dl/big.bin、/dl/name、/plain.bin、/dl/traversal、/dl/empty、/dl/missing（404））。读回：QEMU 停后 debugfs 抽分区，ls /DOWNLOADS＋逐文件 sha256 对预期。

### run6（干净终版 6d416ce9…）：RESULT 14/14 PASS

| 轮 | 操作 | 结果 |
|---|---|---|
| open | 启动/解锁/开浏览器 | True |
| A | nav /dl/hello.txt（attachment，527 B） | finished hello.txt (527, fc2b8b67…) |
| A2 | nav /dl/name（filename="report-2026.txt"，276 B） | finished report-2026.txt (276, 33005720…) |
| B | nav /dl/big.bin（attachment，3 MiB 流式） | finished big.bin (3145728, afc1870a…)，317.1 s → 9.7 KiB/s |
| C | 点 `<a href="/plain.bin" download>`（无头） | li=4 tag=a via=box，finished plain.bin (1024, d2af1444…) |
| D | 点 `<a download="custom.bin">` | finished custom.bin (1024, d2af1444…) |
| E | nav /dl/traversal（filename="../../EVIL.TXT"） | finished _.._EVIL.TXT (23, acf26afe…) |
| F | nav /dl/empty（0 B） | finished empty.bin (0, e3b0c442…) |
| G | nav /dl/hello.txt 再下 | finished hello-1.txt (527, fc2b8b67…) |
| H | nav /dl/missing（404） | 无下载行、随后导航正常 |
| STK | [STK] hwm | 0x4e70（< 0x18000） |
| halt | halt 签名扫描 | 0 |
| debugfs | 盘上读回 8 文件 | 逐字对全过；根目录无 /EVIL.TXT |

### 轮次实录

- **run1（构建 ddb71cec…，中断）**：A 轮 nav 失败，串口 `[BROWSE] open …/dl/hello.txt` 后 fetch retry 0/1/2，[DOWNLOAD] 零行。根因是**测试站宿主 bug**：server.py 用了不存在的 `socketserver.ThreadingHTTPServer`（正确类是 `http.server.ThreadingHTTPServer`）→ 服务端启动即 AttributeError 崩溃，端口无监听；harness 的 Popen 不感知子进程死、stderr 又是 DEVNULL。处置：patch_p3fix.py 修 server.py＋harness 加就绪探针（urllib 轮询 /index.html 10 s）＋stderr 落 `BASE/server.err`。教训：测试站服务端一律先在宿主 curl 探活再发车；子进程 stderr 不得 DEVNULL。
- **run1b（构建 ddb71cec…，RESULT 5/14，校准轮）**：过 open/A/A2/E/F/H/STK 0x4e70/halt 0；debugfs 证实五文件字节＋sha 全对。5/14 被低估（真实产品状态约 9/14）：① B 3 MiB 三次均精确停在 1,326,894 字节——120 s 平顶总帽误杀（→P4）；② C/D 误点（x=300 在短链接文本之外、行回退不可靠）；③ harness `expect()` 在 nav/点击完成之后才取 m0，finished 行已在 m0 之前，白烧 120 s 预算后判 False（→P4d）；④ G 期望名错：finished 行印基础名、实际文件为 `-1` 后缀（→P4c，G 期望改为 hello-1.txt）。
- **run2（构建 459ccbee…，RESULT 10/14）**：过 open/A/A2/B（3 MiB 整包，316.8 s，9.7 KiB/s）/E/F/H/STK 0x4e70/halt 0。剩 4 项全是 harness 侧：C 点到 li=3 间隔行；D 点到 li=4＝plain（下了 plain.bin、custom.bin 未下）；G 期望名错；debugfs 因 custom.bin＋hello-2.txt 缺失而失败。行映射终定（后被 run4 六点拟合修正为 16px，见下）。
- **run3（构建 459ccbee…，中断）**：A/A2 过；B 3 MiB 楔死（见 §8）。串口存档 `results/o187-run3-stuck-serial.log`。
- **诊断轮1/4/5/6（诊断构建，dl-big-only 单测）**：B 3 MiB 均通过（ticks 35358/35328/35424/35352，高度确定性；速率恒定 128 B/tick ≈ 11 KiB/s 客机时；rxlen 恒 0——瓶颈在到达速率，不在客机排空）。诊断轮2 被平台服务重启连带杀死（外部中断，非产品失败；跑到 tick=14336/cur=868352 时被杀）。诊断构建 2（cd556e27…）的 DLDBG 加 tick 计数，用于判别 tick 是否冻结。
- **run4（干净终版 6d416ce9…，RESULT 11/14）**：过 open/A/A2/B（317.2 s，9.7 KiB/s）/E/F/G/H/STK 0x4e70/halt 0；debugfs 读回已下文件全对。败 3 项全为点击侧：C (140,201) → 窗口 y=131 → li=5 tag=p；D (140,246) → 窗口 y=176 → li=7 tag=p；debugfs（因前两项缺失）。产品侧无失败。六点拟合（窗口 y→li：90→2、105→3、112→3、127→4、131→5、176→7）定行距 **16px**（非 15）、内容起点 C∈(48,51]：plain li=4 窗口 y∈[114,130)（屏 [184,200)）、custom li=6 窗口 y∈[146,162)（屏 [216,232)）。P4e 的 (140,201)/(140,246) 恰在带外 1–2px。修正 P6：PLAIN_CLICK=(140,191)、CUSTOM_CLICK=(140,222)（带中心）。
- **run5（干净终版 6d416ce9…，中断）**：A 打字错键（PS/2 丢键，harness 侧）：`[BROWSE] open http://htp:/10.0.2.2:18701/dl/helo.txt`，服务端零请求；A2/B 均无 `[BROWSE] open` 行；串口 440 行、27,487 B，mtime 冻结于 06:45:32 UTC，QEMU 持续 35% CPU，12 分钟零输出后杀死（见 §8）。串口存档 `results/o187-run5-freeze-serial.log`。
- **run6（干净终版 6d416ce9…，RESULT 14/14 PASS）**：见上表。

## §4 回归门禁六套（终版构建）

链 `o187-gates-state`（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`，裸文件名顺序同 o186 链）。中途两次中断均按断点续跑纪律恢复：第一次链在 o163 启动时被平台中断杀死（QEMU 约 07:44 死，串口仅 25 行停在 `[NVMe INIT] PASS`，dmesg 无 OOM，原因未定案；4 个 .pass 在位）；续跑链的发车自检发现工具链不完整——第三次 VM 换代实锤（当日第三次），链自愈跑了 `recover.sh`，但运行库 libEGL 与 /tmp 探针未恢复，o163/o164 各 2 秒 rc=1 NO-RESULT-LINE 速败；重跑 o183 全套恢复（`o187/recover3.log`，RECOVERY-ALL-DONE）后第三发，o163/o164 均通过。

| 门禁 | RESULT | .pass |
|---|---|---|
| o153 | 3/3 PASS | ✓ |
| o157 | 4/4 PASS | ✓ |
| o181（persist-basic） | 11/11 PASS（halt 0，双启） | ✓ |
| o182 | 17/17 PASS | ✓ |
| o163 | 9/9 PASS | ✓ |
| o164 | 12/12 PASS | ✓ |

六套全绿，.pass 6 个。链日志：`o187-gates-state/chain.log`。

## §5 halt 扫描

- 主验收 run6：halt 签名 0（park-offstack/bad-faddr/[SFRAME]/cross-idle/cur-mismatch/halting 全无）。
- 诊断轮1/4/5/6：halt 0。run4：halt 0。run2：halt 0。
- run5 串口 106–108 行的 `[FAULT] vec=0000000E` 风暴（rip/cr2=0x443361B6AD、faddr=0x3FE66300）为**既有启动期现象**（o174 家族/o152 签名），启动继续、浏览器正常打开，不计入 halt；本轮真正异常是 A 之后的静默冻结（见 §8），与该风暴无关（风暴在启动期，冻结在 A 之后）。
- 同族 halt 第 12 例（o186 run1 park-offstack）之后，本步未新增 halt 签名。

## §6 [STK] 复核（96 KiB 上限 0x18000）

- run6：`[STK] hwm tid1=0x4e70`（与 o181–o186 各步一致：下载路径不新增 JS 求值，hwm 未动）。
- run1b/run2/run4/诊断轮：均为 0x4e70。
- 结论：下载不触 JS 求值窗口，96 KiB 上限无压力。

## §7 376 字节请求行上限（o186 §7 的延续，不扩修）

- o186 §7 立的差距仍在：`net_http_req_cb` 里请求行上限 376 字节（含 4 字节 "GET " 前缀），长 URL 静默截断。本步下载 URL 全短（最长 `/dl/traversal`），未撞上限；文件名回显（`[DOWNLOAD]` 行）走串口，不走请求行。
- 记账：长 URL 下载仍待 o189/网络现代化步扩修；本步只规避＋记账。

## §8 两起静默冻结（未复现偶发，如实立档，不阻塞收官）

### run3（2026-11-11 13:25，构建 459ccbee…）

- 现象：A/A2 过；B 3 MiB 楔死：630 s 墙钟零盘写（ext2 镜像 mtime 停在 13:10:12 UTC）、无 failed 行、无 stall 触发、无 FAULT/halt；QEMU 117% CPU（单次采样）、VGPU 刷新照常；C 轮 nav 失败、点击零 `[CLICK]` 行（浏览器线程被 B 的 fetch 泊住）。已 kill（QEMU 需 SIGKILL，SIGTERM 关机逾 8 s 未退）。
- 串口存档：`results/o187-run3-stuck-serial.log`（2205 行）。
- 已排除：满盘（274 MiB 空闲，superblock 实测 free_blocks=70210×4096）；服务端异常（仅有客机 RST 后的 ConnectionResetError，属后果非起因）；`net_rx_lock` 自旋（run3 串口 `[NETRX]` 计数 0——该锁 2^24 次 spin 即打印诊断，630 s 内必出 20 行，未出即未在该锁上自旋）；WAL 填满（WAL_MAX_SECTORS 仅 8，且 run3 从一开始就零盘写，不是写满 ~600 KB 后停）。
- 楔死签名：B 开始后 ~57 s（约 57 次时钟刷新，VGPU tot 每次 +0x9240＝时钟损伤区 360×26×4 B）串口彻底静默、盘写停、无 failed/finished/[NET] 行、无 FAULT。
- 与 run2 同构建同文件、B 曾 316.8 s 通过——楔死是偶发竞态，非 P4 回退。

### run5（2026-11-11 15:05，干净终版 6d416ce9…）

- 现象：A 打字错键（PS/2 丢键，harness 侧）：`[BROWSE] open http://htp:/10.0.2.2:18701/dl/helo.txt`（http→htp、hello→helo、少一个 `/`），服务端零请求；A2/B 均无 `[BROWSE] open` 行；串口 440 行、27,487 B，mtime 冻结于 06:45:32 UTC，QEMU 持续 35% CPU（单 vCPU 空转），12 分钟零输出后杀死（harness 15187＋QEMU 15312＋server 15191/15192，端口已清）。
- 串口存档：`results/o187-run5-freeze-serial.log`。
- 与 run3 的异同：run3 楔在 B 下载中途（~750 KB）；run5 楔在畸形 URL 取回后、无下载在途。共同点：均涉网络/取回路径、均 beat 停＋盘停＋无锁自旋、无 FAULT。

### 诊断与静态排除

- 临时诊断 P5-diag（已 revert）：drain 循环每 256 tick 印 `[DLDBG] top/drained`（tick/cur/off/rxlen）＋退出时印 `[DLDBG] exit`（fin/bad/ticks/delivered/off）。三轮带标记复现（diag4/5/6）均未再现楔死（ticks 35328/35424/35352，高度确定性）。
- 静态排除：`net_async_pump` 无条件取 `net_rx_lock`（beat 每拍都取），run3 串口零 `[NETRX]` ⇒ 无线程在 `net_rx_lock` 上自旋 ⇒ 楔点不在 `net_poll`/`http_drain` 内；NVMe 完成轮询上限 3,000,000 次（有界返回 false，非永楔）；`serial_putc_raw` 的 THR 轮询上限 100,000 次（有界）⇒ 串口路径不能全局楔死。
- 剩余最吻合假说：tick 中断饿死（全线程停放在 tick 睡眠、beat 停、盘停、无锁自旋、无 FAULT），但无机制证据。畸形 URL 致全局冻结亦为待验证假说（o189/后续 hunt 可定向复现：故意敲畸形 URL 看是否冻结）。
- 成绩汇总：3 MiB 下载 run2 过、run3 楔死、diag1 过、diag2 外部中断、diag4 过、diag5 过、diag6 过、run4 过、run6 过——楔死 1/8 完成轮次；畸形 URL 冻结 1/1（单样本，待复现）。

## §9 遗留与差距

- **HTTPS 下载不在本步**：`fetch_once` 的 https 分支走 `net_https_get` 的 512 KiB 静态缓冲，无 drain 钩子；HTTPS 下的 attachment/`download` 目前不触发下载（走普通页面路径）。留后续步接 drain 钩子。
- **下载上限 64 MiB**：>64 MiB 的文件触发 `dl_failed`→传输失败并删残片；未验收超大文件。
- **POST 路径不接下载**：POST 响应带 attachment 头时不触发下载（走普通 sink）。留 o189。
- **同名改名上限 `-99`**：同名文件到 `-99` 后不再激活下载、走普通 sink；未验收。
- **IndexedDB Blob/ArrayBuffer 值未做**（o185 遗留，o186 已记）：与下载无关，仍待办。
- **上传速率约 2.8 KB/s**（o186 遗留）：异步 mp 发送的 beat 节律；下载侧实测 9.7 KiB/s（同步 drain 循环，`net_poll`＋1 tick 睡眠，每轮可 drain 达 16 KiB，瓶颈在到达速率，rxlen 恒 0）。
- **多文件上传未验收、DataView 作 FormData 值未支持、fetch/XHR 原始 Blob 体 >2048 字节 reject**（o186 遗留，未动）。
- **HTTP 请求行路径上限 376 字节**（o186 §7，见 §7）。
- **o181 遗留**：满罐时 Cookie 头受 512B 缓冲截断、sessionStorage 未实现（未动）。
- **o183 遗留**：Expires 不解析、Vary 忽略、chunked 不存、单条 >256 KiB 不存、fetch_binary／HTTPS 不走缓存（未动）。
- **o184 遗留**：相对 URL 解析留 o189、Origin 不发、二进制消息以 JS 字符串交付（限 0x01–0x7F）（未动）。
- **o185 遗留**：Blob/ArrayBuffer 值、事务/索引/游标/多 store、全局 32 MiB 未单独实证（未动）。

## §10 环境：第二次 VM 换代恢复（2026-11-11 13:55）

- diag2 被平台服务重启连带杀死（外部中断）；diag3 发车即失败：`make_ext2_root` 报 `/lib/x86_64-linux-gnu/libEGL.so.1` 不存在。核查：clang/qemu/musl-gcc/libEGL 全丢、/tmp 探针 0 个、/tmp/gotest 丢失——第二次 VM 换代（当日第二次）。
- 按既定纪律重跑 o183 全套恢复脚本（`recover.sh`＋运行库＋dev 库 libzstd1 钉＋探针库），日志 `o187/recover2.log`，`RECOVERY-ALL-DONE`；源已还原 azure+cogent；核验：qemu/clang/ld.lld/musl-gcc/rustc/go 全在，pkg-config gtk 3.24.41/gdk-pixbuf 2.42.10/Qt6Widgets 6.4.2/xkbcommon 1.6.0，探针 60 个＋/tmp/gotest 在位。
- 诊断构建 cd556e27… 在换代中未动（~/workspace 完好），恢复后直接用于 diag4/5/6。

## §11 资产清单

- 产品：`src/net.c`、`src/net.h`、`src/browser.c`（工作树 `~/workspace/longos-419/fix/longos419/`）
- 补丁：`~/workspace/.scratch-o61/o187/patch_p1.py`、`patch_p1b.py`、`patch_p1c.py`、`patch_p2.py`、`patch_p3fix.py`、`patch_p4.py`、`patch_p4b.py`、`patch_p4b2.py`、`patch_p4d.py`、`patch_p4e.py`、`patch_p5diag.py`、`patch_p5diag2.py`、`patch_p5revert.py`、`patch_p6.py`（P5-diag 为临时诊断，已 revert；其余为产品/harness 补丁）
- Harness：`tools/qemu_o187_test.py`（dl-basic 14 项；dl-big-only 单测模式）
- 测试站：`~/workspace/.scratch-o61/o187-site/server.py`（:18701）
- 工作笔记：`~/workspace/.scratch-o61/o187/checkpoint.md`
- 证据：`results/o187-run3-stuck-serial.log`（run3 楔死串口）、`results/o187-run5-freeze-serial.log`（run5 冻结串口）
- 20 站未跑：本步不改取回/布局，20 站校正与本步无关。
- install 未跑：播种路径未动（/DOWNLOADS/ 运行时按需创建，不进 install 播种）。

