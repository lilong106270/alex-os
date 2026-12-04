# o185 IndexedDB 基础 — 收官报告

- 步骤：o185（P11 浏览器主线，Web API 长尾第五步；o180 分步序之五）
- 基线：o184 终版构建 `47e402e1…`（5,771,776 B）
- 终版构建：**`3b33fba6a3f773684e49db234af78485f3d8c6aeac85a018e0c2b099786364ed`**（5,794,816 B，+23,040 B）
- 状态：**收官**。主验收三模式全绿；回归门禁六套全绿；全轮零 halt 签名（run2 的内核 fault 是新签名、已定案修复，见 §4.2，不属同族 halt）。
- 报告日期：2026-11-11（UTC）
- 工作笔记：`~/workspace/.scratch-o61/o185/checkpoint.md`
- 测试资产：测试站 `~/workspace/.scratch-o61/o185-site/`（:18501）、harness `tools/qemu_o185_test.py`（三模式 idb-basic／idb-quota／idb-corrupt）、二分脚本 `~/workspace/.scratch-o61/o185/mini_test.py`

## 1. 结论

IndexedDB 基础版落地：Promise 形态的 `indexedDB.open`／`deleteDatabase`、`IDBDatabase`／`IDBObjectStore`（put／add／get／delete／getAll／clear／count），单 store 起步、out-of-line key，数据落盘 `/IDB/<hex32>.IDB`（magic＋版本＋SHA-256，损坏回退空态，写临时＋fs_rename 原子替换），配额每 origin 8 MiB／全局 32 MiB（put 时检查，超限 reject `QuotaExceededError`）。

主验收：

| 模式 | 结果 | 关键证据 |
|---|---|---|
| idb-basic | **10/10 PASS**（run4） | put→get 往返、delete 后 undefined、add 重复拒、缺 key 拒、重启后读回 2 条 |
| idb-quota | **8/8 PASS**（run5） | 31 条 256 KiB 值成功、第 32 条 `QuotaExceededError`；重启后 count 31、getAll 31 |
| idb-corrupt | **7/7 PASS**（run6） | 64 B 全 0xAA 损坏→`load corrupt, empty`→put fresh→写回 65 B、magic IDB1 |

回归门禁六套全绿：o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12（chain-exit=0，6 枚 `.pass` 齐全）。

[STK] hwm：主验收峰值 0xcc00（52,224 B），门禁 o181／o182 峰值 0x95f8，均未越 96 KiB 上限。

20 站静态抽测：**本步未跑**——本步不改取回／布局／渲染，只加 JS 存储 API 与落盘路径，页面加载与布局路径未动；20 站判据与本步无关，见 §7。

install 验证：本步未跑——/IDB 是运行时按需创建的目录，不进 install 播种（与 /WEBDATA/ 同口径，o181 未播种）；播种路径未动。

## 2. 设计（侦察定案，见 checkpoint）

### 2.1 存储格式与落盘路径

- 落盘：`/IDB/<hex32>.IDB`，hex32 = SHA-256(origin + '\0' + dbname) 前 32 hex 字符，**小写字母表**，单层平铺。平铺而非 o180 草案的“每 origin 一目录、每 store 一文件”：origin 含 `://`、dbname 可含任意字符，哈希平铺避开全部路径清洗；单 store 起步时一库一文件已够用，多 store 留后续（见 §9）。
- 文件格式：`[magic "IDB1"][u32 fmtver=1][u32 dbver][u32 count][记录：u32 klen][key][u32 vlen][value JSON][SHA-256 32B]`。
- 读入校验：magic／版本／count≤256／总长精确／SHA，任一不对即整库丢弃回退空态并打 `[IDB] load corrupt, empty`（o181 落盘纪律同款）。
- 写回：malloc 组装全文件 → fs_write_file 到 `.TMP` → fs_rename 原子替换；写前 fs_mkdir("/IDB")。fs_rename 原子替换已证实：ext2_rename 会替换已存在目标。
- 与 o181 共存：IndexedDB 走独立目录 /IDB，不与 /WEBDATA/COOKIE.JAR、/WEBDATA/LS.DB 混用。

### 2.2 JS API（Promise 形态，同步结算）

