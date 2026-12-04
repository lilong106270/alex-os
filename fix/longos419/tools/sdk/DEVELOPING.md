# Alex OS 开发者指南 — 原生应用开发全流程（平台 v1 / API 1.0）

本指南带你从零写出一个 Alex OS 原生应用，并走完
**写代码 → 构建 → 打包 → 签名 → 发布 → 商店/pkg 安装 → 注册 →
运行 → 卸载**的完整链路。范例贯穿使用 `examples/showcase/`
（一个带窗口、工作线程、dlopen 插件与文件读写的动态 GUI 应用）。

配套文档：

- `API.md`（本目录）——原生 ABI 参考（API 1.0 冻结版），每个调用号
  的参数/返回/语义以它为准。
- `README.md`（本目录）——SDK 速览。
- `examples/showcase/README.md`——范例自身的走查注记。

## 0. 先说清的平台口径

- **ABI 已冻结**：API 等级 = 1（`ALEXOS_API_LEVEL`）。已分配的调用号
  与语义只增不改；新能力以特性位（feature bits）逐个点亮，当前
  五位全亮：`api_query(0)` 返回 `(1 << 32) | 0x1f`（bit0 内存、
  bit1 网络、bit2 画布、bit3 线程、bit4 动态链接）。
- **应用启动先探测**：不要假定高号调用存在。先调 `ax_api_query(0)`，
  按 `ax_features()` 的位决定功能降级（见 API.md §5）。
- **信任基线（诚实口径）**：v1 **不做权限执法**。应用在 manifest 里
  声明 `caps`（能力），商店详情页展示，但运行时是全环境权限——没有
  沙箱、没有权限拦截。唯一真实性机制是包签名（见 §9）。请按这个
  事实写文档与上架说明，不要宣称有 v1 不存在的隔离。
- **时间单位**：全系统超时以 **tick** 计（1 tick = 10 ms），名字带
  `_ms` 的才是毫秒（如 `ax_clock_ms()`）。
- **错误约定**：失败一律返回 `-1`（无 errno）；个别调用有专属负码，
  在各自章节与 §14 故障排查中列明。

## 1. 环境与工具

宿主侧只需要：

- `clang`（SDK 配方用 `--target=x86_64-unknown-none-elf` 自带目标，
  不需要交叉工具链包）；
- `python3`（`alexos-cc`/`alexos-pack` 是 python3 脚本）；
- `openssl`（仅 `--sign` 签名时用）。

SDK 本身自包含，不依赖内核源码树：把 `tools/sdk/` 整个拷到任何
目录都能构建。目录结构：

| 路径 | 内容 |
|---|---|
| `alexos-cc` | 构建驱动：静态 / 动态 / 共享库三形态一键构建 |
| `alexos-pack` | 打包工具：应用目录 → `.apkg`（可签名、可写仓库索引） |
| `include/alexos.h` | API 1.0 的 C 声明（`ax_*` 包装） |
| `lib/` | crt0（入口运行时）、libalexos（调用包装 + stdio-lite）、string、malloc |
| `ld-alexos/` | 用户态动态链接器源码；系统内以 `/LDALEXOS.ELF` 落盘 |
| `examples/` | `hello-sdk`（静态）、`hello-sdk-dyn`（动态 + dlopen）、`showcase`（完整范例） |
| `DEVELOPING.md` | 本指南 |
| `API.md` | ABI 参考（冻结版） |

### alexos-cc 三形态

```sh
# 静态可执行（ET_EXEC，缺省形态）
alexos-cc -o HELLO.ELF hello.c

# 动态可执行（ET_DYN PIE，PT_INTERP=/LDALEXOS.ELF）
alexos-cc --dynamic -o APP.ELF app.c LIBFOO.SO
alexos-cc --dynamic -o APP.ELF app.c -L/path/to/libs -lFOO

# 共享库（SONAME 缺省取输出文件名）
alexos-cc --shared -o LIBFOO.SO foo.c
alexos-cc --shared --soname LIBFOO.SO -o libfoo.so foo.c
```

- 透传选项：`-I -D -U -L -l -O* -g -W* -std=*` 与 `.o/.a/.so` 输入；
  其余未知选项、形态冲突、缺参数一律**响亮失败**：打印用法并以
  退出码 **2** 退出。
- `--no-stdlib` 跳过 crt0/libalexos（自备入口时用）。
- 链接后驱动会回读产物 ELF **校验形态**（静态须 ET_EXEC 无
  PT_INTERP；动态须 ET_DYN 且 PT_INTERP 为 `/LDALEXOS.ELF`；共享库
  须带 DT_SONAME），不符即报错——不会产出“能链接但装不上”的文件。
- 冻结配方（N6 设计 D5）：`-ffreestanding -fno-stack-protector
  -fno-builtin -mno-sse -mno-sse2 -mno-mmx -Os`、`-mcmodel=small`、
  可执行 `-fPIE` / 库 `-fPIC`、链接 `--hash-style=sysv
  -z max-page-size=4096`，动态可执行另加 `--dynamic-linker
  /LDALEXOS.ELF --export-dynamic`。
- 客机侧库文件名用大写 8.3 式（`LIBFOO.SO`）——`DT_NEEDED`/SONAME
  里写的就是它；宿主上用 `-l` 时可另存小写 `libfoo.so` 供链接器找。

