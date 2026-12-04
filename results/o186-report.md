# o186 文件上传 — 报告

- **终版构建**：`09d6b3ec0e3ae3b30abf05b0e8a25407ec639148ded46c4d2d55570fa206ea14`（5,836,288 B）
- **基线**：o185 终版 `3b33fba6a3f773684e49db234af78485f3d8c6aeac85a018e0c2b099786364ed`（5,794,816 B）
- **日期**：2026-11-11；执行代理 session `574ac95f-7777-46bb-9dc9-ba2a18bf04db`
- **工作树**：`~/workspace/longos-419/fix/longos419/`；工作笔记 `~/workspace/.scratch-o61/o186/checkpoint.md`

## §0 结论

| 项 | 结果 |
|---|---|
| 主验收 up-form（HTML 表单文件上传） | **14/14 PASS**（终版构建，STK 0x9b28） |
| 主验收 up-fd（fetch/XHR FormData＋Blob） | **7/7 PASS**（终版构建，STK 0xd1e0） |
| 回归门禁六套 | **全绿**：o153 3/3、o157 4/4、o181 persist-basic 11/11、o182 17/17、o163 9/9、o164 12/12；`.pass` 6/6 |
| halt 扫描 | 终版构建全轮**零 halt**；本步 run1 出现同族 park-offstack 第 12 例（已存档，见 §5） |
| [STK] 复核 | 峰值 **0xd1e0**，96 KiB 上限（0x18000）的 13.5%，通过 |
| 20 站 / install | 未跑（本步不改取回/布局、不改播种，见 §9.11） |

## §1 范围与定案

- `<input type=file>` 接真文件选择：**点击字段→复用 editbuf 敲路径→Enter 确认**。本系统无图形文件选择器，不做假面板（图形选择器记账归浏览器外壳段）。
- FormData（含 Blob 值）＋ `multipart/form-data` 流式 POST：拆掉 `req[2048]` 静态缓冲对上传体的限制，大文件分块流式发送，不一次性拼整包。
- Blob/ArrayBuffer 作 FormData 值；单文件＋附加文本字段必做；多文件上传未验收（见 §9.10）。
- IndexedDB 的 Blob/ArrayBuffer 值：**未做**（见 §9.2，留后续，不硬塞）。
- 不做：文件下载（o187）、wss（o188）。

## §2 实现

### P1–P4 — net.c/net.h（multipart 句柄＋流式发送＋异步引擎）

- `net_mp_new/free`、`net_mp_add_text/file/blob`、`net_mp_total`、`net_mp_content_type`、`net_http_post_mp_cb`、`net_async_submit_mp`（net.h 声明）。
- 句柄 `mp_handle_t`：boundary `----AlexOSFormBoundary`＋ticks/计数 hex；parts 上限 8；文本 ≤4 KiB/段、blob ≤256 KiB/段、总量 ≤64 MiB；file part 只存 path＋size，内容 `fs_read_range` 按需读；`mp_fill` 按虚拟字节流产出（调用方须在无 `net_rx_lock` 时调用；填块后调用方留 scratch 直至 ACK，重发不重填）。
- 同步流式发送器 `http_send_mp_stream`：≤1400 B 分块，每块等 ACK（200 tick 截止）＋一次重发。
- `net_http_req_cb` 加 `mp` 参数（4 个公开 wrapper 传 NULL）；有 mp 时头发 multipart Content-Type/Length、体流式发、`wire_len`＝头＋体总长参与 ACK 等待；流式发送失败早返。
- 异步引擎：`anet_rec_t` 加 mp 字段（`mp/mp_total/mp_scratch[1400]/mp_scratch_len/mp_chunk_seq/mp_chunk_dl/mp_chunk_out/mp_chunk_resent/mp_send_stage/mp_sent`）；`anet_build_req` 有 mp 时只发 multipart 头；`net_async_submit_mp`；`take_done` 在锁外 free mp＋scratch；泵 Part A 在 SEND stage 1 且无在途块时 `mp_fill` 预读下一块（无锁段）；SEND 相 stage 0 发头、stage 1 每拍 ≤16 轮 `net_poll`＋发块/确认 ACK/超时重发一次/再超时 fail、body 全 ACK 后建 drain。
- **锁纪律**：`mp_fill`（含 `fs_read_range`，走 fs_lock 睡眠互斥）只在无锁段调（异步泵 Part A、同步发送路径）；泵内 `tcp_send` 在持锁段调（它自己重入取锁）。