- 全局 `indexedDB`：`open(name[, version])` → Promise<IDBDatabase>；`deleteDatabase(name)` → Promise<undefined>。
- `IDBDatabase`：`transaction(storeName[, mode])` 同步返 `IDBObjectStore`（首个 transaction 定 store 名，后续不同名抛 TypeError；mode 只认 readonly／readwrite，写操作在 readonly 下 reject）；`close()`；`name`／`version` 读回。
- `IDBObjectStore`：`put(value[, key])`／`add(value[, key])`（add 遇已存在 key 拒）／`get(key)`／`delete(key)`／`getAll()`／`clear()`／`count()`，全返 Promise。
- key 必填（string｜number → 规范字符串）；值仅 JSON 可序列化（JS_JSONStringify 得 undefined 或抛错 → reject TypeError）；Blob／ArrayBuffer 值暂不支持（记账，见 §9，与 o186 Blob 步合并议）。
- open 版本语义：version 默认 1；请求版 < 已存版 → reject VersionError；请求版 > 已存版 → 记下新版并保存（本步无 onupgradeneeded，记账）；无 version 参数时按已存版开。
- Promise 形态复用 o182 的 resp_text 模式（jsdom.c：JS_NewPromiseCapability＋立即 resolve，.then 经 pump_jobs 跑）——IDB 操作是本地磁盘操作，同步结算即可，无须 pump settle 路径。

### 2.3 内存与配额

- 内存 `g_idb[8]` 静态（magic 守卫显式 init，.bss 不清零铁律）；每库 `recs[256]`，`key[64]`，`val` 堆指针；单值 JSON 上限 256 KiB；每库键上限 64 B（超长 key 回错，不静默截断）；bytes = Σ(klen+vlen+16) 计配额；BSS 账约 165 KiB（rec 80 B×256＝20,480／库，库结构 ≈20.7 KiB，8 库 ≈165 KiB）。
- 配额：put 时 origin 总量＋增量 > 8 MiB 或全局 > 32 MiB → reject `QuotaExceededError`。全局 32 MiB 本步未单独实证（单 origin 8 MiB 已到顶，全局上限靠求和逻辑，报告写清，见 §9）。

### 2.4 不做（记账留后续）

事务（多操作原子）、索引／游标、多 store、版本升级迁移（onupgradeneeded）、事件式 IDBRequest（onsuccess／onerror）、keyPath／autoIncrement、structured clone 非 JSON 值。

## 3. 实现

- 新增 `~/workspace/.scratch-o61/o185/idb_jsdom.inc`（666 行，完整 IDB 引擎＋JS 类簇），由补丁脚本 `~/workspace/.scratch-o61/o185/patch_jsdom.py` 以四段全 assert 命中的方式插进 `src/jsdom.c`（P1 includes／P2 .inc 插到 fetch 节之前／P3 类注册／P4 全局挂载）；备份 `~/workspace/.scratch-o61/o185/jsdom.c.orig`。
- jsdom.c 新增 `#include "fs.h"`＋`#include "sha256.h"`。C 状态放静态区（与 g_ls 同模式），JS 侧只持轻量 opaque（db 槽位号）；操作全同步，无跨页未完成请求。
- 类注册落点：沿 XHR opaque＋finalizer 模式（jsdom.c:1182 起）与 ws 类簇（jsdom.c:1285 起），在 jsdom_begin_page（jsdom.c:1779 起）注册。
- 本步新增诊断行：`[IDB] load no file, empty`／`[IDB] load ok n=…`／`[IDB] load corrupt, empty`／`[IDB] save ok n=… bytes=…`（此前 save 成功时不打印，harness 的 save ok 检查永假——本步补上打印才可验收）。
- 构建演进：首版 `b1019649…`（5,794,304 B，JS_ToInt32 少传 argv[1] 修后建成）→ 修复 mode 解析 bug 后 `18398c43…`（5,794,816 B）→ 修复 getAll double-free 后终版候选 **`3b33fba6…`**（5,794,816 B）。

## 4. 验收过程

### 4.1 run1 idb-basic — FAIL（产品 bug 一枚：mode 解析）

boot1 beacon：`open;adddup:Error:_ReadOnlyError:_transaction_is_readonly;…`——首个 put 即被 readonly 拒。根因：`idb_db_transaction` 的 mode 解析只看前两字符 `"re"`，`"readwrite"` 也被判 readonly。修复：全串 ls_streq，默认 readonly，未知 mode 抛 TypeError。附带：jsdom.c 是 freestanding、无 string.h，strcmp 不可用——首版修复用 strcmp 编译失败后改 ls_streq。另修 server.py：do_GET 加 REQ 行（此前未记请求日志，致 nav fetched=False 的 harness artifact）。run1 中途停掉（boot2 无意义），QEMU 按 PID 杀净。