### crt0 契约

你只写 `int main(int argc, char **argv, char **envp)`。crt0 接住
内核/链接器的寄存器帧（`r8` = dlopen 服务表，静态程序为 0），保存
服务表，调 `main`，以其返回值走 syscall 0 退出。同一份 crt0 服务
静态与动态两种形态；`ax_dl_table()` 取回保存的服务表（静态时为
NULL，`dlopen` 返回 NULL、`dlerror()` 报
`"dlopen: static binary (no dynamic linker)"`）。

## 2. 第一个应用：showcase 全程走查

以下命令**逐字可执行**（本指南的验收即照此原文跑通一遍）。
设 SDK 在 `tools/sdk/`，当前目录为 `tools/sdk/examples/showcase/`。

### 2.1 宿主：构建与打包

打包目录只放载荷四件（`SHOWCASE.ELF`、`LIBPLUG.SO`、
`MANIFEST.TXT`、`NOTE.TXT`），与源码分开暂存：

```sh
SDK=../..
mkdir -p /tmp/n11-apps/showcase
cp MANIFEST.TXT NOTE.TXT /tmp/n11-apps/showcase/
$SDK/alexos-cc --shared  -o /tmp/n11-apps/showcase/LIBPLUG.SO   libplug.c
$SDK/alexos-cc --dynamic -o /tmp/n11-apps/showcase/SHOWCASE.ELF showcase.c
$SDK/alexos-pack /tmp/n11-apps/showcase --repo /tmp/n11-repo
```

最后一行产出 `/tmp/n11-repo/showcase.apkg`（4 个文件）并在
`/tmp/n11-repo/INDEX.TXT` 写入/更新一行索引。起仓库服务：

```sh
cd /tmp/n11-repo && python3 -m http.server 8894 --bind 0.0.0.0
```

（QEMU slirp 客机从 `10.0.2.2` 回访宿主；真机/局域网部署把仓库
地址换成对应主机即可。）

### 2.2 客机：安装、运行、卸载

在客机 ush 里依次执行。动态应用依赖数据卷根上的
`/LDALEXOS.ELF`（动态链接器本体）；全新测试卷先执行一次
`mkbin` 把系统二进制（含它）落盘——装机盘由安装流程提供，
日常开发卷同样只需一次：

```text
mkbin
pkg update http://10.0.2.2:8894
pkg install showcase
apps
run /APPS/showcase/SHOWCASE.ELF
```

预期串口证据（节选）：`[PKG] update ok count=1`、
`[PKG] installed showcase files=4`、`registered showcase
entry=/APPS/SHOWCASE/SHOWCASE.ELF`、`apps` 列表含 showcase、
应用自检标记逐项出现（`SHOWCASE bits=0x1f`、`plug_fn(5)=22`、
`worker-result=2001000`、`note=showcase-note-1.0`、
`file-rw-ok=1`、`gui drawn`、`ev expose`）。

应用开窗后，用鼠标点一下窗口内容区（产生 `SHOWCASE ev mouse`），
再点标题栏关闭盒关窗——应用收到 close-request，打出
`SHOWCASE ev close` 与 `SHOWCASE DONE fails=0` 后干净退出。

第二路启动：双击桌面上的 **Showcase** 图标（效果同上），这次在
ush 里用命令关窗：

```text
gui close showcase
```

卸载并确认注销：

```text
pkg remove showcase
apps
```

预期：`[PKG] removed showcase files=4 extra=1`（`extra=1` 是应用
运行时自建的 `DATA.TXT` 被一并清掉，见 §11），`apps` 里不再有
showcase，串口有 `dropped showcase`。

## 3. 编程模型速查

调用约定（ABI）：`int 0x80`，号在 `rax`，参数依次 `rcx、rdx、rsi`
（个别用 `r8`）。**这不是 SysV 序**——永远走 `alexos.h` 的 `ax_*`
包装，不要手写寄存器约定。路径字符串上限 127 字节，相对路径按
进程 cwd 解析。

常用包装速查（完整表见 API.md §3）：

| 域 | 包装（号） |
|---|---|
| 进程 | `ax_exit`(0)、`ax_spawn`(10)、`ax_spawn2`(31)、`ax_spawn3`(34)、`ax_wait`(11，未结束回 -2)、`ax_kill`(19) |
| 基础 | `ax_write`(1)、`ax_read_key`(2)、`ax_ticks`(3)、`ax_getpid`(7)、`ax_sleep`(8)、`ax_yield`(9)、`ax_uname`(20)、`ax_time`(21)、`ax_sysinfo`(22)、`ax_getrandom`(26)、`ax_procinfo`(33) |
| 文件 | `ax_open`(4)、`ax_read`(5)、`ax_close`(6)、`ax_stat`(12)、`ax_mkdir`(13)、`ax_unlink`(14)、`ax_rmdir`(15)、`ax_rename`(16)、`ax_chdir`(17)、`ax_getcwd`(18)、`ax_getdents`(23)、`ax_lseek`(24)、`ax_chmod`(25)、`ax_fstat`(27)、`ax_pipe`(30)、`ax_dup2`(32，fd 限 0–10) |
| 图形 | `ax_gui_open`(40)、`ax_gui_rect`(41)、`ax_gui_text`(42)、`ax_gui_event`(43)、`ax_gui_close`(44)、`ax_gui_canvas_set`(80)、`ax_gui_canvas_write`(81)、`ax_gui_canvas_show`(82)、`ax_gui_text2`(83)、`ax_gui_event_wait`(84) |
| 网络 | `ax_http_get`(45)、`ax_sock_socket`(60)、`ax_sock_connect`(61)、`ax_sock_bind`(62)、`ax_sock_listen`(63)、`ax_sock_accept`(64)、`ax_sock_sendto`(65)、`ax_sock_recvfrom`(66)、`ax_dns_resolve`(67)、`ax_poll`(68) |
| 内存 | `ax_mmap`(46)、`ax_munmap`(47)、`ax_mprotect`(48) |
| 线程 | `ax_thread_create`(50)、`ax_thread_exit`(51)、`ax_thread_join`(52)、`ax_futex`(53)、`ax_set_tls`(54)、`ax_clock_ms`(56) |
| 动态 | `dlopen/dlsym/dlclose/dlerror`（用户态，经服务表，无新号） |