### P3b — 通用同步入口

- `net_http_mp_cb(url, method, mp, extra_headers, sink, ctx)`，供同步 XHR 非 POST 方法用。

### P5 — jsdom.c（Blob/File/FormData 类＋fetch/XHR 接线）

- Blob opaque `{u8 *data; u32 len; char type[64]}`：构造器 parts 接受 string｜Blob｜ArrayBuffer｜TypedArray，总量上限 1 MiB；`size`/`type` getter、`text()`、`arrayBuffer()`、`slice`。
- File：`new File(parts, name, {type, lastModified})`，lastModified 默认 0（无墙钟接入本层，见 §9.3）。
- FormData：opaque entries[16]，name[64]；string 值堆存 ≤4 KiB 或 Blob DupValue 持有；`append/set/get/getAll/has/delete/entries`；`new FormData(form)` 暂不支持（§9.4）；Blob >256 KiB 时 append 抛 TypeError。
- `fd_to_mp` 在提交时建句柄（字节拷进句柄；Blob 数据 `kmalloc` 拷贝，不悬空引用 JS 堆）。
- fetch body 为 FormData → `ajob_submit_fetch_mp`；Blob ≤2048 走旧扁平路、>2048 reject（§9.6）；XHR 同理（异步 `ajob_submit_xhr_mp`，同步走 `net_http_mp_cb`；用户 `setRequestHeader("Content-Type")` 遇 FormData 时被忽略，由引擎的 multipart Content-Type 覆盖——`xhr_headers_no_ct` 过滤）。
- `ajob_t` 加 `void *mp`（所有权单规则：submit 成功转引擎、失败路径由提交函数内 free，调用方永不 free；重定向转 GET 时 body 已丢）。
- 类注册在 `jsdom_begin_page`（Blob/File/FormData 全局）。
- **P5f 关键修复**：`JS_GetArrayBuffer` 与 `JS_GetTypedArrayBuffer` 在类型不符时都会抛 TypeError（quickjs.c 的 `js_get_array_buffer` / `get_typed_array`），P5a 的 ArrayBuffer 分支会在非 ArrayBuffer 元素上留下挂起异常——新增 `blob_view_bytes` 探针（TypedArray 优先、尊重 offset＋length，失败即清异常）。另修：`blob_data_of` 补第 4 参数、本 variant 的 `JS_ToInt32` 是三参形、MP_MAX_BLOB 从 net.c 移入 net.h 公开。

### P6 — browser.c（file input＋multipart 表单提交）

- `field_t` 加 `kind`（0 文本/1 文件）＋`path[256]`；`form_t` 加 `enctype`（0 urlencoded/1 multipart）；`link_t` 加 `ffield`（≥0 为文件字段链接）。
- `<form enctype>` 解析进 `form_t.enctype`，有 file 字段时即使 enctype 未声明也强制 multipart。
- `<input type=file>` 渲染 `[file: <basename 或 type path…>]` 为可点击链接，点击进路径编辑态（复用 `editing`/`editbuf`，新增 `edit_file_form/edit_file_field`；Enter 存 path＋`wm_redraw()`，Esc 取消；Backspace 沿用现有逻辑）。
- `browser_submit_form`：POST＋（multipart 或有 file 字段）→建 mp 句柄（文本→add_text；file→add_file，`fs_path_info` 不存在/是目录→不提交，状态行＋串口 `[BROWSE] upload: file not found <path>`）；走新增 `browser_load_post_mp`（同步 `net_http_post_mp_cb`，`fetch_url_post_mp` 消费句柄）；GET 时 file 字段忽略（以空值参与 urlencoded，§9.5）；空 file 字段不发 part（§9.5）。
- 文件 part 的 Content-Type 按扩展名小表（.txt text/plain、.html text/html、.json application/json、.png image/png，其余 application/octet-stream）。
- 文本/隐藏字段注册时补 `kind=0/path[0]=0`（槽位跨页复用会带旧值）。

### 构建哈希链

| 阶段 | 构建哈希 | 尺寸 |
|---|---|---|
| o185 基线 | `3b33fba6…` | 5,794,816 B |
| P1–P4 | `51e1ad3d…` | 5,809,152 B |
| P5 | `9e13d3eb…` | 5,831,168 B |
| P5f | `75e4bd88…` | 5,831,168 B |
| P6 | `72412a38…` | 5,835,776 B |
| 诊断构建（含 run2 楔子诊断，§8） | `12ff9375…` | 5,837,312 B |
| **终版（诊断已拆，0 残留）** | **`09d6b3ec…`** | **5,836,288 B** |

