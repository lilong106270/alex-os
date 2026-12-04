# o180 评估 — Web API 长尾

**结论：只评估，未改代码。** 基线为 o179 终版构建 `d8c93229…`（5,700,608 B，
字体段 o175–o179 已收官）。本稿覆盖 P11 路线第④段「Web API 长尾」全部六项，
每项给现状定案（代码锚点均经 grep 核实，行号指当前树）、实现路径草案与分步序
建议（o181 起）。评估方法：通读 o179/o150/o157/o158 报告与 o154/o155/o156/
o166 相关节＋全树 grep；未跑 QEMU、无验收轮。工作笔记见
`~/workspace/.scratch-o61/o180/notes.md`。

## 0. 现状总览（本段的出发点）

浏览器到 o179 为止是「能读静态页＋简单 JS、能登（表单＋内存 cookie）、
能做有限交互（fetch/XHR 同步、localStorage 内存）」的状态。o150 的三档口径
（能读／能登／能交互）到本稿时：**能读**已稳（布局＋字体段收官，20 站
A9/B10/C0/未判1）；**能登**半通（表单 GET/POST＋内存 cookie 已有，
o153/o154；但 cookie/localStorage 一重启就丢，登录态跨重启不存在）；
**能交互**半通（fetch/XHR/el.click() 已有，o156/o157；但传输同步、
无 WebSocket、无 IndexedDB、无上传下载）。

### 0.1 JS 桥现状（src/jsdom.c，全局对象清单 jsdom.c:1195–1221）

| 全局 | 状态 |
|---|---|
| `print`、`document`、`location`、`console`、`navigator`、`window`（= global 自身） | 有 |
| `localStorage`（o155） | 有，内存 32 条，见 §3 |
| `fetch`（o156）、`XMLHttpRequest`（o157） | 有，传输同步，见 §4 |
| `setTimeout`/`setInterval`/`clearTimeout`/`clearInterval` | 有，MAXTIMERS 24（jsdom.c:115） |
| `getComputedStyle`（o175） | 有 |
| `WebSocket`、`indexedDB`、`Worker`、`Event`/`CustomEvent`/`MessageEvent`、`Blob`、`FormData`、`FileReader`、`URL`/`URLSearchParams`、`TextEncoder`、`crypto`、`history`、`screen` | **全无**（全树 grep 零命中） |

元素原型（jsdom.c:484–510）：`textContent`、`innerHTML`、`id`、`className`、
`tagName`、`style`、`onclick`、`getAttribute`、`setAttribute`、`click`、
`addEventListener`、`removeEventListener`。`style` 仅 8 项（jsdom.c:461）：
color/backgroundColor/display/fontSize/fontWeight/textAlign/fontFamily/
fontStyle。**没有** `createElement`、`getElementsByTagName`、`classList`、
`dataset`（jsdom.c grep 零命中）。

事件模型：只有 click。`el_add_listener` 只认 `type[0]=='c' && type[1]=='l'`
（jsdom.c:439–447），其余事件名静默丢弃；处理器表 MAXHANDLERS 32
（jsdom.c:275–276），分发走 `jsdom_on_click`（jsdom.c:654 起：先内联
onclick 属性 JS_Eval，再走注册 handlers）。无 `Event` 对象、无冒泡／捕获、
无 `preventDefault` 以外的事件语义。

JS 运行时：QuickJS 2024-01-13＋CONFIG_BIGNUM（tools/build.py:124）。
每页 `jsdom_begin_page` 新建 runtime＋context（jsdom.c:1145–1161），
JS_SetMemoryLimit 64 MiB、JS_SetMaxStackSize 96 KiB（与 192 KiB 线程栈配套，
o151）。事件泵：`browser_tick`（browser.c:6270–6273，desktop_tick／beat
线程约 500 ms 一拍驱动）→ `jsdom_pump`（jsdom.c:155–183：跑到期 timers＋
`pump_jobs` ≤64 轮）。`js_lock` 为递归互斥（jsdom.c:50 起），脚本内重入安全。

### 0.2 网络现状（src/net.c）

- 单会话模型：`net_busy` 全局（net.c:153），HTTP 助手一次只一会话。
- TCP 槽：TCP_SLOTS 8（net.c:678）；slot 0 归浏览器，1..7 归 LX 进程 socket
  （net.c:939 注释）。每连接 rxbuf 16 KiB（net.c:688），通告窗口写死 8 KiB
  （net.c:729 `put16(seg + 14, 8192)`，o157b 遗留）。
- 接收循环（net_http_req_cb 内，net.c:1701–1730）：120 s 总帽
  （`overall = … + 12000` ticks）＋数据停滞 6 s 即断；chunked 解码已做
  （net.c:1300–1360）；头解析校验＋Content-Length 比对已落地（o179 §4.1）。
- 请求构造：HTTP/1.0 固定格式（net.c:1670–1700），`req[2048]` 静态缓冲，
  POST 体受 `rn < 2040` 限制；固定头含 `User-Agent: AlexOS/6.9`、
  `Accept: text/html,…`、`Accept-Language: zh-CN,…`；POST 固定
  `Content-Type: application/x-www-form-urlencoded`（net.c:1684），
  无 multipart。
- 重定向：Location 头扫描（net.c:1216–1231），fetch/XHR 各自跟 ≤5 跳
  （jsdom.c:959/1075 附近循环）；POST 转 GET（o157）。
- HTTPS：`net_https_get`（net.c:1396），静态读缓冲 `rb[524288]`
  （net.c:1426，512 KiB，与 PAGE_CAP 2 MiB 不一致，o158 遗留）；TLS 1.2
  ECDHE＋TLS 1.3 已通（o163/o164），根库 /CA.BND 验链（o166），但 P-384／
  P-521 根不可锚（36 张）、SHA-1 签名不支持（o166 §遗留）。