libalexos 便利件：`ax_printf/ax_snprintf`（`%d %i %u %x %X %p %s
%c %%`、`0`/`-` 标志、域宽、`l` 修饰）、常用 string/memory 函数、
以及基于 mmap 的 `malloc` 家族。注意：**malloc 非线程安全**
（多线程分配要自备 futex 锁）；malloc 的 arena 不归还内核；
大于 128 KiB 的块单独映射、`free` 时解映射。

进程模型：进程表上限 48；每进程 fd 表 1024 项，文件 fd 与 socket
fd 共用。无 `fork/execve`、无信号、无 stdio `FILE*`——进程创建走
`ax_spawn*`，标准 fd/环境经 spawn2/spawn3 打包传入。

## 4. 内存（API §3.5）

- `ax_mmap(len, prot)`：仅匿名私有映射，**急切映射**——返回前帧
  已分配、页表已建、内容全零（不走缺页）。地址永远由内核选
  （hint 忽略）：先 first-fit 复用释放区间，否则在 arena 内 bump。
- arena：`[USER_BASE+32 MiB, USER_BASE+256 MiB)`；单次 len ≤
  128 MiB；每进程至多 **64 个活映射记录**（split 也占记录），满
  回 -1。
- `ax_munmap` 支持任意页对齐子区间（记录自动 trim/split，帧当场
  归还）；`ax_mprotect` 要求范围内每页都落在已有记录内，否则
  -1 且不改任何页。
- prot：`PROT_WRITE(2)` 由 PTE 强制（只读页写入 → 进程被杀，
  退出码 1000+向量，内核与桌面存活）；`PROT_EXEC(4)` 接受但不
  强制（用户页恒可执行）；`PROT_NONE(0)` 页不可达但内容保留，
  改回非 0 原样恢复。
- 进程退出（含被杀）时全部映射帧由 teardown 归还，不 munmap
  不泄漏。v1 无文件映射、无 MAP_SHARED、无 brk。

## 5. 线程与同步（API §3.7）

同进程线程共享地址空间、fd 表与窗口集；每线程独立上下文、用户
栈、TLS 与内核 syscall 栈。

- `ax_thread_create(fn, stack_top, arg, tls_ptr)`：入口帧从零
  构造，`rdi=arg`。**fn 不得 return**（入口帧没有返回地址），
  必须以 `ax_thread_exit(code)` 结束。`stack_top=0` 时内核在
  arena 内急切映射 **1 MiB** 栈（不进 mmap 记录，你 munmap 不
  了它），join 或进程退出时回收；非 0 则栈由你自备、自负生命
  周期。负码：**-11** 线程表满或达 16 线程/进程软上限；
  **-12** 内存/建帧失败；**-1** fn 为空或地址不在用户区。
- 上限：**每进程 16 线程（含主线程）**；系统级线程记账共 64 槽。
- `ax_thread_join(handle, &code)`：阻塞至目标退出并回收之。
  **v1 无 join 超时**——目标永不退出，join 永远等。join 主线程、
  已回收、被他人抢占、自 join 均回 -1。主线程的退出码由父进程
  用 `ax_wait`(11) 收（进程级），与 join（线程级）分工不同。
- `ax_futex(uaddr, op, val, timeout_ticks, nwake)`：op 0=WAIT、
  1=WAKE。WAIT 入口时 `*uaddr != val` 立回 **-11**；被唤醒回 0、
  超时回 **-110**；timeout `(u64)-1` 无限等、0 只查一次。**允许
  虚假唤醒——字是唯一真相**：等待方必须写「比较字 → WAIT →
  重比较」循环；唤醒方必须**先改字、再 WAKE**。WAKE 回真实唤醒
  数。与 LX futex 共用同一张系统表（按物理地址键）。
- 任一线程调 `ax_exit` = 进程退出（先杀其余线程再释放资源）；
  任一线程的用户态故障 = 整进程被杀（退出码 1000+向量）。
- **已知边界**：内核分配的 1 MiB 栈**无 guard 页**，溢出会踩
  相邻映射（自备栈同理）；无线程优先级/亲和；无 detach（未
  join 的已退线程由进程 teardown 兜底回收）；futex 无 priority
  inheritance、无跨进程共享字。

## 6. 网络（API §3.6）