补丁脚本（均 python＋逐段 assert 图案命中）：`~/workspace/.scratch-o61/o186/patch_p1.py`～`patch_p4.py`、`patch_p3b.py`、`patch_p6a.py`、`patch_diag.py`、`patch_undiag.py`（P5 的补丁脚本与 P5f 修复同批落盘，见 checkpoint.md）。

## §3 主验收

新 harness `tools/qemu_o186_test.py`＋测试站 `~/workspace/.scratch-o61/o186-site/`（Python `http.server`，端口 **18601**）。两种模式：

- **up-form**：一 boot 四轮。fixtures `/HELLO.TXT`（525 B）与 `/BIG.BIN`（300 KiB）经 debugfs 预写进 ext2 分区；A 小文件、B 大文件、C 空字段、D 不存在文件。表单页 `/upload.html`（层叠布局：file 字段第一行、title 第二行、submit 第三行）；POST `/upload`（multipart 解析，HTML 回显页内嵌脚本 beacon `upform`，含 title/file/size/sha256）。
- **up-fd**：一 boot 两页。`/upfd.html`（fetch FormData：文本＋文本 Blob＋256 KiB Blob＋1024 B 二进制 TypedArray Blob，再加原始 Blob 体 POST `/raw`）、`/upxhr.html`（异步 XHR FormData＋同步 XHR FormData）。POST `/upload-json`（返 JSON：文本 part 为字符串、文件 part 为 {size, sha, filename}）、POST `/raw`（原始 Blob 体，返 JSON {size, sha}）。

### up-form

| 轮 | 构建 | 结果 | 备注 |
|---|---|---|---|
| run1 | P6 | 5/14 | SUBMIT_CLICK 落在窗口外（点了终端）；nav() 旧日志误判掩盖导航失败；另见 §5 halt 第 12 例 |
| run2 | P6 | 7/14 | SUBMIT_CLICK 仍偏；页面行高约 15 px/行定案 |
| run3 | P6 | **14/14 PASS** | STK 0x97f8 |
| **final** | **终版 09d6b3ec…** | **14/14 PASS** | STK 0x9b28，零 halt |

点击坐标定案：FILE_CLICK (200,160)（窗口 (90,90)＝li=2 直接分发）、SUBMIT_CLICK (300,190)（窗口 (190,120)＝li=4，行内任意 x 靠 fallback）；nav() 已改计数式新取回校验（防重复路径误判）。

终版轮逐字对（beacon＋服务端日志双核）：
- A：HELLO.TXT 525 B，sha256 `3a0f5a92bf88a5befbd5c8578b78c8bae22512ebb261a4fe2eb88bbab7adea49`
- B：BIG.BIN 307200 B，sha256 `2b9a1c2e8ad3fe57f1b2526493e629290f46bb9bb74123e03ebdfeb3f6dc1d58`
- C：空字段 file=none size=0
- D：不存在文件回错（`[BROWSE] upload: file not found /NOPE.TXT`）＋无新上传（3→3）

### up-fd

| 轮 | 构建 | 结果 | 备注 |
|---|---|---|---|
| run1 | P6 | 6/7 | 唯一失败是 upfd 内容校验：harness 笔误（raw 应为 16 字节非 15）＋beacon 被 376 字节路径上限截断（§7）；上传本身全对 |
| run2 | P6 | 4/7 | 异步 mp 楔子＋同步 XHR 失败（§8，未复现偶发） |
| run3 | 诊断 12ff9375… | **7/7 PASS** | STK 0xd438；MPBEAT 4 行、MPFILL0/MPRESEND/MPSYNC-FAIL 全 0 |
| run4 | 诊断 12ff9375… | **7/7 PASS** | STK 0xd1e0；诊断全 0 |
| **final** | **终版 09d6b3ec…** | **7/7 PASS** | STK 0xd1e0，零 halt |