- o179 的 option B 锁（net.c:81 起，`net_rx_lock`）：锁永不跨 ARP 等待；
  死锁定案教训——`int 0x80` 是中断门（IF=0），syscall 路径以 IF=0 运行，
  持锁睡眠会冻住 BSP 的 HPET tick（o179 §4.2）。**本段一切网络改动须遵守：
  锁内只做不睡眠的操作；等待一律在锁外。**
- 无 HTTP 缓存（全树 grep：仅 ARP 缓存 net.c:203；Expires／Max-Age 被接受
  后忽略，net.c:1100 注释）。

### 0.3 存储与文件现状（src/fs.c、fs.h:14–15）

- 落盘原语齐全且已在用：`fs_read_file`／`fs_write_file`／`fs_create_file`／
  `fs_write_range`／`fs_read_range`／`fs_mkdir`／`fs_unlink`／`fs_rename`，
  全部走 `fs_lock` 递归睡眠互斥串行化（fs.c:154–177）。
- 已有调用方：`/AI.CFG`（ai.c:77）、编辑器保存（editor.c:173–174）、
  pkg 索引与包文件（pkg.c:118–190）、`/var/log/syslog`（process.c:1139）。
- install 播种模式已成型（src/install.c）：`/CA.BND` 致命验签播种
  （`cabnd_seed`，install.c:119–141）＋`/FONT` 非致命播种（`font_seed`，
  install.c:155–174）。**运行时数据（cookie／LS／IDB／缓存）不进播种**，
  见 §3.4。
- ext2 根卷 128 MiB（o88 定版），在线更新 KA／KB 双槽只换 KERNEL.EFI
  （src/update.c），数据盘不动——升级不丢运行时数据是现成性质，无须迁移。

### 0.4 容量上限总表（本段改动须在表内记账）

| 域 | 上限 | 锚点 |
|---|---|---|
| JS 内存／C 栈 | 64 MiB／96 KiB | jsdom.c:706–707、1159–1160 |
| 定时器／事件处理器 | 24／32 | jsdom.c:115、275 |
| 页面／行 | PAGE_CAP 2 MiB／MAXL 8192 | browser.c:34、36 |
| fetch／XHR 体 | 512 KiB 各 | jsdom.c:903、992 |
| HTTPS 读缓冲 | 512 KiB | net.c:1426 |
| cookie／localStorage | 32 条各 | net.c:1102、jsdom.c:738 |
| 表单／字段 | 8／16 | browser.c:79–80 |
| TCP 槽／rxbuf／窗口 | 8／16 KiB／8 KiB | net.c:678、688、729 |
| 线程栈 | 192 KiB | o151，[STK] hwm 常驻 |
| webfont 注册表 | 8 槽 | o179 §3.1（字节损坏下可耗尽，候选修法待议） |

---

## 1. WebSocket

### 1.1 现状定案：无

全树 grep `websocket`／`WebSocket` 零命中。无握手、无帧解析、无事件。
最接近的先例是 XHR 类（jsdom.c:985–1130：opaque `xhr_t`＋finalizer＋
`JS_NewCFunction2` 构造器）与 fetch 的 Promise 模型（jsdom.c:852–983）。

### 1.2 实现路径草案

**① JS 侧（新类，仿 XHR 模式）**：`WebSocket` 构造器＋`send()`／`close()`＋
`onopen`／`onmessage`／`onerror`／`onclose` 属性＋`readyState`／
`bufferedAmount` 读回。事件分发须先把事件模型从"只有 click"扩到
"click＋message／open／close／error"：`handler_set` 的 kind 位可复用，
但 `el_add_listener` 的 `"cl"` 前缀硬编码须改为按事件名分派
（jsdom.c:439–447），并新增一个 `MessageEvent` 的最小形态
（至少 `{data, type}`；`origin`／`lastEventId` 后做）。`addEventListener("message")`
应与 `onmessage` 属性走同一分发表（与 click 的 listeners＋onclick 双轨同构）。

**② 握手（缺两块基础原语，须先补）**：
- **SHA-1：树内没有。** 只有 sha256／sha512（src/sha256.c、sha512.c）；
  x509.c:59–72 提 SHA-1 仅为"不支持"注释。WebSocket 的
  `Sec-WebSocket-Accept` 是 SHA-1（16 字节随机 key＋GUID）后 base64，
  RFC 6455 §1.3。新增 `src/sha1.c/h`（约 100 行），宿主对拍 RFC 3174
  向量＋RFC 6455 §1.3 的 `dGhlIHNhbXBsZSBub25jZQ==` → `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=`。
- **base64：树内没有**（全树 grep 零命中）。新增编解码各约 30 行，
  宿主对拍 RFC 4648 向量。两者均可进 `src/` 供后续复用（HTTP Basic
  认证、data: URL 皆可用）。
- 请求行：`net_http_req_cb` 的请求构造是 HTTP/1.0 固定格式
  （net.c:1670–1700），无 Upgrade 头。WS 握手须单独发一次 HTTP/1.1
  请求（`Upgrade: websocket`＋`Connection: Upgrade`＋`Sec-WebSocket-Key`＋
  `Sec-WebSocket-Version: 13`），复用 `net_tcp_conn_*` 原始槽 API
  （update.c:127–147 已有先例），不走 `net_http_req_cb`。