- 流程：`ax_sock_socket(kind)`（1=TCP、2=UDP）→ TCP 客户端
  `ax_sock_connect`；服务端 `ax_sock_bind` → `ax_sock_listen` →
  `ax_sock_accept(timeout_ticks)`；收发可用 `ax_read/ax_write`
  （走 socket 分支）或 `ax_sock_sendto/ax_sock_recvfrom`（带对端
  地址与超时）。`ax_poll(items, n≤32, timeout_ticks)` 事件位
  1=可读、4=可写。
- **read 口径**：内核内部以 ≤300 tick 分片等待，单次 read 在
  分片超时无数据时回 **0（不是 EOF）**——调用方应循环重试读满
  （`read_full` 式写法）。对端关闭/错误才回 -1。
- **共享槽位（v1 已知约束）**：网络层 TCP 槽共 **8 个**、UDP 槽
  共 **4 个**，由原生、LX、浏览器三方共享；耗尽时
  `ax_sock_socket` 回 -1。用完及时 `ax_close`（立即释放槽位）；
  进程退出时 fd 表统一回收，不泄漏。
- DNS：`ax_dns_resolve(name, &ip)` 经系统 DNS 服务器解析 A 记录
  （ush `dns` 查看、`dns <ip>` 设置）；负结果缓存 30 s。
- `ax_http_get(cap≤16384, url, out)`：一次性明文 HTTP GET，无
  持久连接、**无 HTTPS**（HTTPS 走浏览器或后续版本）。

## 7. 图形、画布与事件（API §3.3）

- 窗口槽：用户窗口共 **8 个**（句柄 9–16，全系统共享，原生与
  LX 呈现共用）。`ax_gui_open` 的 w 钳 120–1000、h 钳 80–560，
  位置钳在屏幕内且 y ≥ 28。槽满时 `ax_gui_open` 回 -1。
- **两种绘制面**：
  - 即时模式 `ax_gui_rect`(41)/`ax_gui_text`(42)/`ax_gui_text2`(83)
    ——画完即显，但**下一次全量重绘会以底色+画布覆盖内容区**，
    直接绘制不跨重绘存活；收到 expose 后按需重发。
  - 画布 `ax_gui_canvas_set`(80，w 1–1024、h 1–768) /
    `ax_gui_canvas_write`(81) / `ax_gui_canvas_show`(82)——像素由
    内核持有副本、归窗口所有，重绘时贴到内容区左上；`gui_close`、
    标题栏关闭、进程退出都自动释放；最小化时保留可继续写。
    要持久显示的内容写进画布。
- **字体方案**：`ax_gui_text`(42) 是内核 8 px 位图字体，**仅
  Latin**，文本 ≤47 字节；`ax_gui_text2`(83) 是真字体（TTF 向量
  面）：UTF-8、含 CJK、size 钳 6–64 px、字符串 ≤119 字节，无
  向量覆盖的字回退位图面缩放。中文一律走 text2。要完全自控的
  字形，把自带光栅结果写进画布即可。
- **事件**：`ax_gui_event`(43) 非阻塞轮询，只回 type 1=expose、
  2=click（legacy 口径）。`ax_gui_event_wait`(84) 阻塞等待，
  **首次调用把该窗口切入扩展事件模式（不可退出）**：此后内容区
  按下排 type 4 mouse、标题栏关闭钮排 type 5 close-request（应用
  自行决定，通常回以 `ax_gui_close`）、键盘按下**与抬起**排
  type 3 key。扩展事件环每窗 16 项，满丢新事件；纯指针移动与环
  尾同型合并。键盘事件只投递给**活动**窗口且须已切扩展模式。
  只用 43 的老应用永不切入，行为与 API 1.0 一致。
- **输入泵**：84 的等待循环与 43 的每次调用都会先自泵一轮输入
  管线——应用不需要也不应该自己泵；但纯 `ax_sleep` 干等期间
  事件只排队，要及时处理就回到 84/43。

## 8. 动态链接（API §3.8）

- **形态规则**：动态程序 = ET_DYN + PT_INTERP 写死
  `/LDALEXOS.ELF`；ET_DYN 无 PT_INTERP、ET_EXEC 带 PT_INTERP
  均被 spawn 拒绝（负码）。静态 ET_EXEC 行为与从前逐字节一致
  （入口 r8 恒 0、无 auxv）。用 `alexos-cc` 构建即不会产出非法
  形态。
- 运行时依赖 `/LDALEXOS.ELF` 必须存在于数据卷根：缺失时 spawn
  直接失败（实测负码 **-20**，串口 `[APPREG] launch <name>
  tid=FFFFFFEC` 即此情形）——新卷先 `mkbin`，装机盘由安装流程
  提供。
- **搜索序**：①主程序所在目录 ②依赖方 `DT_RUNPATH`（字面路径，
  不展开 `$ORIGIN`）③`/LIB`。依赖闭包按 DT_NEEDED 传递加载；
  符号走 DT_HASH 线性扫描，作用域 = 加载序、主程序优先
  （`--export-dynamic` 恒开）。
- **急切绑定**：仅支持 RELATIVE/GLOB_DAT/JUMP_SLOT/64/NONE 五种
  重定位，无惰性 PLT。COPY/IRELATIVE/TLS 重定位出现即响亮
  失败；`.so` 带 PT_TLS 同样拒绝。DT_INIT/DT_INIT_ARRAY 按逆
  加载序执行；**DT_FINI/FINI_ARRAY 不执行**（v1 已知限制）。