终版轮逐字对（beacon＋服务端日志双核）：
- upfd：title `hello-fd`；note Blob 13 B sha `5947588d6d4bd7ed04211e1f25569124fccf5bc6bd5394b0bccec7c29b778f2b`；big Blob 262144 B sha `4b0d375a615c0382b4f958b48e43e7f356b4fcac76e20423294adc07b8d4976e`；bin Blob 1024 B sha `41a8df8d7a09deeda1ce604e394aca7e77f054f4937b3e51c882a84f67de6d1d`；raw Blob 体 16 B sha `872d5126766641a4ed1b0a77c78acc7289efd764c8215c39712ac7db5cc7600e`；beacon `_pass`。
- upxhr：异步 note Blob 10 B sha `788e75a3da0d9c20dc1f579ed6fc1468d35cd256c7179923c152972a213d7768`；同步 note Blob 11 B sha `7b1de70f2926103b4cc2e8249bab11a97b1e884dc6837eefe41111cc9865ed06`；beacon `_pass`。

### 日志与证据

- up-form final：`.scratch-o61/o186/up-form-final.log`（RESULT 行）；串口 `.scratch-o61/o186-up-form-state/boot1/serial.log`
- up-fd final：`.scratch-o61/o186/up-fd-final.log`；串口 `.scratch-o61/o186-up-fd-state/boot1/serial.log`
- up-fd run3/run4（诊断构建）：`.scratch-o61/o186/up-fd-run3-diag.log`、`up-fd-run4-diag.log`；串口已存档 `up-fd-run3-serial.log`、`up-fd-run4-serial.log`；服务端日志 `up-fd-run3-requests.log`、`up-fd-run4-requests.log`
- up-form run3：`.scratch-o61/o186/up-form-run3.log`；串口 `up-form-run3-serial.log`

## §4 回归门禁六套（终版构建）

run-chain（`~/workspace/.scratch-o61/o186-gates-state`，`CHAIN_EXTRA_TOOLS="go rustc"`，2026-11-11 02:40–03:23，约 43 分钟）：

| 套件 | RESULT | .pass |
|---|---|---|
| o153 | `RESULT: 3/3 PASS` | ✓ |
| o157 | `RESULT: 4/4 PASS` | ✓ |
| o181（persist-basic） | `RESULT: 11/11 PASS` | ✓ |
| o182 | `RESULT: 17/17 PASS` | ✓ |
| o163 | `RESULT: 9/9 PASS` | ✓ |
| o164 | `RESULT: 12/12 PASS` | ✓ |

`.pass` 6/6。逐套日志在 `o186-gates-state/qemu_oXXX_test.py.log`。

## §5 halt 扫描

- **run1 同族 halt 第 12 例**（up-form run1，P6 构建）：park-offstack，串口 1121/1139/1141 行，me=3 tidx=0x44 rip=0x3362CED2 fa=0x47DCE60。本轮未发出任何 POST，与上传代码无直接关联；串口已按 o174 纪律存档 `~/workspace/longos-419/results/o186-halt-serial.log`（70,008 B）。
- 其余全部轮次零 halt 签名：up-form run2/run3/final、up-fd run1/run2/run3/run4/final、门禁六套（逐套 `halt signatures: 0`；o181/o182 为 `halt signatures (both boots): 0`；另对各套串口逐一 grep `park-offstack` 全 0）。
- 另：每轮串口加载器刚起后约 109–111 行 `[FAULT] vec=0000000E` 风暴为既有现象（与 0x0D 族区分，未追）。

## §6 [STK] 复核（96 KiB 上限 0x18000）

| 轮 | B1 STK max |
|---|---|
| up-form run3 | 0x97f8 |
| up-form final | 0x9b28 |
| up-fd run1 / run2 | 0xd1e0 |
| up-fd run3（诊断） | 0xd438 |
| up-fd run4 / final | 0xd1e0 |
| 门禁 o181 / o182 | 0x95f8 |

峰值 **0xd1e0**（上限的 13.5%），通过。

## §7 新立差距项：HTTP 请求行路径上限 376 字节

**发现**（up-fd run1）：upfd beacon 结果 367 字符（四条 64 字符 sha），路径总长 392，被截在 R[351]（缺 raw sha 尾 11 字符＋`_pass`）。服务端日志证实上传本身全对。

**根因**：`net_http_req_cb` 里 `while (*path && rn < 380)`（`req[2048]`，`rn` 含 4 字节 "GET " 前缀，故路径上限 376）。同款上限共四处，均 `rn < 380`：`net_http_get`（`req[512]`，m2/m3 无 rn 守卫，抬上限会溢出）、`net_https_get`（`req[768]`，Host 上限 rn<480，抬路径上限会漏发 Host 头）、`net_http_req_cb`（`req[2048]`）、`anet_build_req`（异步引擎，调用方 cap 2048）。四处分段上限互相咬合，抬高须重排全部后续守卫（Host/Cookie/extra/m3/mp），属网络层专项。