**③ 帧层（自写，约 300–400 行）**：FIN／opcode（text／binary／close／
ping／pong）／mask（客户端帧必须 mask）／分片重组／ping→pong 自动回／
close 握手（回 close 帧再关）。帧解析须与 o179 的接收锁配合：
读循环在 `net_poll` 侧（持 `net_rx_lock` 的临界区只做"把字节拷进 WS
缓冲"，不睡眠、不调 JS）；帧完整后置 `ws_dirty` 标志，由
`browser_tick` → `jsdom_pump` 在 beat 线程回调 JS（与现有
`js_dirty`／`nav_req` 模式同构，browser.c:6270–6273、jsdom.c:186–200）。
**绝不能在持锁的 net_poll 回调里直接调 JS**（o179 死锁定案：IF=0 路径
持锁睡眠冻 tick；JS 回调可重入 layout，锁序会乱）。

**④ 长连接与 net_busy 的冲突**：WS 占一个 TCP 槽长期不释放，而
`net_busy` 一次只许一会话。方案：WS 不走 `net_http_req_cb`，走
`net_tcp_slot_alloc`（update.c 同款）占 slot 1..7 之一；页面加载／fetch
继续用 slot 0＋net_busy。并发上限：WS 连接数建议先定 2（每连接一个
16 KiB rxbuf 槽位已由 tc_slots 覆盖；帧重组缓冲另计，建议 64 KiB／连接，
记账）。页面切换时 WS 连接的处理：先按"随页面 reset 关闭"（与
`jsdom_begin_page` 每页新建 context 同口径，简单、 fail-closed），
跨页保持是后一步。

**⑤ wss:// 另列一步**：`tls_connect` 目前是"一次握手＋同步收发"
模式（net_https_get），wss 需把 TLS 记录层改成流式（握手后保持
`tls_*` 会话＋逐记录加解密＋与 WS 帧层对接）。工作量与 ws:// 相当，
单列 o188，不在本步口径内。

### 1.3 容量与风险

- 新增 BSS／静态：帧重组缓冲 64 KiB×2 连接、SHA-1 上下文约 100 B、
  base64 无状态。JS 侧每连接一个 opaque＋回调持有（finalizer 释放，
  仿 XHR）。
- 风险点：① 帧解析与 `net_poll` 的锁交互（§1.2-③ 是本步最难处，
  验收须含"传输中途页面仍可交互"的对照）；② 调度器 IF=0 路径的
  潜伏问题（o179 §4.2，调度器层差距项）可能在 WS 长连接等待中再次
  显形——本步只消除 WS 路径触发点，不动 syscall 入口；③ 掩码／分片
  的边界条件（64 位长度、control 帧禁分片）须宿主单测先行。
- 验收口径：本地 ws:// 回显服务器（Python 手写或 `websockets` 库），
  文本往返＋二进制往返＋ping／pong 自动回＋close 握手＋onmessage
  顺序＋传输中途 setTimeout 照常触发；硬门禁复跑。

---

## 2. IndexedDB

### 2.1 现状定案：无

全树 grep `indexeddb`／`IndexedDB` 零命中。无 KV／B-tree 存储引擎，
无 structured clone，无 IDB 的 JS 桥。最接近的地基是 §3 的
localStorage（内存 KV，origin 隔离）与 §0.3 的文件原语。

### 2.2 实现路径草案

**① 存储格式（文件级，不自写 B-tree）**：每 origin 一个目录
`/IDB/<origin-hash>/`，每 object store 一个文件。记录格式：
`[u32 key_len][key bytes][u32 val_len][value bytes]` 顺序追加＋
内存索引（启动时扫文件建 key→offset 表）。值序列化：先只支持
JSON 可序列化值（QuickJS 侧 `JS_JSONStringify` 已有 C API 形态，
jsdom.c:885 用过 `JS_ParseJSON`；stringify 须核实导出——若无，
用 `JS_Eval("JSON.stringify(v)")` 兜底，记账）。Blob／ArrayBuffer
值暂不支持（记账，与 §5 的 Blob 步合并议）。

**② 事务语义（先做单操作原子）**：`put`／`delete` 单步写临时文件
＋`fs_rename` 原子替换（fs.h:14 已有 `fs_rename`；pkg.c 已有
"写临时＋换名"先例意识，须核对 pkg.c 写法）。多操作事务、
索引（`createIndex`＋`getAll`／游标）第二步；版本升级
（`onupgradeneeded`＋`versionchange`）与事务同批或第三步。

**③ JS 侧（新类簇，仿 XHR＋fetch 的 Promise 模式）**：
`indexedDB.open(name[, version])` → `IDBOpenDBRequest`（`onsuccess`／
`onerror`／`onupgradeneeded`，`result` 为 `IDBDatabase`）→
`db.transaction(store, mode)` → `IDBObjectStore.put/get/delete` →
`IDBRequest`（`onsuccess`＋`result`）。请求对象复用 fetch 的
Promise 形态更省事，但 IDB 规范是事件式 Request——本系统事件模型
只有 click，**建议先走 Promise 形态**（`open().then(db => …)`，
与 fetch 的 Promise 能力复用、pump_jobs 已有），事件式 Request
记账后做。`IDBDatabase`／`IDBObjectStore` 的 opaque＋finalizer
仿 XHR（jsdom.c:985 起）。

**④ 跨页存活**：`jsdom_begin_page` 每页新建 runtime／context
（jsdom.c:1145–1161），IDB 的数据库句柄与内存索引须放**静态区**
（与 localStorage 的 `g_ls`、cookie 的 `g_cookies` 同模式），
JS 侧只持轻量 opaque 引用。页面 reset 时关闭未完成请求
（fail-closed，记账）。

### 2.3 容量与风险

- 配额（先定，验收时量）：每 origin 8 MiB、全局 32 MiB；超限
  `put` 回 `QuotaExceededError`（先以字符串错误记账，DOMException
  类后做）。ext2 根卷 128 MiB，32 MiB 上限约占 1／4，须在报告里
  算清账。