### 4.2 run2 idb-basic — 内核 fault 停机（新签名，非同族 halt）

boot1 /idb.html 加载中停机，串口存档 `results/o185-run2-halt-serial.log`（940 行）。

故障行：

```
[HEAP] corrupt block hdr size=FFFFFFFFFFFFFFFF magic=C3C3C3C3C3C3C3C3
[FAULT] vec=0000000E rip=000000003383F5F5 cr2=FFFFFFFFFFFFFFEC cs=00000008
[FAULT] tid=00000001 … faddr=00000000046AAB10 … saved_rip=000000003362F1F1
[FAULT] kernel fault - halted
```

符号解析（本构建现生成 cur.map，SWIN base=0x335C9000，__ImageBase VA=0x140000000）：rip → **malloc_usable_size+0x25**（函数 0x40 字节，+0x25 在函数内）；saved_rip → spin_unlock+0x31；fault anchor → fault_dispatch+0x0；begin anchor → jsdom_begin_page+0x0。无 park-offstack／bad-faddr／SFRAME——**不是同族 halt，是新签名**。

时序：行 924 `[IDB] load no file, empty` → `JS_Eval-done` → 行 926 `[HEAP] corrupt block hdr …` → 行 927 FAULT。**堆块头已是 freed 毒化态（0xC3 填充＋size=-1），free() 再次释放即双重释放**；随后 kfree 二次释放 corrupt PMM 空闲链，malloc_usable_size 读到指针 -4（cr2=-20＝p-16，p=0xFFFFFFFFFFFFFFFC）而 #PF。栈上残留字含 JS_ComputeMemoryUsage／JS_FreeValueRT／free_gc_object 等（原始栈字，未证实调用链；JS_ComputeMemoryUsage 仅在 #ifdef DUMP_MEM 的 JS_FreeRuntime 路径调用，本构建未定义，不可据此定罪）。

### 4.3 二分与根因定案

- mini3（open-only）干净：beacon `open;name:minidb;ver:1;pass`、[HEAP]／[FAULT]／halt 全 0、STK 0xcc00——open／promise／finalizer 无辜。
- mini4（open＋readonly get／count）干净：beacon pass、[HEAP]／[FAULT]／halt 全 0、STK 0xcd28。
- 静态审计定罪：`idb_store_getall` 里 `JS_SetPropertyUint32(ctx, arr, i, v)` 后又 `JS_FreeValue(ctx, v)`。QuickJS 的 SetProperty* 族**吃掉 value 的所有权**（JS_SetPropertyInternal 失败路径也 free val；成功时值归对象所有；既有代码 jsdom.c:553 只调不 free）。多 free 一次 → 解析出的对象 `{a:1,b:[2,3]}` 在数组仍持有时被释放 → 堆损坏 → [HEAP] 毒化头 → malloc_usable_size(-4) #PF。时序吻合：run2 链路第 7 步正是 getAll。
- 修复：删掉 getAll 的 `JS_FreeValue(ctx, v)`（附注释）；全 .inc 复审其余所有权点：SetPropertyStr（err.message）只调不 free ✓；get 的 resolve＋free（JS_Call 不吃参数）✓；JS_Call 返回值 ret 均 free ✓；JS_ToCStringLen／FreeCString 成对 ✓（JS_FreeCString 是 container_of 回 JSString 再 JS_FreeValue，非裸 free）；finalizer 空 opaque 守卫 ✓。仅 getAll 一处错。
- **QuickJS 所有权铁律（本步定案）**：JS_SetProperty* 族吃掉 value 的所有权，调用后不得再 JS_FreeValue；JS_ToCStringLen 返回的指针用 JS_FreeCString 配对；JS_Call 不吃参数，返回值须 free。

#### mini1 作废（陈旧测试站占端口）

run2 的 harness 被杀后其 server.py 子进程（PID 20079）未死、仍占 18501；mini_test 新起的 server 绑定失败静默退出（stdout 丢 DEVNULL），浏览器一直连着旧站（无 mini 页、无 REQ 日志），/idb-mini.html 得 404（status 0x194，bytes 0x26）。已杀 20079，端口已空。教训：**杀 harness 必须同时杀其 server 子进程**（按端口查 fuser／ps 找 server.py）；harness 的 server 启动失败应自检端口。mini1 的零 HEAP／FAULT 无意义（IDB 页根本没加载）。另 mini2 启动即撞旧目录 FileExistsError——mini_test.py 已修（启动时清自己的 state 目录）。