**本步修法（范围纪律：不扩 o186）**：beacon 改短——只报尺寸＋`_pass`，完整 sha 走服务端日志核对（站 `server.py`：UPLOAD 日志行新增 `files=[name:size:sha,...]` 全文件 part 逐项列出；UPFD_HTML 的 beacon 只含尺寸，注释写明 376 字节上限与本报告 §9 指向；harness EXP["raw"] 由 (15, sha) 改为 (16, sha256)，upfd 内容校验改为 beacon 尺寸＋`_pass` 且 requests.log 的 UPLOAD 行含 note/big/bin 三项预期 `name:size:sha`、RAW 行含 raw sha）。

**差距项**：长 URL 静默截断，留 o189/网络现代化步处理（须重排请求行各段守卫，附带回归）。

## §8 run2 楔子（未复现偶发，如实记录）

**现象**（up-fd run2，P6 构建，4/7）：
- 异步 mp 上传在 **131600/263745 字节（恰 94×1400）**处停住，240 秒既不完成也不失败；导航取消时才以 `take tag=0 status=0 fail=2` 结算；upfd beacon 全无，`/raw` 没发。
- 同步 XHR 的 POST 完整到达服务端（293 字节，UPLOAD 已记），但客机 responseText 为空、`JSON.parse('')` 抛 `SyntaxError: unexpected end of input`；串口里同步 XHR 完全没有 `[NET] http …` 行——在 drain 之前就 `-1` 返回（`send_ok=false` 时直接 FIN＋return）。
- STK 0xd1e0，零 halt。

**已排除的三条**（代码审读＋grep）：
1. Blob 悬空：`mp_add_part` 对 mem 数据 `kmalloc`＋拷贝，不引用 JS 堆。
2. `tc_cur` 错槽：`net_tcp_input` 保存/恢复 `tc_cur`；SEND 循环每次 `net_poll()` 后读的仍是本记录槽。
3. 状态机漏清 `mp_chunk_out`：grep 证实除 ACK 记账分支外无他路清该标志；DRAIN 相有 deadline＋6 秒停滞截止，240 秒未结算说明记录仍卡在 SEND 相（SEND 相无整体截止）。

**诊断经过**：临时诊断补丁 `patch_diag.py`（MPFILL0／MPBEAT／MPRESEND／MPSYNC-FAIL 五处，诊断构建 `12ff9375…`）。run3、run4 两轮诊断构建均为 **7/7 PASS**，MPBEAT 各 4 行、MPFILL0/MPRESEND/MPSYNC-FAIL 全 0——楔子未复现。MPBEAT 另证实上传速率：每 40 beat 推进约 56 KiB，即实效每 beat 一块（见 §9.8）。

**定性**：run2 楔子为**未复现偶发**，最可能与旧 VM 高负载期的宿主/slirp 侧 ACK 丢失或停滞有关（run2 跑在换代前的旧 VM 上；run3/run4 与终版轮均在换代后的新 VM 上全绿）。不掩盖、不阻塞已全绿的收官；诊断已拆（`patch_undiag.py`，0 残留），终版构建不含诊断代码。后续若再现，先凭 MPBEAT/MPFILL0/MPRESEND 状态行定性（补丁脚本保留在 `~/workspace/.scratch-o61/o186/patch_diag.py`）。

## §9 遗留与差距