- 风险点：① 写放大与 `fs_lock` 持有时间——`put` 在 `js_lock`＋
  `fs_lock` 下写盘，别阻塞 beat 线程太久（大值写盘须分片或放
  后台，记账）；② 内存索引随库增大而涨（每记录约 key 长＋16 B，
  万级记录约数百 KiB，须在验收里量）；③ 损坏恢复：文件头 magic＋
  版本＋每记录 CRC（复用 §3 的格式纪律），损坏则丢弃该 store
  文件回退空库并打串口行（不静默修、不阻塞页面）。
- 验收口径：本地站 `open／put／get／delete` 往返＋重启后仍在
  （两 boot 间 persist）＋索引／游标（第二步）＋配额超限回错；
  硬门禁复跑。

---

## 3. cookie／localStorage 磁盘持久化

### 3.1 现状定案：内存静态数组，无落盘

- **cookie**：`cookie_t{host[64], path[64], name[32], value[64]}`，
  `g_cookies[MAXCOOKIE]`（MAXCOOKIE 32，net.c:1102–1105）；
  `net_cookie_store`（net.c:1106–1123，同 host＋path＋name 替换、
  满则淘汰最旧）＋`net_cookie_header`（net.c:1126–1145，
  host 精确相等＋cookie path 是请求 path 前缀）＋
  `http_scan_set_cookie`（net.c:1147–1183，取首个 `=` 前为 name、
  其后到 `;` 为 value，扫 `Path=` 属性，默认 `/`）。
  **Domain／Expires／Max-Age 接受后忽略**（net.c:1100 注释、
  o154 报告 §遗留）。`document.cookie` 不存在。
- **localStorage**：`ls_entry_t{origin[96], key[64], value[256]}`，
  `g_ls[MAXLS]`（MAXLS 32，jsdom.c:738–740）；origin＝
  scheme://host[:port]（`ls_origin`，jsdom.c:749–758）；
  `setItem／getItem／removeItem／clear／key／length` 全套
  （jsdom.c:770–848）；满 32 条先淘汰同 origin 最旧、否则全局最旧。
  **sessionStorage 未实现**（o157 遗留）。
- **落盘调用为零**：grep `fs_write_file`／`fs_create_file` 的调用方
  是 ai／editor／pkg／process／shell／store（见 §0.3），
  net.c 与 jsdom.c 均不在内。进程退出即丢，重启后登录态消失。

### 3.2 实现路径草案

**① 格式（两文件，各一行式记录＋校验）**：
`/COOKIE.JAR` 与 `/LS.DB`（或合进 `/WEBDATA/` 目录——建议合进，
与 §2 的 `/IDB/`、§4 的 `/CACHE/` 同一顶级目录，目录管理一次做）。
记录格式：`[u32 magic "CKJ1"／"LSDB1"][u32 version][u32 count]`
＋逐条定长记录（cookie：host／path／name／value 定长，与内存
结构同宽；LS：origin／key／value 定长）＋尾部 SHA-256（复用
src/sha256.c）。启动时读入：magic／版本／SHA 任一不对即**丢弃整
文件回退空态并打串口行**（fail-closed，不静默修、不阻塞启动）。
写回：每次变更后写回全量（文件很小：cookie 32 条 ≈ 7 KiB、
LS 32 条 ≈ 13 KiB，全量重写成本可忽略；扩容后重算）。

**② 写回时机**：变更后立即写（简单、崩溃不丢）或导航／退出时
flush（少写盘、崩溃丢最后一次变更）。建议**变更后立即写**：
文件小、ext2 写已在用（editor／pkg 均如此），且 cookie／LS
变更频率低（登录一次、存几次）。若实测写盘拖慢 beat，再改
节流（变更后 1 s 合并写，记账）。

**③ 扩容（同批做，数字须在实现报告里算清 BSS 账）**：
cookie 32→128（`cookie_t` 约 224 B，＋21 KiB BSS）、LS 32→128
（`ls_entry_t` 约 420 B，＋40 KiB BSS）、LS value 256→1024
（＋96 KiB BSS，总量仍在可接受范围，须与 elrec 式账同口径写清）。
value 截断语义：超长 `setItem` 按现行 `ls_copy` 截断（记账）
或回错（建议回错，o155 的截断是静默的，落盘步顺手改成显式）。

**④ Cookie 语义补齐（同批或紧随其后）**：Domain 后缀匹配、
Expires／Max-Age 过期淘汰（启动时＋每次取用时扫一遍）、
Secure（仅 https 发送）、HttpOnly（JS 不可见——须先有
`document.cookie` 才有意义，见 §3.5）。SameSite 记账不做
（无跨站导航的完整模型，先不碰）。

**⑤ `document.cookie`（顺带或单列一步）**：globals 清单里没有
cookie；落盘步可顺带加 `document.cookie` 读（拼当前 origin 的
jar 条目）／写（解析 `name=value; Path=…` 走 `net_cookie_store`），
约 100 行。HttpOnly 的 cookie 对 `document.cookie` 不可见。
若步内放不下，单列 o189 小项。

### 3.3 验收口径

重启后 cookie／LS 仍在（两 boot 间 persist，同一测试站先后两轮）；
损坏文件（宿主改一字节）回退空态且启动不崩；满 128 条淘汰最旧；
过期 cookie 不发送；硬门禁复跑（o153／o154／o155 的原验收页）。

### 3.4 装机播种／升级迁移口径（定案）

- **不进 install 播种**。`/CA.BND`／`/FONT` 是系统数据（随镜像走、
  签名验后写盘）；cookie／LS／IDB／缓存是**用户运行时数据**，
  只在首次使用时由浏览器自己建文件。install 流程不碰它们。