### 4.4 run3 idb-basic — 8/10（产品全过，2 项 harness 口径 bug）

构建 3b33fba6…。boot1：nav loaded／fetched 双 True；beacon `open;adddup:Error:_ConstraintError:_key_already_exists;nokey:Error:_TypeError:_put(value,_key)_requires_a_string_or_number_key;pass`；load no file ✓；save ok ✓（4 次：n=1→2→3→2，bytes 0x4B／0x5C／0x67／0x56，与 put×3＋delete 吻合）。boot2：beacon idbread `open;pass`（重启读回 2 条、值深相等）；STK 0xcc00；两 boot halt 签名 0；HEAP／FAULT 0。

2 项失败皆 harness 字符串 bug（非产品）：① idb_file_names 正则 `[0-9A-F]` 不认小写 hex——idb_hex32 用小写字母表，文件其实在盘；② load ok 检查用十进制 `"n=2"`——串口是 serial_hex32 的 8 位 hex `"n=00000002"`。两项已修（正则加 a-f；n=2→00000002、n=31→0000001F）。

### 4.5 run4 idb-basic — 10/10 PASS ✅

构建 3b33fba6…。日志 `~/workspace/.scratch-o61/o185/run4-basic.log`。

```
B1 beacon idb: BEACON test=idb result=open;adddup:Error:_ConstraintError:_key_already_exists;nokey:Error:_TypeError:_put(value,_key)_requires_a_string_or_number_key;pass
B2 beacon idbread: BEACON test=idbread result=open;pass
B2 STK max: 0xcc00
halt signatures (both boots): 0
RESULT: 10/10 PASS
```

boot1：open／nav／beacon pass（add-dup ConstraintError＋no-key TypeError 均按预期拒）／load no file／save ok／盘上 1 个文件 `b465772fae126d8e506efd3c58786a49.IDB`。boot2：nav／beacon idbread `open;pass`／`[IDB] load ok n=00000002`／STK 0xcc00／两 boot halt 0。验收结论：put→get 往返、delete 后 undefined、add 重复拒、缺 key 拒、重启后读回——全部实证通过。

### 4.6 run5 idb-quota — 8/8 PASS ✅

构建 3b33fba6…。日志 `~/workspace/.scratch-o61/o185/run5-quota.log`。

```
B1 beacon idbquota: BEACON test=idbquota result=e31:Error:_QuotaExceededError:_quota_exceeded;ok31_rej1_pass
B1 [IDB] lines: ['[IDB] save ok n=0000001D bytes=00740165', '[IDB] save ok n=0000001E bytes=00780170', '[IDB] save ok n=0000001F bytes=007C017B']
B2 beacon idbquotaread: BEACON test=idbquotaread result=pass
B2 STK max: 0xcc00
halt signatures (both boots): 0
RESULT: 8/8 PASS
```

boot1：31 条 256 KiB 值成功、第 32 条 QuotaExceededError；31 次 save，末条 n=0x1F bytes=0x7C017B＝8,126,843 B；盘上单文件 `28a22311fc3ed86d81126c4fc6853e23.IDB`，8,126,843 B。boot2：beacon idbquotaread pass（count 31、getAll 31、q0 长 262,142）；`[IDB] load ok n=0000001F`；STK 0xcc00；两 boot halt 0。

配额边界逐字算账：值 `'x'.repeat(262142)` → JSON 262,144 字节（262,142 字符＋首尾引号；最初写 262,144 字符会使 JSON 化后 262,146 字节超单值上限，已纠）。键 q0..q30：q0–q9 klen 2（10 条），q10–q30 klen 3（21 条），Σklen＝83。文件总长＝48（头 16＋SHA 32）＋Σ(klen＋8＋vlen)＝48＋83＋248＋8,126,464＝**8,126,843 B**，与 save ok／盘上文件逐字吻合。配额总量＝Σ(klen＋vlen＋16)＝83＋8,126,464＋496＝**8,127,043 ≤ 8,388,608**；第 32 条再加 (3＋262,144＋16)＝8,389,206 ＞ 8,388,608，超限拒——与设计值逐字吻合。

附：nav /idb-quota.html loaded=False 是预算 artifact（32 次顺序全文件重写超 120 秒预算，beacon 已到，不计入 checks）。run5 后台命令末尾的 `pkill -f` 清陈旧 server 时自杀本 shell（已知纪律：`pkill -f` 会匹配自己命令行；RESULT 已落盘、端口已空，无影响）。

### 4.7 run6 idb-corrupt — 7/7 PASS ✅