- **失败口径**：缺库/未定义符号/不支持的重定位，链接器在控制台
  点名（`ld-alexos: <对象>: <原因>: <细节>`）并以退出码 **127**
  结束进程，不留僵尸。
- **dlopen 家族**：经 crt0 保存的服务表转发（见 §1）。dlopen 按
  同一搜索序加载（同名已加载只增引用计数）；dlsym 句柄 NULL 为
  全局查找、非 NULL 在该句柄依赖子树内查找；**dlclose 只减引用
  计数、不解映射**（v1）；dlerror 读后清。**RTLD_NEXT 不支持**，
  RTLD_* 标志 v1 忽略（恒急切+全局）。在 `.so` 内部调 dlopen
  家族，靠的是宿主可执行文件的 crt0 保存表——宿主 exe 必须用
  本 SDK 的 crt0 构建。
- 容量：映射对象与内核映射注册表共用 64 槽量级，`.so` 实用
  上限约 **8–12 个/进程**。

## 9. 打包与签名（API §8、§8.1）

```sh
alexos-pack <appdir> [-o out.apkg] [--repo DIR] [--payload HOST=GUEST ...] [--sign KEY.pem]
```

- 包格式 `.apkg`：文本头 `APKG1` + 每文件一行
  `file <size> <sha256hex> <guest-path>` + `DATA` + 原始内容按行
  序拼接。应用目录内文件映射到 `/APPS/<name>/<相对路径>`；
  `--payload` 追加目录外载荷（绝对客机路径，如商店式根目录
  入口 `entry=/NAME.ELF`）。
- 打包前按客机同口径校验（任一不过响亮拒绝、不写包）：manifest
  可解析；`name` 合法（`[A-Za-z0-9-_]{1,23}`、与目录名大小写不
  敏感相等、且合 pkg 名规小写 `[a-z0-9-_]{1,31}`）；`entry` 必填
  且被包内容覆盖；`loader` 须为 native/lx（缺省 native，其余
  拒绝）；文件数
  ≤128；整包 ≤16 MiB；客机路径 ≤159 字符且无空白；重复路径
  拒绝；未知 manifest 键仅注记。
- `--repo DIR`：写包进 DIR 并新建/更新 `INDEX.TXT`（同名替换、
  他行保留）。索引行格式：
  `pkg <name> <version> <file.apkg> <size> <sha256hex> [<sig128hex>]`
  ——第 7 字段为可选 Ed25519 签名（见下）。
- **签名**：`--sign KEY.pem` 以发布私钥（Ed25519，openssl
  pkeyutl -rawin）对**整包字节**签名，签名写入 INDEX 第 7 字段
  并打印（可贴进商店目录行）。客机侧验签口径双通道统一：
  公钥为内置 `STORE_PUBKEY`，可被数据卷根 `/PUBKEY.HEX` 覆盖；
  **有签必验、验不过响亮拒绝**（`ed25519 signature mismatch -
  package refused`）；**无签时看 sigpol**（桌面 `/SYS.CFG` 的
  `sigpol=` 键）：sigpol=1 拒绝未签名包（`unsigned package
  refused by signature policy`），缺省 sigpol=0 放行未签名
  （N1 冻结口径）。安装成功串口行带 `sig=ok`/`sig=none` 后缀。
- 注意 sha256 是完整性（防损坏），签名才是来源真实性；两通道
  抓取均为**明文 HTTP**，公网托管务必签名并建议 sigpol=1。

客机侧 pkg 命令（ush）：

```text
pkg update <base-url>     # 拉 INDEX.TXT，仓库地址持久化于 /var/lib/pkg/REPO
pkg list                  # 列仓库内包
pkg install <name>        # 下载→双层 sha256→验签→落盘→注册表自登记
pkg remove <name>         # 删清单文件＋清应用目录（见 §11）
```

上限：整包 ≤ **16 MiB**、文件 ≤ **128**（pkg.c `PKG_DL_CAP` /
`PKG_MAX_FILES`，N9 依实现依据由 4 MiB/32 放宽）。

## 10. 发布与商店（API §8、§8.1）

商店目录是一个纯文本 catalog（明文 HTTP GET；抓不到时回退
数据卷根的 `/CATALOG.TXT` 离线目录）：

```text
NAME|Title|Description|URL[|sha256][|Ed25519-sig][|key=value ...]
```

- NAME ≤ **19** 字符（商店名缓冲 20）；目录总量 ≤ **12 个
  应用**、≤ **8 KiB**。`#` 开头行与空行忽略。
- 载荷两种：URL 指向**裸 ELF** → 商店流式安装到根目录并代写
  manifest 登记；URL 以 **`.apkg` 结尾**（大小写不敏感，判别
  依据就是后缀）→ 交 pkg 安装核心：整包 sha（目录给了才验）→
  验签（§9 统一口径）→ 包名由包内 manifest 的 `name=` 推导 →
  落盘登记。**注册来自包内 manifest，商店不为 .apkg 另写**；
  无 manifest 的包在商店通道拒绝（`package has no app
  manifest`），数据类包请走 pkg 通道。