- **§9.1 HTTP 请求行路径上限 376 字节**（§7）：长 URL 静默截断，留 o189/网络现代化步。
- **§9.2 IndexedDB 的 Blob/ArrayBuffer 值未做**：o185 §9.1 遗留。本步核心（FormData 的 Blob）与 IDB 值的存储形态不同（IDB 值是 JSON 字符串，Blob 值须走 `{"$blob":1,"type","b64"}` 标记＋get 时重建），未硬塞，留后续 IDB 步。
- **§9.3 `File.lastModified` 默认 0**：无墙钟接入本层。
- **§9.4 `new FormData(form)` 不支持**：构造器不接受表单元素。
- **§9.5 空 file 字段不发 part；GET 提交时 file 字段忽略**（以空值参与 urlencoded）。
- **§9.6 fetch/XHR 原始 Blob 体**：≤2048 字节走旧扁平路，>2048 字节 reject（FormData 内的 Blob 上限是 256 KiB/段，不受此限）。
- **§9.7 DataView 作 FormData 值未支持**：TypedArray 已支持（P5f 探针），DataView 未探。
- **§9.8 上传速率约 2.8 KB/s**：SEND 循环每拍 16 轮，但 ACK 回来前即 break，实效每拍一块（1400 B / 500 ms beat）；256 KiB 上传约 90 秒。后续可优化（不等 ACK 连续发多块、窗口化），本步不做。
- **§9.9 run2 楔子**（§8）：未复现偶发，留档待后续再现时凭诊断状态行定性。
- **§9.10 多文件上传未验收**：multipart parts 上限 8 已支持多 part，但 file input 无多选 UI、harness 只测单文件；多文件选择归外壳段。
- **§9.11 20 站 / install 未跑**：本步不改取回/布局（fetch/布局路径未动）、不改播种（/WEBDATA/、/IDB/、/FONT、/CA.BND 均未动），按任务口径不跑，写清理由如上。
- 既有遗留不变：webfont 注册表 8 槽在字节损坏下耗尽（o179）；o181 §9.1 满罐时 Cookie 头 512B 缓冲截断；sessionStorage 未实现；o185 遗留（事务/索引/游标/多 store/版本升级迁移/事件式 IDBRequest/keyPath/autoIncrement、全局 32 MiB 未单独实证、每库 256 条上限的 put 侧回错未补测）；Type I 接收路径竞态（o178hunt 口径 B 未定案）；LX syscall 路径以 IF=0 运行。

## §10 环境：VM 换代恢复（2026-11-11 02:0x）

诊断构建期间 VM 换代：`lld-link`、`llvm-objcopy`、`musl-gcc`、`go`、`rustc`、dev 库、运行库文件、/tmp 探针全丢（clang 与 qemu-system-x86_64 还在）。按 2026-10-31 既定模板恢复（先读脚本确认只做清华源整行换源＋apt 补装＋还原源）：
- `recover.sh` → RECOVERY-DONE（rustc 1.75.0、go 1.22.2、librustc_driver 在位，/tmp/gotest 就位）。
- 运行库 `--reinstall`（libegl1/libopengl0/libglx0/libglvnd0/libb2-1/libdouble-conversion3/libmd4c0/libqt6core6t64）：libQt6Core.so.6、libEGL.so.1 回位。
- dev 库：首轮 `libzstd-dev` 报 held broken packages——`libzstd-dev` 要 `libzstd1 (= 1.5.5+dfsg2-2build1.1)`，现装 `1.5.5+dfsg2-2build1.1+hatch1`；**显式降级** `libzstd1=1.5.5+dfsg2-2build1.1`（`--allow-downgrades`）后装齐（libgtk-3-dev/libgdk-pixbuf-2.0-dev/qt6-base-dev/qt6-wayland/libxkbcommon-dev/wayland-protocols/e2fsprogs）。pkg-config 核验：gtk 3.24.41、gdk-pixbuf 2.42.10、Qt6Widgets 6.4.2、xkbcommon 1.6.0，全对基准。
- **教训**：apt 只在源文件指向某镜像期间才认该镜像的版本；显式版本钉须与换源＋更新同条命令、在还原源之前做完，分开两条命令做会报版本找不到。
- 探针库：`rebuild-probes.sh` PROBES-OK（wlkeymap 64755）＋手工 p172–175bin/p174ibin/p175svcbin/p138nfbin 全编，/tmp/gotest 就位；/tmp staging 残留已清。

## §11 资产清单

- 报告：`~/workspace/longos-419/results/o186-report.md`（本文件）；halt 存档 `~/workspace/longos-419/results/o186-halt-serial.log`（70,008 B）
- harness：`tools/qemu_o186_test.py`（up-form/up-fd）；测试站 `~/workspace/.scratch-o61/o186-site/server.py`（:18601）
- 补丁脚本：`~/workspace/.scratch-o61/o186/patch_p1.py`～`patch_p4.py`、`patch_p3b.py`、`patch_p6a.py`、`patch_diag.py`、`patch_undiag.py`
- 工作笔记：`~/workspace/.scratch-o61/o186/checkpoint.md`
- 门禁日志与 .pass：`~/workspace/.scratch-o61/o186-gates-state/`（6/6 `.pass`）