构建 3b33fba6…，用 run4 的盘（`~/workspace/.scratch-o61/o185-idb-basic-state/ext2-data.raw`）。日志 `~/workspace/.scratch-o61/o185/run6-corrupt.log`。

损坏验证：64 B 全 0xAA、旧 magic 已无、ok=True。boot1：nav ✓、beacon idbcorrupt pass（损坏后 getAll 0 → put fresh → get fresh → count 1）；`[IDB] load corrupt, empty` ✓；`[IDB] save ok n=00000001 bytes=00000041`；STK 0xcc00；halt 0。

```
B1 beacon idbcorrupt: BEACON test=idbcorrupt result=pass
B1 STK max: 0xcc00
halt signatures: 0
RESULT: 7/7 PASS
```

写回后文件 65 B、magic IDB1、含 'fresh'（16 头＋4 klen＋2 key＋4 vlen＋7 值 `"fresh"`＋32 SHA＝65 ✓）。

## 5. 回归门禁

链：`~/workspace/.scratch-o61/o185-gates-state/`，`CHAIN_EXTRA_TOOLS="go rustc"`，顺序 o153→o157→o181（persist-basic 默认）→o182→o163→o164。

| 套 | 结果 | 备注 |
|---|---|---|
| o153 | **3/3 PASS** | |
| o157 | **4/4 PASS** | |
| o181 persist-basic | **11/11 PASS** | boot2 STK 0x95f8，halt 0 |
| o182 | **17/17 PASS** | boot2 STK 0x95f8，halt 0 |
| o163 | **9/9 PASS** | |
| o164 | **12/12 PASS** | |

chain 日志原文（`chain.log` 尾段）：

```
[23:09:25] DONE qemu_o181_test.py rc=0 RESULT: 11/11 PASS
[23:22:41] DONE qemu_o182_test.py rc=0 RESULT: 17/17 PASS
[23:27:36] DONE qemu_o163_test.py rc=0 RESULT: 9/9 PASS
[23:32:56] DONE qemu_o164_test.py rc=0 RESULT: 12/12 PASS
[23:32:56] chain end
```

chain-exit=0，6 枚 `.pass` 齐全，无 0/0 假 .pass，无残留 QEMU。

**中途插曲：VM 换代中断门禁链。**首趟链 22:42 启动，o153 DONE 3/3 PASS，o157 RUN 中被运行环境重启杀掉（log 停在 browser open，无 .pass；o181／o182／o163／o164 未开始）。换代后核查：qemu／clang／ld.lld／musl-gcc／go／rustc／OVMF 全丢、/tmp 探针 0 个、dev 库丢；树与构建 3b33fba6… 在 ~/workspace 完好。恢复：先读 recover.sh 与 reinstall-toolchain.sh 确认只做换源补装再执行 → recover.sh RECOVERY-DONE（rustc 1.75.0、go 1.22.2、librustc_driver 在位）→ dev 库（libzstd1 显式钉 `1.5.5+dfsg2-2build1.1 --allow-downgrades` 后装齐，gtk 3.24.41／gdk-pixbuf 2.42.10／Qt6 6.4.2／xkbcommon 1.6.0）→ rebuild-probes PROBES-OK（wlkeymap 64755，p*bin 60 个，手工探针＋gotest 齐）→ 凭 .pass 断点续跑（SKIP o153，重跑 o157 起），六套全绿。发车前恢复模板见 §8。

## 6. halt 扫描

- 主验收五 boot 串口（basic boot1／boot2、quota boot1／boot2、corrupt boot1）逐份 grep park-offstack／bad-faddr／SFRAME／kernel fault：**全部 0 命中**；harness 汇总行亦为 `halt signatures … 0`。
- 门禁六套串口：o181／o182 汇总 `halt signatures (both boots): 0`；其余四套串口无 halt 签名。
- run2 的内核 fault（§4.2）是**新签名**：堆 double-free → [HEAP] 毒化头 → malloc_usable_size(-4) #PF，无 park-offstack／bad-faddr／SFRAME，不计入同族 halt 十一例；已定案修复，run3 起同链路零复现。
- mini3／mini4 二分串口：[HEAP]／[FAULT]／halt 全 0。

## 7. 20 站与 install

- 20 站静态抽测：本步未跑（§1 理由）。本步不改取回／布局／渲染，20 站判据与本步无关；o183 轮 20 站 A8／B11／C0 仍为最近立档。
- install 验证：本步未跑（§1 理由）。/IDB 运行时按需创建，不进播种；播种路径（CA＋字体双签）未动。