- 详情字段（Ubuntu 借鉴清单 #11）：简介即 Desc；其余以 kv 排在
  sha/sig 之后（解析顺序无关）：`ver=` 版本、`pub=` 发布者、
  `size=` 体积（十进制字节）、`caps=` 权限声明（与 manifest
  caps 同义、仅展示）、`shot=` 截图 URL（**仅登记不抓取**——
  商店 v1 无图片解码面）。列表在简介下渲染一行小字（版本·
  发布者·体积 KB·权限）；解析后串口打 `[STORE] meta ...`。
- 目录地址：编译内缺省为 **`http://192.168.101.18:8123/catalog.txt`**
  （备用机 alexos-host 托管，用户 2026-11-22 拍板、暂定）；
  数据卷根放 `/STORE.CFG`（内容为一个 `http://` URL）即覆盖
  缺省——换托管/测试都走它。开机首次加载必打二者之一的串口
  行：`[STORE] catalog url (default): ...` 或
  `[STORE] catalog url from /STORE.CFG: ...`。
- **备用机发布流程**（托管在 alexos-host 时）：把包传到备用机
  后执行其上的发布脚本（SSH 直管，幂等：同名重跑是更新不是
  重复行）：

```sh
# 在备用机 ~/alexos-store/ 下：
./publish.sh <file> <NAME> <Title> <Description> [version] [publisher] [caps] [shot-url]
```

脚本把文件拷进 `packages/`、现场算 sha256 与 size、可选字段按
位追加为 kv，URL 固定指
`http://192.168.101.18:8123/packages/<file>`；NAME 须
`[a-z0-9_-]{1,19}`、各字段不得含 `|`。服务为只读静态 HTTP
（`alexos-store.service`，:8123）。
- 给目录行补签可用 `tools/sign_catalog.py`（与 alexos-pack
  `--sign` 同原语，输出规范序并保留 kv 字段）。

## 11. 注册表与卸载（API §7）

注册表是权威枚举源：桌面图标与 ush `apps` 都走它，不再有写死
清单。枚举序固定：[0..6] 内置应用（terminal/usershell/files/
system/browser/store/settings，`builtin=1` 不可注销），其后为
磁盘应用（上限 12 个，即 APPREG_MAX=19）。

- **manifest**：`/APPS/<name>/MANIFEST.TXT`，`key=value` 行，
  `#` 注释，容忍 CRLF。键：
  - `name`（必填）：`[A-Za-z0-9-_]{1,23}`，必须与目录名大小写
    不敏感相等；
  - `entry`（必填）：相对应用目录或绝对路径，扫描时必须存在
    且非目录，否则拒绝登记；
  - `title`：缺省 = name；`icon`：1–2 字符字形，缺省取 title
    首字符；
  - `version` / `category`：自由文本，category 缺省 `misc`；
  - `loader`：缺省 `native`；`lx` 同为可登记值（L1 起）——
    登记后启动器（桌面图标 / ush `run` / 商店）按 loader 分
    发：native 走原生 spawn、lx 走 Linux 启动路径
    （`process_spawn_linux` 家族）；其他值报 `bad loader`
    响亮拒绝；
  - `caps`：能力声明（逗号分隔），仅登记/展示，v1 不执法；
  - 未知键：忽略并串口注记。
- 校验失败串口报 `[APPREG] reject <dir>: <reason>`；无 manifest
  的目录报 `skip <dir>: no manifest`；每次扫描报
  `scan total=<n> disk=<n>` 与逐个 `registered <name>
  entry=<path>`。删 manifest 即注销（下次扫描报
  `dropped <name>`）。
- **写入点**：商店安装成功（裸 ELF 路代写 manifest 并重扫）；
  pkg install/remove 成功后重扫（包内自带 manifest 即自登记、
  卸包即注销）；ush `appreg scan` 手动重扫。
- **卸载口径**：
  - `pkg remove <name>`：先删 `.list` 清单文件，再枚举应用目录
    把**运行时自建文件一并删除**并删目录本身（串口行
    `removed <name> files=<n> extra=<m>`）。口径：**仅顶层
    文件**——运行时在子目录里建的文件仍会残留（与
    `appreg remove` 同口径）。卸载即卸干净，应用数据的备份
    是应用自己的事。
  - `appreg remove <name>`：删应用目录内全部文件 + 目录外
    payload 入口文件；内置应用拒绝。
- **关窗命令**：ush `gui close <app>` 按注册名或内置 WM key
  关窗——磁盘应用逐窗口走标题栏关闭盒同款语义（已切扩展事件
  模式的窗口收 type 5 close-request，否则强关），结果在屏幕
  与串口双通道明示（`closed <name>` / `close sent to <name>` /
  `is not open` / `no such app: <name>`）。

## 12. 上限速查

| 资源 | 上限 | 出处 |
|---|---|---|
| 进程总数 | 48 | MAXPROCS |
| 每进程 fd | 1024（文件与 socket 共用一表） | API §1 |
| 用户窗口 | 8（句柄 9–16，全系统共享） | API §3.3 |
| 每进程线程 | 16（含主线程）；系统线程记账 64 槽 | API §3.7 |
| mmap 记录 | 64/进程；单次映射 ≤128 MiB；arena 224 MiB | API §3.5 |
| 网络槽 | TCP 8、UDP 4（原生/LX/浏览器三方共享） | API §3.6 |
| 管道 | 32（全系统共享） | API §3.2 |
| .so/进程 | 约 8–12（映射注册表 64 槽量级共用） | API §3.8 |
| .apkg | 整包 ≤16 MiB、文件 ≤128 | API §8 |
| 商店目录 | ≤12 应用、≤8 KiB、NAME ≤19 字符 | API §8.1 |
| 磁盘应用 | ≤12（注册表总 19 = 7 内置 + 12） | API §7 |
| manifest name | ≤23 字符 | API §7 |
| 路径字符串 | 127 字节（ABI）；包内客机路径 ≤159 字符 | API §1、§8 |
| http_get | 正文 cap ≤16384、URL ≤255 字节 | API §3.4 |