- **升级无迁移问题**。在线更新 KA／KB 双槽只换 KERNEL.EFI
  （update.c），数据盘不动；旧版无文件 → 空态启动；文件损坏 →
  §3.2-① 的丢弃重建分支。格式版本字段就是迁移点：将来格式变，
  读入时按 version 分支处理，旧版文件可丢弃（用户数据可再生，
  记账）。

---

## 4. 真异步网络＋HTTP 缓存

### 4.1 现状定案：传输同步，无缓存

- **同步**：`js_fetch` 内直接调 `net_http_get_cb`／`net_http_post_cb`
  （jsdom.c:950–967），`xhr_send` 内直接调 `net_http_xhr_cb`
  （jsdom.c:1073）；浏览器主加载 `fetch_once`／`fetch_url`
  （browser.c:181–234）同样同步。Promise 是真的（`JS_NewPromiseCapability`，
  jsdom.c:870–885），但 resolve 发生在传输完成之后——脚本在
  `fetch()` 调用期间整段阻塞，页面无交互、无 timer 泵。
  `async` 参数被接受但忽略（`xhr_open` 存 `x->async`，`send` 不分支，
  jsdom.c:1020–1075 附近）。
- **缓存**：零。`Cache-Control`／`ETag`／`Last-Modified` 全树
  grep 零命中（除 o154 的忽略注释外）；每次导航／fetch 都重新取回。
- 接收侧已具备的件：chunked 解码、Content-Length 比对、头校验、
  option B 锁（§0.2）。缺的是"把一次传输拆成多拍推进"的状态机。

### 4.2 实现路径草案（真异步）

**① 拆状态机**：把 `net_http_req_cb` 的"发请求→drain 循环"拆为
`net_async_step(slot)`：CONNECT → SEND → DRAIN → DONE／FAIL，
每 beat（`browser_tick`，约 500 ms）推进一格；每格内部仍是
"发一段／drain 一次"的短操作，**不持锁睡眠**（o179 锁纪律）。
fetch／XHR 的 Promise 在 DONE 时 resolve（走现有 `pump_jobs`），
FAIL 时 reject（走现有 `fetch_reject`，jsdom.c:913）。

**② 并发模型（先做队列，不做多路）**：`net_busy` 单会话语义保留，
待办请求进 FIFO 队列（建议上限 4，每项一个 `fetch_body_t`，
512 KiB 上限不变——4 并发最坏 2 MiB 堆内存，须记账；超限的
fetch 立即 reject，不静默排队）。多路并发（多 TCP 槽同时传输）
是后一步：TCP_SLOTS 8、slot 1..7 目前归 LX socket，浏览器多路
须与 LX 侧抢槽＋改 `net_busy` 为 per-slot 锁，工作量翻倍，
不放在第一步。

**③ 取消与超时**：`AbortController` 须状态机支持取消点
（DRAIN 格检查 `aborted` 标志 → 发 FIN、清槽、reject
`AbortError`）；超时沿用现有 120 s 总帽＋6 s 停滞断
（net.c:1709、1724），异步化后改为"每格检查 deadline"。
`fetch` 的 `signal` 选项与 XHR 的 `timeout`／`abort()` 同批
或紧随其后（o157 遗留已记：XHR 无 timeout／abort）。

**④ 验收口径**：fetch 发起后页面仍可交互（setTimeout 回调在
传输中途触发、点击照常分发）；多 fetch 按序／乱序 resolve 均
正确；取消后连接释放（后续 fetch 不被卡住）；硬门禁复跑。

### 4.3 实现路径草案（HTTP 缓存）

**① 先内存缓存，后落盘**：内存表 URL→`{body, headers, expires}`，
上限 4 MiB／32 条、LRU 淘汰（与 TTF 字形缓存 1 MiB 同量级口径，
须算 BSS／堆账）。语义：`Cache-Control: max-age`／`no-cache`／
`no-store`、`Expires`、`ETag`＋`If-None-Match`（304 回填）、
`Last-Modified`＋`If-Modified-Since`。只缓存 GET、只缓存 200、
`Set-Cookie` 响应不缓存（与 o154 的 jar 分离）。

**② 落点**：缓存层落在 `net_http_get_cb` 入口之下（页面加载
`fetch_once`、JS `fetch`、XHR 三路同享——三路目前各自调
`net_http_*_cb`，见 browser.c:191、jsdom.c:957／1073）。
`fetch_binary`（字体／图片／脚本取回）是否走缓存：先不走
（字体／图片有自己的缓存：TTF 字形缓存、img 解码缓存），
记账后议。

**③ 落盘缓存（后一步）**：`/CACHE/` 目录，复用 §3 的文件格式
纪律（magic＋版本＋SHA 校验、损坏丢弃）；配额建议 16 MiB；
落盘只存 body＋headers，不存 JS 侧状态。注意 ext2 根卷
128 MiB 的总账：IDB 32 MiB＋缓存 16 MiB＋其他，须在实现报告里
合算一次。

**④ 验收口径**：同一 URL 二取命中（串口 `[CACHE]` 命中行＋
服务端请求计数为 1）；max-age 过期重取；304 回填后 body 一致；
no-store 不缓存；POST 不缓存；硬门禁复跑。

---

## 5. 文件上传下载

### 5.1 现状定案：两者皆无

- **上传**：`<input type=file>` 不存在。browser.c:5884–5926 的
  input 解析只区分 `hidden`／`submit`／`button`／其余一律按文本
  字段处理（`value`／`placeholder` 显示为 `[值]`，进 forms 的
  name／value 模型，`field_t{ name[32], value[64] }`，
  browser.c:81–82）。`type=file` 会被当成普通文本框显示。
  提交只走 `application/x-www-form-urlencoded`（net.c:1684 固定
  Content-Type），无 multipart／form-data。JS 侧无 `File`／
  `FormData`／`Blob`（§0.1）。