## 8. 发车前恢复（本轮实证模板）

VM 换代后按序：① `bash ~/workspace/.scratch-o61/recover.sh`（先读一遍确认只做换源补装；清华源**整行替换 URIs**，装 clang／lld／qemu／ovmf＋musl-tools＋golang-go＋rustc／cargo＋strace＋sqlite3，还原源）→ RECOVERY-DONE，逐个 `which` 核验；② dev 库：先 `--reinstall` 运行库集（libegl1／libopengl0／libglx0／libglvnd0／libb2-1／libdouble-conversion3／libmd4c0／libqt6core6t64），再显式钉 `libzstd1=1.5.5+dfsg2-2build1.1 --allow-downgrades`（不含显式版本时 apt 仍把 +hatch1 当最新版）装 libgtk-3-dev／libgdk-pixbuf-2.0-dev／qt6-base-dev／qt6-wayland／libxkbcommon-dev／wayland-protocols／e2fsprogs，还原源，pkg-config 核验 gtk 3.24.41／gdk-pixbuf 2.42.10／Qt6Widgets 6.4.2／xkbcommon 1.6.0；③ `bash ~/workspace/.scratch-o61/rebuild-probes.sh` → PROBES-OK（wlkeymap 64755）＋手工补编 p172bin／p173bin／p174bin／p175bin／p174ibin／p175svcbin／p138nfbin，/tmp/gotest 就位；④清 /tmp/ext2root-* 残留；⑤ maker 预检一次通过再发车。本轮恢复日志：`~/workspace/.scratch-o61/o185/recover2.log`、`recover_devlibs3.log`、`rebuild-probes2.log`。

## 9. 遗留记账

1. Blob／ArrayBuffer 值暂不支持（与 o186 Blob 步合并议）。
2. 事务（多操作原子）、索引／游标、多 store、版本升级迁移（onupgradeneeded）、事件式 IDBRequest（onsuccess／onerror）、keyPath／autoIncrement、structured clone 非 JSON 值——均未做，留后续步。
3. 配额只在 put 时检查；**全局 32 MiB 未单独实证**——单 origin 8 MiB 已到顶，全局上限靠求和逻辑。
4. 单值 JSON 上限 256 KiB、每库键上限 64 B（超长 key 回错）；每库记录上限 256 条（count 校验在读入侧，put 侧超限行为未单独实证——256 条上限与配额同属容量口径，put 满 256 条时的回错路径待补测）。
5. idb_hex32 用小写 hex（harness 正则已同步）；`[IDB] save ok` 成功打印是本步新增。
6. harness 债（本轮已修）：server.py 启动失败静默（应自检端口）、test 站 beacon 导航后 nav fetched 检查依赖 REQ 日志（已补）；mini_test 启动时清自己的 state 目录（已修）。仍待修：server 启动失败自检端口（本轮只记了教训、未改 harness——下轮若复发再改）。
7. `pkill -f` 自杀本 shell 两例（run5 尾、o185 轮早段）：杀进程一律按 PID；杀 harness 必须同时杀其 server 子进程（按端口 fuser／ps 找 server.py）。

## 10. 证据清单

- 报告：`~/workspace/longos-419/results/o185-report.md`（本文件）
- 故障串口：`~/workspace/longos-419/results/o185-run2-halt-serial.log`（940 行，run2 内核 fault 原文）
- 验收日志：`~/workspace/.scratch-o61/o185/run1-basic.log`、`run2-basic.log`、`run3-basic.log`、`run4-basic.log`、`run5-quota.log`、`run6-corrupt.log`、`mini1.log`、`mini2.log`、`mini3.log`、`mini4.log`
- 二分与实现：`~/workspace/.scratch-o61/o185/idb_jsdom.inc`（666 行）、`patch_jsdom.py`、`jsdom.c.orig`、`mini_test.py`、`checkpoint.md`
- 门禁链：`~/workspace/.scratch-o61/o185-gates-state/chain.log`、各轮 `qemu_oXXX_test.py.log`、`done/*.pass`（6 枚）
- 恢复日志：`~/workspace/.scratch-o61/o185/recover2.log`、`recover_devlibs3.log`、`rebuild-probes2.log`、`maker-preflight.log`
- 验收串口：`~/workspace/.scratch-o61/o185-idb-basic-state/*/serial.log`、`o185-idb-quota-state/*/serial.log`、`o185-idb-corrupt-state/*/serial.log`