## 13. 选型：静态 vs 动态（FAQ）

- **静态（ET_EXEC）**：单文件、无运行时依赖、不需要
  `/LDALEXOS.ELF` 在场。适合小工具、无插件需求、想“拷过去就
  能跑”的程序。代价：用不了 dlopen 家族（调用返回 NULL +
  dlerror 点名）；每个程序自带一份 libalexos。
- **动态（ET_DYN + ld-alexos）**：能 dlopen 插件、多个应用可
  各自映射同一 `.so`、主程序体积小。代价：目标卷必须有
  `/LDALEXOS.ELF`（新卷 `mkbin`、装机盘由安装流程提供），
  缺失时 spawn 回 -20；受 §8 的链接器边界约束（急切绑定、
  重定位五种、无 TLS、dlclose 不解映射、FINI 不跑）。
- **共享库（-shared）**：给动态程序当 DT_NEEDED 依赖或 dlopen
  插件。SONAME 用大写名；插件（dlopen）与依赖（DT_NEEDED）
  走同一搜索序，应用目录优先——把插件随包放在应用目录里最
  省心（showcase 即此式）。
- 字体：Latin 小字用 `gui_text` 足够；要中文/多字号用
  `gui_text2`；要像素级自控就把字形光栅进画布。三者可混用，
  注意即时模式绘制不跨重绘存活（§7）。

## 14. 故障排查

先看串口：几乎所有失败都在串口留了点名行。下表按证据索引：

| 现象 / 串口证据 | 原因 | 解法 |
|---|---|---|
| 启动无反应，`[APPREG] launch <name> tid=FFFFFFEC`（spawn 回 -20） | 数据卷缺 `/LDALEXOS.ELF`，动态程序无解释器 | 客机执行一次 `mkbin`；装机盘确认安装流程已落盘系统二进制 |
| `ld-alexos: <对象>: <原因>` 后进程以 127 退出 | 缺 .so / 未定义符号 / 不支持的重定位（COPY/IRELATIVE/TLS）/ .so 带 PT_TLS | 按点名补库或改代码；检查搜索序（应用目录 → RUNPATH → /LIB）；.so 去掉 TLS |
| `[PKG] FAIL ed25519 signature mismatch - package refused` | 包字节与签名不符（篡改或签错包） | 重新打包并 `--sign`；确认 INDEX/目录行 sig 与包同批产出 |
| `unsigned package refused by signature policy` / `[STORE] refused unsigned <name>` | sigpol=1 且条目未签名 | 给包/目录行补签名，或把 `/SYS.CFG` 的 sigpol 改回 0（知悉风险后） |
| 商店装 .apkg 报 `package has no app manifest` | 包内无 `/APPS/<seg>/MANIFEST.TXT`（数据类包） | 补 manifest，或改走 pkg 通道安装 |
| `[APPREG] reject <dir>: bad loader` | manifest 的 `loader` 不是 native/lx | 改为 `native` 或 `lx`（见 §16） |
| lx 应用点了没窗 / 立刻退出 | Seat PRESENT 规则不过（尺寸/格式/stride）或 memfd 不是经 memfd_create 建的 | 按 alexos-seat.h 冻结注记逐项对；先看应用自己的 stdout 标记 |
| `[APPREG] reject ...`（name/entry 类） | name 与目录名不一致、entry 缺失或指向目录 | 按 §11 规则修 manifest |
| `ax_thread_create` 回 -11 | 已达 16 线程/进程或系统 64 槽满 | join 回收已退线程；减少并发线程 |
| futex WAIT 立刻回 -11 | 入口时字 ≠ val（正常竞态，不是错误） | 按契约写「比较→WAIT→重比较」循环 |
| futex WAIT 回 -110 | 等待超时 | 预期路径，按业务处理 |
| `ax_mmap` 回 -1 | 64 条映射记录满、或单次 >128 MiB | munmap 回收、分块映射；注意 split 也占记录 |
| 只读页写入后进程消失（退出码 1000+向量） | mprotect 只读页被写，保护故障杀进程 | 写前 mprotect 改回可写；这是冻结语义不是崩溃 |
| `ax_sock_socket` 回 -1 | TCP 8 / UDP 4 共享槽耗尽（三方共用） | 关闲置 socket；注意浏览器/LX 也在用槽 |
| read 在 socket 上回 0 | 分片超时无数据（**不是 EOF**） | 循环重试（read_full 式）；回 -1 才是对端关闭/错误 |
| `ax_gui_open` 回 -1 | 8 个用户窗口槽已满 | 关掉不用的窗口（`gui close <app>`） |
| `gui_text` 中文不显示 | 位图字体仅 Latin | 改用 `gui_text2`（UTF-8/TTF） |
| 键盘事件收不到 | 窗口未切扩展模式、或不是活动窗口 | 先调一次 `ax_gui_event_wait`(84) 切入扩展模式；确认窗口活动 |
| 窗口重绘后自绘内容消失 | 即时模式绘制不跨重绘存活 | 持久内容写画布（80–82），或在 expose 后重发即时绘制 |
| `.so` 内调 dlopen 失败 | 宿主 exe 未用 SDK crt0（服务表无保存） | 宿主 exe 用 alexos-cc 构建 |
| 静态程序调 dlopen 回 NULL | 静态形态无链接器（设计如此） | 改动态形态构建 |
| alexos-cc 退出码 2 + 用法文本 | 未知选项/形态冲突/产物形态校验不过 | 按报错改命令；三形态选项不要混用 |
| alexos-pack 拒绝打包 | manifest/entry/上限/路径校验不过（报错点名） | 按 §9 清单逐项对 |
| FAT 卷上 create 大文件失败 | `fs_create_file` 整文件单 WAL 事务上限约 3 KB（平台已知） | 应用层用 open+write 覆写路径增量写（pkg/store 均此式）；不要反复整建大文件 |
| 商店目录不更新 | 缺省地址不可达时回退了 `/CATALOG.TXT` | 看串口 `catalog url` 行确认实际来源；检查 /STORE.CFG 与托管服务 |