- **下载**：全树 `download` 仅 store.c:197–200 的应用商店下载
  （ELF 程序下载＋落盘，另一条产品线）。浏览器无
  Content-Disposition 处理、无下载管理器、无 `blob:` URL。
  大文件出路目前只有页面加载（PAGE_CAP 2 MiB 截断）与
  `fetch_binary`（字体 1 MiB、图片 CSS_POOL 上限）。

### 5.2 实现路径草案（上传）

1. **`<input type=file>` 解析**：file 类型单独成字段（不进
   forms 的 value 模型，另存路径字符串，长度上限 256 记账）。
2. **文件选择 UI**：现状无通用文件选择对话框。先做极简版：
   复用 `fs_list`（fs.h:15）的文件列表对话框（键盘上下选＋确认），
   或先只支持在输入框里敲路径（记账，体验差但能验收）。
   完整文件管理器式选择器是外壳段的事，不在本步扩。
3. **multipart 编码**：`net_http_post_cb` 须支持 multipart 体
   （boundary 生成、文件内容读 `fs_read_file`）。**关键约束**：
   请求构造目前是 `req[2048]` 静态缓冲（net.c:1671），POST 体受
   `rn < 2040` 限制——multipart 大文件须改**流式发送**
   （头＋字段分段 `tcp_send`，文件内容分块读、分块发，不整文件
   进内存）。流式发送与 option B 锁的交互：每段发送是短操作，
   锁内只组包＋发送（o179 口径），分段之间不持锁。
4. **JS 侧**：先做纯 HTML 表单上传（无 JS API）。`FormData`／
   `Blob`／`File` 另一步（与 §6 的小项补齐合并议）。

### 5.3 实现路径草案（下载）

1. **触发**：`http_drain` 头解析处加 `Content-Disposition: attachment`
   扫描（仿 `http_scan_location`／`http_scan_set_cookie`，
   net.c:1216／1147），命中则走下载分支不进 `page[]`。
   另支持 `<a download>` 属性（解析时记标志，browser.c 的
   链接模型已有 `links[]`，加一位即可）。
2. **落盘**：保存到 `/DOWNLOADS/<文件名>`（`fs_create_file`＋
   `fs_write_range` 分块追加，流式写盘——下载不走 `page[]`，
   不受 PAGE_CAP 2 MiB 限制；文件名须净化，禁路径穿越
   `../`，记账）。进度：drain 回调已按 sink 推进，可打
   `[DOWNLOAD] n/total` 进度行（total 未知时只打已收字节）。
3. **UI**：最小占位——下载完成打串口行＋桌面通知行（或浏览器内
   状态行）；完整下载管理页（列表／暂停／重下）是 P11 外壳段
   「下载管理」的事，本段只做传输＋落盘＋最小 UI 占位，
   不抢外壳段的活。
4. **验收口径**：本地站 multipart 上传回显（字段＋文件内容一致）；
   attachment 下载落盘＋SHA-256 与源一致；超大文件（＞2 MiB）
   流式不爆内存（[STK] hwm＋JS 内存上限对照）；文件名穿越被拒；
   硬门禁复跑。

---

## 6. 覆盖审计（其余 API 按常用度 × 实现成本排序）

对照口径：以 o150 审计站（`~/workspace/.scratch-o61/o150-site/server.py`，
:18099）＋o157／o158 的验收页为基线，逐项核 JS 桥现状。
排序＝网页常用度 × 实现成本（高常用、低成本在前）。

### 6.1 已有（本段不重做，只列出作基线）

静态页＋CSS 布局＋矢量字体（o167–o179）；JS 执行＋setTimeout／
setInterval；location 跳转；302 跟随；表单 GET／POST（o153）；
cookie 会话 jar（o154）；localStorage 内存（o155）；fetch／XHR
同步（o156／o157）；el.click()＋原生点击＋onclick／addEventListener
（click only，o157）；getComputedStyle（o175）；TLS 1.2 ECDHE＋
TLS 1.3＋CA 验链（o163／o164／o166）；document.getElementById／
querySelector／querySelectorAll；textContent／innerHTML 读写。

### 6.2 缺失，按优先级排序

| # | API | 常用度 | 成本 | 现状锚点／备注 |
|---|---|---|---|---|
| 1 | `document.cookie` | 高（登录态读写） | 低（走现有 jar，约 100 行） | 无；随 §3 落盘步顺带或 o189 |
| 2 | `sessionStorage` | 高 | 低（复用 LS 代码，origin＋tab 会话键） | 无（o157 遗留）；与 §3 同批 |
| 3 | `getResponseHeader`／`response`／`responseType`（XHR） | 高 | 低（头已解析，缺回读口） | XHR 无（o157 遗留）；`response` 只有 responseText |
| 4 | `URL`／`URLSearchParams` | 高 | 低（`browser_resolve` 已有，见 browser.c；缺 JS 包装） | 无；纯 JS 包装＋C 侧复用 |
| 5 | `Blob`／`File`／`FormData`／`FileReader` | 高（上传下载的前提） | 中（须二进制体＋multipart，见 §5） | 无；与 §5 合并议 |
| 6 | `AbortController`／`signal`、XHR `timeout`／`abort` | 中高 | 中（依赖 §4 状态机取消点） | 无（o157 遗留）；随 §4 |
| 7 | `WebSocket`（ws://） | 高（聊天／直播／协同） | 高（SHA-1＋base64＋帧层＋事件扩，见 §1） | 无；o184 |
| 8 | `IndexedDB` 基础 | 中高（离线应用） | 高（存储格式＋序列化＋请求模型，见 §2） | 无；o185 |
| 9 | `Event`／`CustomEvent`／`MessageEvent` 构造器＋冒泡 | 中 | 中（事件模型扩，见 §1.2-①） | 无；随 §1 或 o189 |
| 10 | `history`（`pushState`／`popstate`） | 中 | 低中（导航栈已有雏形？须核——`location` 只有 reload／assign，jsdom.c:643–644；后退栈未见） | 无；单列小步 |
| 11 | `navigator.onLine`／`language`／`platform` | 中 | 极低（常量回读；`userAgent` 已有 jsdom.c:1214） | 仅 userAgent；o189 顺带 |
| 12 | `crypto.subtle.digest`（SHA-256） | 中 | 低（sha256.c 已有，只缺 JS 包装＋Promise） | 无；o189 顺带（AES-GCM 后议） |
| 13 | `TextEncoder`／`TextDecoder` | 中 | 低（UTF-8 编解码已有 `utf8_put`／`decode_entity`，browser.c） | 无；o189 顺带 |
| 14 | `IntersectionObserver`／`ResizeObserver` | 中低 | 高（须布局脏检查钩子） | 无；后做 |
| 15 | `Notification` | 低 | 中（须桌面通知通道） | 无；后做（外壳段议） |
| 16 | `Geolocation` | 低 | 高（无位置源；NAS／真机才有意义） | 无；后做，标环境依赖 |
| 17 | `WebRTC`／`Service Worker`／`Push API`／`WebGL`／`Web Audio`／`WebAssembly`／`Shadow DOM` | 各有 | 极高 | **明确不做**，见 §8 |

**DOM 缺口另记**（不单列步，随各步顺带补）：`createElement`／
`getElementsByTagName`／`getElementsByClassName`／`classList`／
`dataset` 均无（jsdom.c grep 零命中）；`el.style` 仅 8 项
（jsdom.c:461）。`innerHTML` 写目前走 `el_set_html`（与
`el_get_text` 同函数，jsdom.c:485–486），解析能力须在实现步里
核实——本稿未深入，不写结论。

---

## 7. 分步序建议（o181 起）

按"先地基、后高楼；先小步验证、后大项攻坚；不依赖 NAS／真 GPU
的优先"排。**每步照例：实现＋主验收＋硬门禁复跑＋20 站抽测
（抽测只在影响面涉及时跑）＋零 halt 签名。**

| 步 | 目标（一句话） | 验收口径 |
|---|---|---|
| **o181** | cookie／localStorage 落盘（§3）：`/WEBDATA/` 下两文件＋启动读入＋变更写回＋扩容 128 条＋过期淘汰 | 重启后仍在；损坏文件回退空态；满额淘汰；o154／o155 原验收页复跑 |
| **o182** | 真异步网络（§4.2）：fetch／XHR 拆状态机＋待办队列（≤4）＋取消点 | 传输中途 timer／点击照常；多 fetch 正确 resolve；取消后连接释放 |
| **o183** | HTTP 缓存（§4.3）：内存缓存 4 MiB／32 条＋max-age／ETag 304 回填 | 二取命中（服务端计数 1）；过期重取；304 回填一致；no-store 不缓存 |
| **o184** | WebSocket ws://（§1）：SHA-1＋base64＋握手＋帧层＋message 事件 | 本地回显站文本／二进制往返＋ping／pong＋close＋传输中交互对照 |
| **o185** | IndexedDB 基础（§2）：open／put／get／delete＋单 store＋Promise 形态 | 本地站往返＋重启后仍在＋配额超限回错 |
| **o186** | 文件上传（§5.2）：`<input type=file>`＋multipart 流式发送 | 本地站上传回显字段＋文件内容一致；＞2 MiB 流式不爆内存 |
| **o187** | 文件下载（§5.3）：Content-Disposition 检测＋流式落盘 `/DOWNLOADS/`＋最小 UI 占位 | 下载落盘 SHA 一致；＞2 MiB 流式；文件名穿越被拒 |
| **o188** | WebSocket wss://：TLS 记录层流式化＋与 WS 帧层对接 | 本地 wss 回显站往返（复用 o163／o164 的本地 TLS 服务器） |
| **o189** | 覆盖小项补齐（§6.2 #1–6、#9–13 中未随前步落地的）：document.cookie、sessionStorage、getResponseHeader、URL／URLSearchParams、AbortController 余项、history、crypto.subtle.digest、TextEncoder／Decoder、Event 构造器 | 每项一页对照（beacon 回传 verdict，o150 模式） |
| **o190** | Web API 段收官：全量回归（o153–o189 验收页）＋20 站抽测＋段总报告 | 段收官四件套口径（报告＋门禁＋抽测；更新包／视频按 P11 收官交付要求另议） |

**排期说明**：o181 与 o182 无依赖，可调换顺序；o183 依赖 o182 的
状态机分层决策（缓存落点在 `net_http_get_cb` 之下，若 o182 改了
分层，o183 跟着走）；o184 依赖 o182 的事件泵（`ws_dirty` 模式）
与 §1.2-② 的两原语；o185 依赖 o181 的文件格式纪律（magic＋版本＋
SHA）；o186／o187 依赖 o182 的流式发送思想（POST 体改流式）与
§3 的落盘纪律；o188 依赖 o184＋TLS 流式化。**o189 可拆**：小项多，
若一轮塞不下，按 §6.2 的顺序拆成 o189a／o189b，不硬凑一轮。

**每步通用硬门禁**（沿 o175–o179 口径）：o153／o157／o163／o164
＋o170–o173 核心页抽跑＋o175–o179 字体页抽跑（期望按新口径重标、
理由逐项写报告）＋零 halt 签名＋[STK] hwm 复核。

---

## 8. 明确不做（本段口径，与 o175 评估稿同款写法）