## 15. 版本与兼容承诺

- API 1.0 内：已分配号编号与语义永久冻结，只增不改；实现与
  `API.md` 冲突时以文档为准、视为实现缺陷。
- 应用义务：启动先 `api_query` 探测特性位再用高号调用；未落地
  的号按未分配处理（回 -1）。
- 破坏性变更只会随 `ALEXOS_API_LEVEL` 升级并在新版文档明示
  迁移期；1.0 内不预见。
- LX（Linux 兼容层）的 Seat API 已在 L1 步单独定版冻结
  （ioctl 0xA100–0xA102、参数结构与语义，见 §16 与
  `lx/include/alexos-seat.h`）；`loader=lx` 自 L1 起为正式
  可登记值。Seat 冻结与原生 API 1.0 冻结相互独立、各自只增
  不改。

## 16. LX 应用（loader=lx，L1 起）

平台有第二种应用形态：**LX 应用**——一个 Linux 静态二进制
（musl），在系统的 Linux 兼容层（LX）里运行，但与原生应用
走同一条平台全程：同一份 manifest/注册表、同一个 .apkg 打
包与 pkg 安装、同一批启动器。区别只在 manifest 的一行：

```
loader=lx
```

- **登记与分发**：注册表照常自登记（`apps` 转储里
  `loader=lx`）；桌面图标、ush `run <路径或应用名>`、商店
  Run 三个启动器按 loader 分发——lx 走
  `process_spawn_linux` 家族（`run` 为阻塞式并回显退出码，
  串口行 `[APPREG] run-lx <name> rc=<rc> code=<code>`），
  native 走原生 spawn，互不影响。
- **构建（LX SDK，`tools/sdk/lx/`）**：

  ```sh
  tools/sdk/lx/alexos-lx-cc -o MYAPP.ELF myapp.c   # 冻结配方
  tools/sdk/alexos-pack <应用目录> --repo <仓库目录>
  ```

  `alexos-lx-cc` 是冻结配方包装：`musl-gcc -static -O2`——
  lx 包只带单个自包含二进制（客机应用模型没有逐应用动态
  链接器），`-static` 不可去掉；其余参数透传（用 pthread
  自加 `-lpthread`）。SDK 头文件目录自动进 include 路径。
  打包口径与原生完全一致（§9），`loader=lx` 合法、其余值
  拒绝。
- **Seat API（已冻结）**：LX 进程上桌面开窗走 Seat API，
  头文件 `tools/sdk/lx/include/alexos-seat.h`——ioctl
  0xA100 PRESENT / 0xA101 REFRESH / 0xA102 POLL（作用于
  memfd fd）、参数结构（present 64B、poll 80B）、键码空间
  与全部语义在 L1 定版冻结（API.md §9 同步登记），只增不
  改。要点：每进程一个呈现面（再 PRESENT 先关旧窗）；POLL
  自带输入泵、主循环里轮询；v1 只投按键**按下**事件；窗被
  WM 关闭后 POLL/REFRESH 回 EINVAL——这是「窗口已消失、请
  退出」的正典信号。
- **示例**：`tools/sdk/lx/examples/lxseat/`——Seat 开窗 +
  动画刷新 + 点击/按键/关窗全程的最小 GUI 例，验收 harness
  为 `qemu_l1_lx_test.py`。现成上架例：uutils（coreutils
  0.13.0 多合一二进制）以 lx 包发布，`run uutils echo ...`
  式以 argv[1] 选 applet。注意多合一（multicall）二进制按
  argv[0] 文件名分发且大小写敏感：包内文件须用其本名小写
  原名（`uutils`、无扩展名），写成 `UUTILS.ELF` 会被它当成
  未知程序名拒绝（API.md §9 有定案注记）。
- **诚实边界**：lx 应用的能力声明（caps）同样仅登记不执法
  （§0 信任基线对两种形态一致）；Seat v1 无按键释放事件、
  无滚轮事件；LX 进程的 stdout 即系统控制台（串口镜像），
  适合打标记日志，不适合大量输出。