| 项 | 理由 |
|---|---|
| Service Worker／Push API | 须后台执行模型＋独立 JS 上下文＋生命周期管理＋与页面 context 的隔离，等于再造一个运行时宿主；本段无此地基。 |
| WebRTC | 须 UDP 媒体栈＋DTLS／SRTP＋ICE／STUN，树内 UDP 只有 DNS／DHCP 级的 `udp_exchange`（net.c:628），无媒体传输层；且本沙箱封宿主 UDP（o158 实证），连验收环境都没有。 |
| WebGL／WebGPU | 属 GPU 段（P11 架构级三件），须 virgl／真 GPU 后端；o159 已实证本沙箱与 NAS 均无后端。 |
| Web Audio | 属媒体段（＜audio＞／＜video＞），与 §5 的文件下载不同路；按 P11 路线进媒体段议，不在本段扩。 |
| WebAssembly | QuickJS 2024-01-13 无 WASM 运行时；自写 WASM 解释器是独立大项，不在本段口径内。 |
| Shadow DOM | 布局引擎无影子树模型；o167–o173 的盒树是单树，影子根须重做元素／样式／事件三路的作用域，后做。 |
| WOFF2 解码／OTF-CFF／FontFace API／unicode-range | o179 已定不做（字体段收官口径），本段不重开。 |
| CORS 强制 | o179 已定不做；本段的 fetch／XHR 仍按"同源测试站＋直连"口径，跨源限制是外壳／安全段的事，记账不做。 |
| HTTP/2、HTTP/3 | 属 P11 网络现代化段（路线第⑥段之后），本段只做 HTTP/1.x 的异步化与缓存。 |
| 多进程沙箱／JS JIT | 属 P11 架构级三件，排队尾（GPU 前一件 JS JIT 开工时提醒用户备机，见 GOAL.md 常驻提醒）。 |
| Cookie SameSite、IndexedDB 索引／游标／多操作事务（第一步） | 不是不做，是后做：见 §2.2-②、§3.2-④ 的分步口径。 |

---

## 9. 环境依赖标注（哪些项依赖 NAS 实机或真 GPU）

- **不依赖 NAS／真 GPU，可全程本地验收**：o181（落盘）、o182（异步）、
  o183（缓存）、o184（ws，本地回显站）、o185（IDB）、o186／o187
  （上传下载，本地站）、o189（小项）。**本段 10 步里 9 步不依赖**，
  按路线优先做。
- **依赖 NAS 实机（公网／真机网络）**：无硬性依赖。但 o182／o184
  的"真实站点长连接稳定性"（如真实聊天站点的 WS 保活）须家网实测，
  本地只能验协议正确性——报告里须如 o161／o173 口径写清"本地镜像
  口径，不宣称真实站点可用"。DNS 在沙箱里时好时坏（o158 实证：
  宿主封 UDP 致 slirp DNS 不可靠），公网验收须标环境局限。
- **依赖真 GPU**：无。本段无渲染侧改动；o188 的 wss 也不涉 GPU。
- **依赖用户本人的事**：无。本段无须 NAS 密码、无须真机配合、
  无不可逆操作、无花钱项。

---

## 附录：锚点索引（行号指当前树，改动前 grep 核实）

- JS 桥全局：src/jsdom.c:1195–1221；el 原型：src/jsdom.c:484–510；
  style 8 项：src/jsdom.c:461；事件只认 click：src/jsdom.c:439–447；
  处理器表：src/jsdom.c:273–276；分发：src/jsdom.c:654 起。
- 定时器／泵：src/jsdom.c:104（pump_jobs ≤64）、113–183（timers／pump）、
  155（jsdom_pump）；browser_tick：src/browser.c:6270–6273；
  begin_page：src/jsdom.c:1145–1161；内存／栈上限：src/jsdom.c:704–708。
- fetch／XHR：src/jsdom.c:852–983（fetch）、985–1130（XHR）；
  FETCH_CAP／XHR_CAP：src/jsdom.c:903、992。
- 浏览器取回：src/browser.c:181–250（fetch_once／fetch_url／fetch_binary）、
  6826–6861（fetch_url_post）；PAGE_CAP：src/browser.c:34。
- cookie：src/net.c:1098–1183；MAXCOOKIE：src/net.c:1102。
- localStorage：src/jsdom.c:734–848；MAXLS：src/jsdom.c:738。
- 网络：net_busy：src/net.c:153；TCP_SLOTS：src/net.c:678；
  rxbuf：src/net.c:688；窗口 8192：src/net.c:729；接收循环：
  src/net.c:1701–1730；请求构造：src/net.c:1670–1700；
  chunked：src/net.c:1300–1360；HTTPS rb：src/net.c:1426；
  锁：src/net.c:81 起；原始槽 API 先例：src/update.c:127–147。
- 文件：src/fs.h:14–15；fs_lock：src/fs.c:154–177；
  install 播种：src/install.c:119–174；更新器：src/update.c。
- 表单／input：src/browser.c:79–82（form_t／field_t）、5884–5960
  （input／textarea／select 解析）；multipart 缺失：全树 grep 零命中；
  download 缺失：浏览器侧全树 grep 零命中（仅 store.c:197–200 应用商店）。
- SHA-1／base64 缺失：全树 grep 零命中（x509.c:59–72 仅注释）。
- HTTP 缓存缺失：全树 grep 零命中（仅 ARP 缓存 net.c:203）。
- QuickJS 版本：tools/build.py:124（CONFIG_VERSION "2024-01-13"＋CONFIG_BIGNUM）。
- 前序报告：results/o150-report.md、o154-report.md、o155-report.md、
  o156-report.md、o157-report.md、o158-report.md、o166-report.md、
  o178hunt-report.md、o179-report.md。
