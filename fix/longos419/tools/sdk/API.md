# Alex OS 原生 ABI 参考 — API 1.0（冻结版）

> 〔定版副本〕本文件为 API 1.0 参考的定版副本（N11，2026-11-22），随 SDK 交付；原件保留于 `dev-platform-v1/alexos-api-1.0.md`。N11 一致性复核的注记以「〔N11 注〕」标出，均为指向后续章节的口径更新，冻结语义本身不变。

- 冻结日期：2026-11-21（开发者平台 v1 · N1 步）
- 适用系统：Alex OS 6.9（`LONGOS_VERSION`），`ALEXOS_API_LEVEL = 1`
- 实现溯源：`src/process.c` 的 `syscall_dispatch`（原生分发段）与 `src/version.h`。本文每条语义均与该源码逐项对拍；实现与本文冲突时以本文为准并视为实现缺陷（冻结承诺）。

## 1. 调用约定

- 入口：`int 0x80`。调用号在 `rax`；参数依次在 **rcx、rdx、rsi**（个别调用用到 r8，逐条注明）；返回值在 `rax`。
- 这不是 SysV 序（参数不是 rdi/rsi/rdx），SDK 包装层（N7 的 libalexos）负责屏蔽此差异。
- 错误约定：失败一律返回 `(u64)-1`，无 errno 细分。例外逐条注明（`wait` 未结束返回 -2；`gui_event` 无事件返回 -1 且出参清零语义见条目）。
- 指针参数：内核逐条校验用户地址范围（`user_mem_ok` / `user_range_ok` / `copy_user_str`）；字符串参数上限逐条注明，超限返回 -1。
- 路径参数：相对路径按调用进程的 cwd 解析（`resolve_into`）；路径字符串上限 127 字节。
- 进程模型（API 1.0 时点）：每进程单线程〔N11 注：此为 N1 冻结时点表述；N5 落地后每进程可多线程（上限与语义见 §3.7），本行仅作沿革〕；进程表上限 MAXPROCS=48；每进程 fd 表（ep 表）1024 项，原生 `read`/`write`/`close`/`lseek`/`fstat` 的 fd 上限已由 N3 统一放宽至与 fd 表容量一致（0–1023，缺口 G11 已销账）；socket fd 与文件 fd 共用同一张 fd 表，口径相同。
- 时间单位：1 tick = 10 ms（`ticks`、`sleep`、`sysinfo.uptime` 均以 tick 计）。

## 2. 版本查询

### 28 api_query — `rcx` = 查询类型

| 类型 | 返回 |
|---|---|
| 0 | `(ALEXOS_API_LEVEL << 32) \| 特性位掩码`（u64） |
| 其他 | -1 |

特性位（由落地步逐个点亮，点亮只增不减）：

| bit | 能力 | 落地步 |
|---|---|---|
| 0 | 内存（mmap/munmap/mprotect） | N2 |
| 1 | 网络 socket | N3 |
| 2 | 像素画布 | N4 |
| 3 | 线程与同步 | N5 |
| 4 | 动态链接 | N6 |

点亮进度：bit0 已由 N2 点亮（2026-11-21，EFI 40e1de59）；bit1 已由 N3 点亮（2026-11-21，EFI deeea045，api_query 实测 bits=0x3）；bit2 已由 N4 点亮（2026-11-21，EFI f8ac7ca0，api_query 实测 bits=0x7）；bit3 已由 N5 点亮（2026-11-22，EFI 5f1c9828，实测 bits=0xf）；bit4 已由 N6 点亮（2026-11-22，实测 bits=0x1f，见 §3.8）。应用应以 api_query 探测能力，不要假定高号调用必然存在：未落地的号按未分配号处理（返回 -1）。

## 3. 现有调用全表（39 个，编号与语义冻结）

### 3.1 进程与基础

| 号 | 名 | 参数 | 返回 | 备注 |
|---|---|---|---|---|
| 0 | exit | rcx=退出码 | 不返回 | 关闭本进程全部 fd 后退出 |
| 1 | write | rcx=fd，rdx=buf，rsi=len | 写入字节数或 -1 | fd 种类：TTY（控制台，返回 len）/ VFS 文件 / PIPE_W / SOCKET（TCP 流发送、已 connect 的 UDP 发往对端，见 §3.6）；fd 须 0–1023 |
| 2 | read_key | — | 按下键的 ASCII，无键返回 0 | 非阻塞；忽略抬起事件 |
| 3 | ticks | — | 调度 tick 计数 | 1 tick = 10 ms |
| 7 | getpid | — | 本进程 tid | |
| 8 | sleep | rcx=ticks | 0 | 睡眠指定 tick 数 |
| 9 | yield | — | 0 | 让出 CPU |
| 10 | spawn | rdx=path，rsi=args 字符串 | 子进程 tid 或 -1 | 子进程继承父 cwd |
| 11 | wait | rcx=tid | 退出码；-2 = 仍在运行；-1 = 无此进程/已回收 | 非阻塞回收 |
| 19 | kill | rcx=tid，rdx=sig | 0 或 -1 | sig=0 仅探测存活；sig=9/15 终止（退出码 128+sig）；其余 sig 返回 -1；杀自身立即生效 |
| 20 | uname | rdx=buf（160 B） | 0 | 5 个字符串 × 32 B：sysname="Alex OS"、nodename="alexos"、release="6.9"、version="Alex OS 6.9 graphical"、machine="x86_64" |
| 21 | time | rdx=out{ u32 年,月,日,时,分,秒 }（24 B） | 0 | RTC 墙钟 |
| 22 | sysinfo | rdx=out{ u64 总内存 B, u64 空闲 B, u64 uptime(tick), u64 进程数 }（32 B） | 0 | |
| 26 | getrandom | rdx=buf，rsi=len（任意长度，内部分块） | len 或 -1 | 内核 HMAC-DRBG CSPRNG（P7 长尾步与 LX 318 共用；旧 xorshift 私有发生器与 4096 上限已删） |
| 33 | procinfo | rcx=index，rdx=out{ u32 tid, u32 state, char name[12], u64 switches }（32 B） | 0 或 -1（index 越界） | 按 index 枚举存活线程 |

### 3.2 文件

flags 约定（open）：仅 `flags & 0x643` 生效（访问模式 + CREAT/TRUNC/APPEND），其余位被掩掉；新建文件 mode 0644。

| 号 | 名 | 参数 | 返回 | 备注 |
|---|---|---|---|---|
| 4 | open | rdx=path，rsi=flags | fd 或 -1 | 见上 flags 约定 |
| 5 | read | rcx=fd，rdx=buf，rsi=len | 读到字节数或 -1 | fd 种类：KBD（键盘 ASCII）/ VFS / PIPE_R / SOCKET（见 §3.6 的内部超时口径）；fd 须 0–1023 |
| 6 | close | rcx=fd | 0 或 -1 | fd 须 0–1023 且已打开；socket fd 关闭即释放其网络槽位（见 §3.6） |
| 12 | stat | rdx=path，rsi=out{ u64 size, u64 is_dir, u64 mode }（24 B） | 0 或 -1 | |
| 13 | mkdir | rdx=path | 0 或负值 | mode 0755 |
| 14 | unlink | rdx=path | 0 或负值 | 与 15 共用 vfs_unlink 实现（现行实现事实，冻结） |
| 15 | rmdir | rdx=path | 0 或负值 | 同 14 |
| 16 | rename | rdx=旧路径，rsi=新路径 | 0 或负值 | |
| 17 | chdir | rdx=path | 0 或 -1 | 目标须存在且为目录 |
| 18 | getcwd | rdx=buf，rsi=len | 路径长度（不含 NUL）或 -1 | 缓冲不足返回 -1 |
| 23 | getdents | rcx=index，rdx=path，rsi=out{ char name[64], u64 size, u64 is_dir }（80 B） | 0 或 -1（无此 index 条目） | 按 index 逐项枚举目录 |
| 24 | lseek | rcx=fd，rdx=偏移，rsi=whence | 新偏移或 -1 | 仅 VFS fd；fd 须 0–1023 |
| 25 | chmod | rdx=path，rsi=mode | 0 或负值 | |
| 27 | fstat | rcx=fd，rsi=out{ u64 size, u64 is_dir, u64 mode }（24 B） | 0 或 -1 | 仅 VFS fd；fd 须 0–1023 |
| 30 | pipe | rdx=out{ i32 读端 fd, i32 写端 fd }（8 B） | 0 或 -1 | 管道池共 32 个（全系统共享） |
| 31 | spawn2 | rdx=path，rsi=args，rcx=标准 fd 打包 | 子进程 tid 或 -1 | rcx 每字节描述一个标准 fd：值 = (fd+1)，0 = 默认；字节序为 fd0,fd1,fd2… |
| 32 | dup2 | rcx=旧 fd，rdx=新 fd | 新 fd 或 -1 | 旧/新 fd 均须 0–10 |
| 34 | spawn3 | 同 spawn2，另 r8=env 块指针 | 子进程 tid 或 -1 | env 块为单个字符串（≤1023 B），格式同 spawn 的 args 约定 |

已知文件缺口（不属冻结语义，列入待补清单）：无 truncate、无 fsync（见 eval-native G12，v1 不立项；SDK 可用 CREAT|TRUNC 绕 truncate）。

### 3.3 图形

窗口模型：用户窗口槽共 **8 个**（句柄 9–16，全系统共享；API 1.0 时点为 2 个，N4 扩容，2026-11-21，EFI f8ac7ca0）；`gui_open` 的 w 钳制 120–1000、h 钳制 80–560，位置钳制在屏幕内且 y ≥ 28（顶栏）。内容区在标题栏（24 px）之下。句柄同时是窗口槽号，LX 呈现路径与原生共用同一组槽。

| 号 | 名 | 参数 | 返回 | 备注 |
|---|---|---|---|---|
| 40 | gui_open | rdx=req{ char title[28], u32 x, u32 y, u32 w, u32 h }（48 B） | 窗口句柄或 -1 | 钳制规则见上 |
| 41 | gui_rect | rcx=win，rdx=req{ i32 x, i32 y, i32 w, i32 h, u32 color }（20 B） | 0 或 -1 | 坐标相对内容区；自动裁剪；窗口最小化时丢弃并返回 0 |
| 42 | gui_text | rcx=win，rdx=req{ i32 x, i32 y, u32 color, char s[48] }（60 B） | 0 或 -1 | 内核 8 px 位图字体，仅 Latin；文本最长 47 字节且按窗口宽度截断 |
| 43 | gui_event | rcx=win，rdx=out{ u32 type, u32 x, u32 y }（12 B） | 事件 type 或 -1（无事件） | 非阻塞轮询；type：1=expose，2=click（API 1.0 仅此两型） |
| 44 | gui_close | rcx=win | 0 | 关闭本进程拥有的窗口 |
| 80 | gui_canvas_set | rcx=win，rdx=w，rsi=h | 0 或 -1 | 为窗口分配/更换画布（内核持有像素副本，见下「画布生命周期」）；w 须 1–1024、h 须 1–768，越界 -1；重复调用释放旧画布 |
| 81 | gui_canvas_write | rcx=win，rdx=req{ i32 x, i32 y, i32 w, i32 h }（16 B），rsi=像素指针（w×h 个 u32，行距=w） | 0 或 -1 | 拷入画布，按画布边界裁剪（x/y 可为负）；无画布 -1；单次 w×h ≤ 1024×768 |
| 82 | gui_canvas_show | rcx=win | 0 或 -1 | 请求重绘：合成时画布贴到内容区左上 (0,0) 起 cw×ch 区域 |
| 83 | gui_text2 | rcx=win，rdx=req{ i32 x, i32 y, i32 size, u32 color, char utf8[120] }（136 B） | 0 或 -1 | 真字体（fontm/ttf 向量面）：UTF-8、size 钳 6–64 px、含 CJK（无向量覆盖的字回退位图面缩放，同浏览器口径）；y 为行顶；最小化时丢弃并返回 0；字符串最长 119 字节 |
| 84 | gui_event_wait | rcx=win，rdx=out{ u32 type, u32 x, u32 y, u32 key }（16 B），rsi=timeout_ticks | type / 0（超时）/ -1 | 阻塞等待（全系统既有范式：轮询＋net_poll＋sleep 1 tick）；**首次调用把窗口切入扩展事件模式**（见下） |

事件类型（84 的 out.type；43 只回 1/2，语义不变）：

| type | 名 | x | y | key |
|---|---|---|---|---|
| 1 | expose | 0 | 0 | 0 |
| 2 | click（legacy 槽） | 内容区 x | 内容区 y | 0 |
| 3 | key | 按下=1，抬起=0 | 修饰键位（同输入层 modifiers） | 键码（keycode.h，如 K=0x0B） |
| 4 | mouse | 内容区 x | 内容区 y | 按钮位掩码（bit0 左、bit1 右、bit2 中） |
| 5 | close-request | 0 | 0 | 0 |

消费顺序：扩展事件环（每窗 16 项，满则丢弃新事件）→ legacy click 槽 → legacy expose 槽。type 4 在指针移动/按钮变化时产生，投递给指针下**最顶层**窗口的内容区；纯移动且按钮状态不变时与环尾同型事件合并（只保留最新位置），避免环被移动事件冲满。

扩展事件模式（每窗独立，首次调用 84 时切入，切入后不可退出）：

- 内容区按下不再置 legacy click 槽，改为排 type 4 事件；标题栏关闭钮不再直接关窗，改为排 type 5，应用自行决定（通常回以 gui_close）。
- 键盘按下**与抬起**排 type 3（输入层自 N4 起产生抬起事件：PS/2 break 码、USB HID 报告差分、virtio-input value=0）。
- 只用 43 的老应用永不切入：关闭钮直关、点击走 legacy 槽，行为与 API 1.0 完全一致。

键盘焦点口径：键盘事件只投递给**活动**用户窗口，且该窗口须已切入扩展模式、未最小化；被投递的事件不再进入全局键盘队列。桌面模态（锁屏 PIN、电源菜单、改名/表单弹窗）打开期间键盘先归桌面，窗口收不到。窗口未切扩展模式或不活动时，键盘照旧走全局队列——ush/shell 的 read_key、终端输入不受影响。

画布生命周期与共存：画布像素由内核持有（kmalloc 副本），归窗口所有。`gui_close`、标题栏关闭、进程退出（含被故障杀死）都自动释放；窗口最小化时画布保留，可继续 write，恢复显示后合成照旧。合成口径：每次窗口重绘，内容区先填底色再贴画布；41/42/83 的直接绘制是**即时模式**——下一次全量重绘会以底色＋画布覆盖整个内容区，直接绘制须在收到 expose 后按需重发（应用不得假定直接绘制跨重绘存活；要持久显示的内容请写进画布）。

字体并发注记：gui_text2 与浏览器渲染共用同一份 ttf 字形缓存与光栅 scratch（缓存项可被逐出回收，字形位图指针在逐出后悬空——N4 先证定案为**不安全**）。内核以叶子自旋锁（ttf_lock，IRQ 保存、锁内不睡眠）串行化两处字形消费点：浏览器 draw_text_run 与 gui_text2 全程。face_advance 等纯读路径不入锁。

事件投递注记（平台事实，非 ABI）：内核壳的 `run`/`lxrun` 是同步等待，等待期间壳线程的输入泵停转（LX 侧 SEAT_POLL 同此约束）。为此 gui_event_wait 的内核等待循环与 gui_event 的每次调用都会先自泵一轮输入管线（input_dev_gui_pump：设备侧 drain＋mouse_poll＋wm_poll，不含壳自身的命令处理）——应用不需要也不应该自己泵；只要它在 84 里等待或在 43 上轮询，鼠标/键盘/关窗事件就会送达。等待他方（如纯 sleep）期间事件照常在环/槽里排队，下一次 84/43 调用先泵后取。

### 3.4 网络

| 号 | 名 | 参数 | 返回 | 备注 |
|---|---|---|---|---|
| 45 | http_get | rcx=cap（≤16384），rdx=url（≤255 B），rsi=out buf | 正文
字节数或 -1 | 一次性 HTTP GET（明文），无持久连接/无 HTTPS（HTTPS 须走浏览器或后续步） |

注：原生与 LX（Linux 兼容层）是两套独立编号空间——Linux 的 28 号（madvise）与原生 28 号（api_query）互不相关，不要混用。

### 3.5 内存（N2 落地，2026-11-21；EFI 40e1de59 实证）

映射区（arena）：`[USER_BASE+32 MiB, USER_BASE+256 MiB)`——镜像在 USER_BASE、栈顶在 +16 MiB，arena 与两者不交。每进程至多 **64 个活映射记录**（mprotect/munmap 的 split 也占记录），满则 mmap 回 -1。

| 号 | 名 | 参数 | 返回 | 语义 |
|---|---|---|---|---|
| 46 | mmap | rcx=hint（**忽略**），rdx=len，rsi=prot | 实际地址或 -1 | 仅**匿名私有**映射，**急切映射**：返回前帧已分配、页表已建、内容全零（不走缺页懒物化）。len 按页向上取整；len=0 或 >128 MiB 回 -1；物理内存不足回 -1（预检含页表帧余量）。VA 由内核选：先 first-fit 复用 munmap 释放的区间（邻接合并），否则 bump 前进 |
| 47 | munmap | rcx=addr（须页对齐），rdx=len | 0 或 -1 | 支持**任意页对齐子区间**：相交记录被 trim/split，区间内的页当场解映射并归还帧。范围须与至少一个记录相交，否则 -1；范围越过已分配前沿的部分被截断（其上不可能有映射）。addr 未对齐、len=0、addr 低于 arena 回 -1 |
| 48 | mprotect | rcx=addr（须页对齐），rdx=len，rsi=prot | 0 或 -1 | 范围内**每一页都必须落在某个 mmap 记录内**，否则 -1 且不改任何页。记录在区间边界自动 split，prot 按页经 PTE 落地 |

prot 位（Linux 值）：

- `1 PROT_READ`：隐含恒有——x86 用户页可读不可禁，此位仅作占位。
- `2 PROT_WRITE`：由 PTE 的 RW 位强制。只读页写入触发保护故障，语义同全系统用户故障：**进程被杀（退出码 1000+向量）、内核与桌面存活**。
- `4 PROT_EXEC`：接受但不强制——本内核用户 PTE 不带 NX，映射恒可执行。
- `0 PROT_NONE`：页不可达（PTE 清 present 并以内部 marker 保留帧）；改回非 0 时原样恢复，**内容不丢**。

生命周期：映射帧登记在进程帧注册表内；进程退出（含被故障杀死）时由既有 teardown 全部归还，**未 munmap 不泄漏**（N2 探针 t5 实证：30 次「spawn 子进程 mmap 8 MiB 后不 munmap 直接退出」，PMM 空闲字节 free0=free1=758,960,128，零漂移）。

v1 限制：无文件映射、无 MAP_SHARED、无 brk；hint 不生效（地址永远内核选）；释放区间表满（64 项）时该段 VA 泄漏到进程退出（帧仍当场归还）。

### 3.6 网络 socket（N3 落地，2026-11-21；EFI deeea045 实证）

fd 口径：socket fd 与文件 fd 共用进程 fd 表（1024 项），以端点类型标记区分；`read`/`write`/`close` 对 socket fd 走 socket 分支，不占新号。**所有超时参数一律以 tick 计（1 tick = 10 ms）**，与全系统等待范式一致（不是毫秒）。

| 号 | 名 | 参数 | 返回 | 语义 |
|---|---|---|---|---|
| 60 | sock_socket | rcx=kind（1=TCP，2=UDP） | fd 或 -1 | 先占网络槽位再分配 fd，任一步失败全回滚 |
| 61 | sock_connect | rcx=fd，rdx=ip（网络序 u32），rsi=port | 0 或 -1 | TCP：阻塞至连接完成或失败；UDP：仅登记对端（无握手），其后 write/read 走该对端 |
| 62 | sock_bind | rcx=fd，rdx=port | 0 或 -1 | 绑定本地端口（监听/接收前） |
| 63 | sock_listen | rcx=fd | 0 或 -1 | 仅 TCP；其后 sock_accept 可取连接 |
| 64 | sock_accept | rcx=fd，rdx=timeout_ticks | 新 fd 或 -1 | timeout=0 为单次轮询（无连接立即 -1）；>0 阻塞等待至超时 |
| 65 | sock_sendto | rcx=fd，rdx=ip，rsi=req{ u32 port; u32 pad; u64 buf; u64 len }（24 B） | 发送字节数或 -1 | len ≤ 65536；TCP 忽略 ip/port（流上发送）；UDP 按 ip/port 投递一包 |
| 66 | sock_recvfrom | rcx=fd，rdx=blk{ u64 buf; u64 cap; u64 timeout_ticks; u64 out }（32 B） | 字节数 / 0 / -1 | TCP：字节流，收到数据回长度，预算内无数据回 0，对端关闭/错误回 -1；UDP：一包回长度，超时回 0。out 非空时写回 { u32 src_ip; u32 src_port } |
| 67 | dns_resolve | rcx=name（NUL 结尾，≤128 B），rdx=out（u32） | 0 或 -1 | 经系统 DNS 服务器（ush `dns` 配置）解析 A 记录；负结果由网络层缓存 30 s |
| 68 | poll | rcx=items，rdx=n（≤32），rsi=timeout_ticks | 就绪 fd 数 / 0 / -1 | 每项 16 B { i32 fd; i32 events; i32 revents; i32 pad }；事件位 1=可读、4=可写（连接完成即可写）；回填 revents，超时无就绪回 0。文件 fd 的可读口径按现成能力（如键盘/TTY），socket fd 完整支持 |

read/write/close 的 socket 口径：write = 向对端发送（TCP 流 / 已 connect 的 UDP）；read = 接收，内核内部以 ≤300 tick 分片等待，单次 read 在分片超时无数据时回 0（不是 EOF——调用方应循环重试，探针 read_full 即此口径）；close 立即释放网络槽位，fd 号可随即复用。进程退出时全部 socket fd 由 fd 表统一回收（ep_release），不泄漏槽位。

**共享槽位约束（v1 已知）**：网络层 TCP 槽共 8 个（槽 0 为旧式同步连接保留，1–7 由原生、LX、浏览器三方共享），UDP 槽共 4 个（三方共享）。槽位耗尽时 sock_socket 回 -1；N3 验收（含 LX/浏览器网络回归 o182）未撞上耗尽，此约束留待后续步评估扩容。

平台事实（实现注记，非 ABI）：原生阻塞等待运行在每进程私有 syscall 栈（nv_kstack）上，socket 调用内的 park/唤醒不依赖共享 RSP0 栈的返回链；TCP 读路径按 ≤300 tick 分片重入网络层，全局网络锁单次持有时长不超 LX 时代不变式（长 recvfrom 不会饿死其他连接）。

### 3.7 线程与同步（N5 落地，2026-11-21；探针 thrq 全套实证）

同一进程的全部线程共享一份地址空间（页表）、fd 表与窗口集；每线程有独立的寄存器上下文、用户栈、TLS（fs 基址）与内核 syscall 栈。**每进程至多 16 个线程（含主线程）**；系统级另有 64 槽的线程记账上限，先到先得。时间口径：本节的 timeout 一律以 **tick** 计（1 tick = 10 ms），与全系统等待范式一致。

| 号 | 名 | 参数 | 返回 | 语义 |
|---|---|---|---|---|
| 50 | thread_create | rcx=fn，rdx=stack_top，rsi=arg，r8=tls_ptr | 线程句柄（tid）或负码 | 在当前进程内建新线程：入口帧从零构造，rip=fn、rdi=arg（SysV 首参）、rsp=stack_top（16 对齐由内核取整）、rax=0；tls_ptr 成为新线程的初始 fs 基址。stack_top=0 时内核在 mmap arena 内急切映射 **1 MiB** 用户栈（记账在线程槽内、不进 mmap 记录，用户 munmap 动不了它），join 回收或进程退出时逆向释放；非 0 时栈内存由调用方自备、自负生命周期。返回码：**-11**=线程表满或已达 16 线程/进程软上限；**-12**=内存/建帧失败；**-1**=fn 为空或 fn/stack_top 不在用户区 |
| 51 | thread_exit | rcx=code | 不返回 | **被建线程**调：只退本线程——退出码记入线程槽供 join 收取，**不碰任何 per-proc 资源**（fd、窗口、映射全不动，兄弟线程与主线程照常运行）。**主线程**调 thread_exit 等同进程退出（同下条 case 0 口径） |
| 52 | thread_join | rcx=句柄，rdx=out_code（可为 0） | 0 或 -1 | 阻塞至目标线程退出，然后**回收**它（调度槽、syscall 栈、内核分配的用户栈一并释放）并把其 thread_exit 退出码写入 *out_code。句柄无效、已回收、被他人 join 抢占、自 join、**join 主线程**均回 -1。v1 无 join 超时：**目标线程永不退出，join 就一直等下去**（应用须自保证目标会退） |
| 53 | futex | rcx=uaddr，rdx=op，rsi=req{ u32 val; u32 pad; u64 timeout_ticks; u64 nwake }（24 B） | 见右 | op 0=WAIT，op 1=WAKE。WAIT：入口时 *uaddr≠val 立回 **-11**；否则登记等待，*uaddr 变化、被 WAKE 释放、或 deadline 到达（回 **-110**）时返回 0/-110。timeout_ticks=(u64)-1 为无限等，0 为只查一次（字未变回 0）。WAKE：唤醒至多 nwake 个等待者，**回真实唤醒数**（无等待者回 0）。与 LX futex 共用同一张系统表（按字物理地址键） |
| 54 | set_tls | rcx=ptr | 0 或 -1 | 设**当前线程**的 fs 基址（记入线程槽、切换恢复、并立即生效）；无线程槽的上下文回 -1。线程私有数据的访问由应用自备（如 `mov %fs:0`） |
| 56 | clock_ms | — | u64 毫秒 | 单调时钟：内核 tick 计数 ×10（tick 计数只进不退）。适合超时与间隔测量；不是墙钟（无 epoch 语义） |

55 留空未分配。

**fn 约定（重要）**：thread_create 的入口 fn **不得 return**——入口帧没有返回地址，return 即故障。线程必须以 thread_exit(51) 结束。fn 的 arg 是未经解释的 u64（指针/小整数均可）。

**futex 契约**：等待**允许虚假唤醒**（含表满、check-once 等情形），**字（word）是唯一真相**：等待方必须把「比较字 → WAIT → 重比较」写成循环，不得假设 WAIT 返回 0 即条件成立；唤醒方必须**先改字、再 WAKE**（次序反了会丢唤醒）。WAIT 入口的字≠val 检查与 WAKE 的真实计数是硬语义（-11/-110/计数不虚构）。原生 futex 无信号中断（无 EINTR 返回码）。

**退出与故障口径**：
- 任一线程调 case 0（exit）＝**进程退出**：内核先杀同进程其余线程（无论其正 park 在 futex/睡眠/网络等待），再释放全部 per-proc 资源；父进程以 case 11 收到的就是该退出码。
- **join 与 case 11 的分工**：case 11 收的是**子进程的主线程**（进程级、非阻塞轮询）；thread_join 收的是**同进程的被建线程**（线程级、阻塞）。主线程只能由父进程 case 11 收，join 主线程回 -1。
- 任一线程的用户态故障（空指针、保护错等）＝**整进程被杀**，退出码 1000+向量，父进程经 case 11 收到；内核与桌面存活（与 §3.5 的故障口径一致，N5 起对多线程进程同样成立——处置粒度经 D7 探针定界后冻结为进程级）。
- 未被 join 的已退线程由进程 teardown 统一兜底回收，不泄漏（探针实证：预热后 200 次 create/join 循环 PMM 空闲字节前后相等、连建至软上限回 -11、回收后可再建）。

v1 限制：无线程优先级/亲和设置；无 detach（未 join 者等进程退出兜底）；内核分配的 1 MiB 栈**无 guard 页**，栈溢出会踩相邻映射（应用自备栈时同理）；futex 无 priority-inheritance、无跨进程共享字（键按物理地址，同进程内使用）。

### 3.8 动态链接（N6 落地，2026-11-22；探针 dynq/n6-2/n6-3 实证）

**无新 syscall 号**（69–79 继续留空）：能力由三件套构成——内核加载器放行、auxv 交接、SDK 用户态链接器 `ld-alexos`（随系统以 `/LDALEXOS.ELF` 落盘）。

**程序形态**：原生动态程序 = ET_DYN（PIE）+ PT_INTERP 写死 `/LDALEXOS.ELF`；ET_DYN 无 PT_INTERP、ET_EXEC 带 PT_INTERP 均被 spawn 拒绝（负码）。静态 ET_EXEC 程序行为逐字节不变（入口 r8 恒 0、无 auxv）。

**auxv 交接**（仅动态 spawn）：入口 rsp 指向 auxv 数组（同时保留 argc/argv 寄存器口径，r8 = auxv 基址）；条目：AT_PHDR(3)/AT_PHENT(4)/AT_PHNUM(5)/AT_PAGESZ(6)/AT_BASE(7)/AT_ENTRY(9)/AT_RANDOM(25，指向栈上 16 字节)/AT_EXECFN(31)/AT_NULL(0)。解释器映射在主程序基址 +128MiB（二者跨度均不得越 USER_BASE+256MiB 栈底线）；解释器占用区由哨兵记录保护：应用 mmap 不会落入、munmap/mprotect 触碰哨兵区返回 -1。

**ld-alexos 语义**：
- 依赖闭包按 DT_NEEDED 传递加载；搜索序：①主程序所在目录 ②依赖方 DT_RUNPATH（字面路径，不展开 $ORIGIN）③`/LIB`。
- 重定位仅支持 RELATIVE(8)/GLOB_DAT(6)/JUMP_SLOT(7)/64(1)/NONE(0)，**急切绑定**（无惰性 PLT）；COPY(5)/IRELATIVE(37)/TLS(16–23) 出现即响亮失败；.so 带 PT_TLS 同样拒绝。符号解析走 DT_HASH 线性扫描，作用域 = 加载序（主程序优先，--export-dynamic 语义恒开）。
- 初始化：依赖的 DT_INIT/DT_INIT_ARRAY 按逆加载序（依赖先于被依赖方、主程序最后）执行；**DT_FINI/FINI_ARRAY 不执行**（v1 已知限制）。
- 失败口径：缺库/未定义符号/不支持的重定位等一切加载失败，链接器在控制台点名（`ld-alexos: <对象>: <原因>: <细节>`）并以退出码 **127** 结束进程，不留僵尸；解释器文件本身缺失则 spawn 直接失败（负码）。
- 每进程映射对象上限与内核映射注册表共用（64 槽量级，.so 实用上限约 8–12 个/进程）。

**运行时服务（dlopen 家族）**：解释器交接时 r8 在应用入口被**服务表指针**替换（auxv 仅解释器可见）：表 = {dlopen, dlsym, dlclose, dlerror} 四个函数指针（顺序冻结）。语义：dlopen 按同一搜索序加载新对象（已加载的同名对象只增引用计数）、dlsym 句柄为 NULL 时全局查找、非 NULL 时在该句柄的依赖子树内查找、dlclose 只减引用计数**不解映射**（v1）、dlerror 返回最近一次错误串（读后清）。递归 dlopen 以深度计数近似检测、超限回 NULL。RTLD_* 标志参数 v1 忽略（恒急切+全局作用域）。

**SDK 配方（冻结）**：`--hash-style=sysv`、`-z max-page-size=4096`、`-mcmodel=small`；.so 用 `-shared -fPIC`；主程序 `-pie` + `--dynamic-linker /LDALEXOS.ELF` + `--export-dynamic`。

## 4. 预留号段（API 1.0 规划，未落地前调用返回 -1）

| 号段 | 规划 | 落地步 |
|---|---|---|
| 46 mmap / 47 munmap / 48 mprotect | 内存 | N2 **已落地，见 §3.5** |
| 50 thread_create / 51 thread_exit / 52 thread_join / 53 futex / 54 set_tls / 56 clock_ms | 线程与时间（55 留空） | N5 **已落地，见 §3.7** |
| 60 sock_socket / 61 sock_connect / 62 sock_bind / 63 sock_listen / 64 sock_accept / 65 sock_sendto / 66 sock_recvfrom / 67 dns_resolve / 68 poll | 网络 socket（另：read/write/close 在 N3 扩 socket fd 分支，不占新号） | N3 **已落地，见 §3.6** |
| 80 gui_canvas_set / 81 gui_canvas_write / 82 gui_canvas_show / 83 gui_text2 / 84 gui_event_wait | 图形扩展 | N4 **已落地，见 §3.3** |
| 动态链接 | 无新号：靠加载器放行 + auxv + SDK 链接器 | N6 **已落地，见 §3.8** |

留空不得占用：29、35–39、49、55、57–59、69–79、85 以上（截至 API 1.0）。新号只能从规划段或经新版 API 文档修订分配，禁止私自占用留空号。

## 5. 版本承诺

1. **只增不改**：已分配号的编号与语义永久冻结；修正实现缺陷使其符合本文不算破坏兼容。
2. **破坏性变更**：如不可避免，须升 `ALEXOS_API_LEVEL` 并在新版文档中明示迁移期与旧行为下线版本；API 1.0 内不预见此类变更。
3. **能力探测**：应用启动时应先调 api_query(28) 类型 0，按特性位决定功能降级，不得假定规划号已存在。
4. **LX Seat API**（ioctl 0xA100–0xA102）不在本冻结范围，等 L1 步按同样方式单独定版。

## 6. 信任基线（签名策略 sigpol 缺省口径，N1 定案）

源码依据：`src/desktop.c:155,261-262,303`（sigpol 由桌面持有、读 /SYS.CFG 的 `sigpol=` 键）、`src/store.c:225,231-238`（商店安装路径）、`src/pkg.c:155,179`（pkg 路径）。

- **缺省口径：放行未签名应用。** `sigpol` 静态初值为 0；/SYS.CFG 无 `sigpol=` 或值为 0 时，`wm_sig_required()` 为假。缺省镜像不带 `sigpol=1`。
- **商店目录条目**：
  - 带 `sig=`（Ed25519，对文件本体验签，公钥为内置 STORE_PUBKEY 或 /PUBKEY.HEX 覆盖）：验签失败**无条件拒绝**（与 sigpol 无关）。
  - 带 `sha=` 而无 sig：校验 SHA-256，不符拒绝；相符则按 sigpol 决定（见下行）。
  - 无 sig：sigpol=0 → 放行安装（有 sha 则先验 sha，都没有则无校验安装）；sigpol=1 → 拒绝（串口 `[STORE] refused unsigned`）。
- **pkg（.apkg）通道**：格式内**没有签名概念**——只验整包 sha256 与逐文件 sha256（pkg.c），不查 sigpol，未签名包恒可装。注意其 INDEX 内的 sha256 是自洽完整性（防损坏），不是来源真实性。〔N11 注：本条为 N9 补遗前的口径，已被 §8.1 取代——INDEX 新增可选第 7 字段 Ed25519 签名，pkg 与商店双通道统一验签与 sigpol 口径；现行行为以 §8.1 为准。〕
- **实测（2026-11-21，API 1.0 内核 EFI 4838a365）**：`tools/qemu_o24_test.py` 复跑 **PASS 16/16**——sigpol=1（跨断电持久）时未签名条目被拒、已签条目安装；sigpol=0 时未签名条目放行安装。与源码口径一致，缺省放行定案。
- **平台 v1 总口径**（承接评估信任基线）：v1 不做权限执法；应用在 manifest 声明 capabilities（network/filesystem/spawn），商店详情页展示，文档明示"当前为全环境权限"——不假装有沙箱。签名策略即本节口径，N9 合流时不变。

## 7. 应用注册表与 manifest（N8 落地，2026-11-22）

权威实现：`src/appreg.c/.h`（内存表 + /APPS 磁盘扫描）。桌面图标、ush 枚举一律走注册表，不再各持写死清单。枚举序固定：[0..6] 内置应用（静态表登记），其后为磁盘应用（按 /APPS 目录序）。

- **内置应用**：terminal / usershell / files / system / browser / store / settings，entry 为 `wm:<key>` 伪路径，builtin=1，不可注销；桌面图标字形仍为手绘，行为与 N8 前一致。
- **磁盘应用布局**：每应用一目录 `/APPS/<name>/MANIFEST.TXT`（描述文件）+ 入口文件。删 manifest 即注销（下次扫描报 `dropped <name>`）。
- **manifest 格式**：`key=value` 行，`#` 注释，容忍 CRLF。键：
  - `name`（必填）：`[A-Za-z0-9-_]{1,23}`，必须与目录名大小写不敏感相等。
  - `title`：显示名，缺省 = name。
  - `entry`（必填）：相对应用目录或绝对路径；扫描时必须存在且非目录，否则拒绝登记。
  - `icon`：1–2 字符字形，缺省取 title 首字符。
  - `version` / `category`：自由文本，category 缺省 `misc`。
  - `loader`：缺省 `native`；`lx` 同为可登记值（L1 起，见 §9）——启动器按 loader 分发（native 走原生 spawn、lx 走 Linux 启动路径）；其他值报 `bad loader`。
  - `caps`：能力声明（逗号分隔，如 `network,filesystem`），仅登记/展示，v1 不执法（承 §6 总口径）。
  - 未知键：忽略并串口注记，为后续步（如 N9 打包字段）留扩展口。
- **错误路径（响亮不伤系统）**：校验失败串口报 `[APPREG] reject <dir>: <reason>`（entry 缺失附解析后路径）；无 manifest 的目录报 `skip <dir>: no manifest`；每次扫描报 `scan total=<n> disk=<n>` 与逐个 `registered <name> entry=<path>`。
- **写入点**：①商店安装成功 → 写 manifest（entry=/<NAME>.ELF、category=store）并重扫；②pkg install/remove 成功 → 重扫（包内自带 /APPS/<name>/MANIFEST.TXT 即自登记，卸包即注销）；③ush `appreg scan` 手动重扫；④ush `appreg remove <name>` 卸载（删应用目录内全部文件 + 目录外 payload 入口文件，内置应用拒绝）。
- **查询/启动点**：ush `apps`（屏幕列表 + 串口全字段转储 `[APPREG] app name=.. title=.. ver=.. cat=.. loader=.. caps=.. entry=.. builtin=0/1`，末行 `apps total=<n>`）；桌面为磁盘应用生成通用磁贴图标，双击按 loader 分发启动（native 按 entry 以 `process_spawn_detached_path`、lx 以 `process_spawn_linux_path`，串口 `[APPREG] launch <name> tid=<n>` 不变）；ush `run <路径或应用名>` 同口径分发（lx 为阻塞式、串口 `[APPREG] run-lx <name> rc=<rc> code=<code>`；未登记路径与 native 条目走原原生阻塞路）；商店 Run 同口径分发（L1 补齐，见 §9）。
- **`gui close <app>`**（ush，与实机批窗口管理共用一项，平台先行落地）：按注册名或内置 WM key 关窗——内置应用关其窗口；磁盘应用对每个窗口走标题栏关闭盒同款语义（有扩展事件队列的窗口收 type 5 close-req，否则强关）；结果串口/屏幕明示（`closed <name>` / `close sent to <name>` / `is not open` / `no such app: <name>` 等）。
- **写文件契约注记**（N8 实证，N9 打包工具同样适用）：FAT 卷上 `fs_write_file` 只覆写已存在文件（分阶段、任意大小）、`fs_create_file` 只新建不存在文件且整文件单 WAL 事务暂存（WAL_MAX_SECTORS=8，大于约 3 KB 必失败）；"写或建"的正确惯例是覆写→建空→覆写填充（store.c / pkg_put 均按此；appreg 商店登记的 manifest 恒为小文件，直建即可）。

## 8. 包格式、打包工具与商店目录（N9 落地，2026-11-22）

权威实现：`src/pkg.c`（安装器）、`tools/sdk/alexos-pack`（宿主打包器）、`src/store.c`（商店）。

- **包格式（.apkg，与 pkg.c 解析逐字一致）**：文本头 `APKG1\n`，其后每个文件一行 `file <size> <sha256hex> <guest-path>\n`，然后 `DATA\n`，然后各文件原始内容按行序拼接。仓库索引 `INDEX.TXT` 每行 `pkg <name> <version> <file.apkg> <size> <sha256hex>`。整包与逐文件双层 sha256 校验，任一不符响亮拒绝。
- **pkg 上限（N9 复核后定版，原 4 MiB / 32 文件）**：整包 ≤ **16 MiB**（`PKG_DL_CAP`）、文件数 ≤ **128**（`PKG_MAX_FILES`）。依据：整包暂存为静态缓冲，放宽成本仅 .bss +12 MiB；16 MiB 与商店单文件上限 `PKG_MAX` 同值（平台已认可口径）；单文件落盘走 pkg_put 分段覆写、不撞 WAL 整文件暂存上限；.list 读缓冲按 `PKG_MAX_FILES * 164` 定尺（pkg_remove 借 8 KiB 小缓冲读 .list 的旧缺陷随之修复——超约 50 文件必截断留孤儿）。实测：15.4 MiB / 120 文件包在 FAT 卷装/跑/卸全程通过，载荷逐字节校验一致（N9 harness）。
- **FAT 写路径配套修复（N9，近上限包逼出）**：①`fat32_write_file` 的簇分配扫描原为 O(need³)（每轮从簇 2 重扫 + 线性排除检查），15 MiB 文件（约 3 万簇）以天计——`tx_find_free` 加起始提示后线性化，分配结果不变；②`fat32_unlink` 原把整链 FAT 清零塞进单个 WAL 事务，链跨越扇区数超 FAT_TX_MAX 的文件（本卷约 >512 KiB）永远删不掉——改为先删目录项、再按暂存容量分批释放链（崩溃只漏簇不复活半链文件）。
- **alexos-pack（宿主工具，tools/sdk/）**：`alexos-pack <appdir> [-o out.apkg] [--repo DIR] [--payload HOST=GUEST ...]`。把应用目录（ELF + .so + MANIFEST.TXT + 资源）打成 .apkg，文件按相对路径映射到 `/APPS/<name>/<relpath>`；`--payload` 追加目录外载荷（如商店式 `entry=/NAME.ELF` 的根目录入口文件）。打包前按客机同口径校验：manifest 可解析、name 合法（`[A-Za-z0-9-_]{1,23}` 且与目录名大小写不敏感相等、且合 pkg 名规小写 `[a-z0-9-_]{1,31}`）、entry 必填且被包内容覆盖、loader 须为 native/lx（缺省 native，其余响亮拒绝）、文件 ≤128、包 ≤16 MiB、客机路径 ≤159 字符且无空白、重复路径拒绝；未知 manifest 键仅注记。`--repo` 同时写包并新建/更新仓库 INDEX.TXT（同名替换、他行保留）。产物经系统内 `pkg install` 直接安装、经注册表自登记（§7 写入点②）。
- **商店目录来源（可配置，N9 落地）**：缺省目录 URL 为编译内 `http://10.0.2.2:8123/catalog.txt`（开发口径）〔N11 注：缺省已由 N9 补遗改为备用机地址，见 §8.1；本行仅作沿革〕；开机首次加载目录时若数据卷根存在 `/STORE.CFG`，其内容（一个 `http://` URL，≤255 字符）覆盖缺省（串口 `[STORE] catalog url from /STORE.CFG:...`）。pkg 仓库 base URL 本就运行时可配（`pkg update <url>` 持久化于 `/var/lib/pkg/REPO`）。两通道均为明文 HTTP 抓取（http_get 只认 `http://`），完整性靠 sha256 + 商店可选 Ed25519 签名（§6 口径；公网托管建议 sigpol=1）。正式托管位置（NAS / 云主机 / 代码托管等）未定，候选与代价见 dev-platform-v1 checkpoint N9 节备忘〔N11 注：托管已于 2026-11-22 拍板暂定备用机 alexos-host，见 §8.1〕。

### 8.1 N9 补遗（2026-11-22）：验签统一、商店 .apkg、目录字段、缺省地址、remove 清目录

- **验签统一（pkg 与商店同一口径）**：`.apkg` 可带 Ed25519 签名（签整包字节）。pkg 通道的载体是 INDEX.TXT 行的可选第 7 字段（128 hex）：`pkg <name> <ver> <file> <size> <sha256> [<sig128hex>]`；商店通道的载体是目录行的 sig 字段（原有）。两通道共用同一验签实现与策略：公钥为 `STORE_PUBKEY`（可被数据卷根 `/PUBKEY.HEX` 覆盖）；**有签必验、验不过响亮拒绝**（`ed25519 signature mismatch - package refused`）；**无签时按桌面签名策略 sigpol（/SYS.CFG）定**——sigpol=1 响亮拒绝（`unsigned package refused by signature policy`），缺省（sigpol=0）放行（§6 的 N1 冻结口径，两通道逐字一致）。安装成功串口行带 `sig=ok`/`sig=none` 后缀。宿主侧：`alexos-pack --sign KEY.pem` 在打包后以发布私钥签名（openssl pkeyutl -rawin，与 `tools/sign_catalog.py` 同原语），签名写入 INDEX 第 7 字段并打印（可贴进商店目录）。
- **商店支持 .apkg**：目录条目 URL 以 `.apkg` 结尾（大小写不敏感）即判为包安装——判别依据就是这个后缀，写在此处为据。商店把下载交给 pkg 安装核心（`pkg_install_url`）：整包 sha256（目录给了才验）→Ed25519（上条统一口径）→包名由包内 `/APPS/<seg>/MANIFEST.TXT` 的 `name=` 推导（须合 pkg 名规且与 `<seg>` 大小写不敏感相等，否则拒绝）→落盘＋`.list` 记录→注册表重扫。**注册来自包内 manifest，商店不为 .apkg 条目另写 manifest**（与裸 ELF 路的 `appreg_store_register` 区别在此）。无 manifest 的包在商店通道拒绝（`package has no app manifest`）；数据类包仍走 pkg 通道。已装判定与 Run 对 .apkg 条目以注册表为准（入口在 /APPS 下而非 /NAME.ELF）。
- **目录字段补齐（Ubuntu 借鉴清单 #11 / 行动条目 A3）**：对照清单「发布者、权限、版本、体积、截图、简介」——简介即原有 Desc；新增五个可选 `key=value` 字段，排在 sha/sig 之后（规范序 `NAME|Title|Desc|URL|sha|sig|kv...`），解析顺序无关（带 `=` 走 kv、64/128 位 hex 走 sha/sig）：`ver=`（版本）、`pub=`（发布者）、`size=`（体积，十进制字节）、`caps=`（权限声明，与 manifest caps 同义、仅展示）、`shot=`（截图 URL，**仅登记不抓取**——商店 v1 无图片解码面，字段供详情展示与将来渲染）。每应用解析后串口打 `[STORE] meta <name> ver=.. pub=.. size=<hex> caps=.. shot=yes/no`；商店列表在简介下加一行小字（版本·发布者·体积 KB·权限）。目录总量上限不变（≤12 应用、≤8 KiB）。`tools/sign_catalog.py` 与备用机 `publish.sh` 同步此格式（签名工具输出规范序并保留 kv；publish.sh 见下条）。
- **缺省目录地址落盘**：编译内缺省改为 **`http://192.168.101.18:8123/catalog.txt`**（用户 2026-11-22 拍板 A：备用机 alexos-host 托管、暂定）；`/STORE.CFG` 覆盖机制不变（测试与换托管仍走它）；无 CFG 时串口打 `[STORE] catalog url (default): ...`、有 CFG 时打 `from /STORE.CFG` 行，二者必居其一。**验证边界（诚实口径）**：本机 QEMU 客机经 user-net NAT 到不了该局域网地址，客机侧只验到「缺省值被采用＋网络失败后回退 /CATALOG.TXT」；真实地址可达性已由备用机侧验证（2026-11-22 本机与局域网两路 curl 200、内容一致），不在客机内复验。备用机发布脚本 `publish.sh <file> <NAME> <Title> <Description> [version] [publisher] [caps] [shot-url]`：体积自动计算，其余可选字段按位追加为 kv（URL 固定指 `http://192.168.101.18:8123/packages/<file>`）。
- **pkg remove 清应用目录（主线裁定，源自 N10 遗留）**：`pkg remove` 在删完 `.list` 清单文件后，再枚举应用目录 `/APPS/<seg>`（由清单路径推导）把运行时自建文件一并删除并删目录本身（与 `appreg remove` 同口径：仅顶层文件，子目录内文件仍为残留边界），串口行加 `extra=<n>` 计数。卸载即卸干净；应用数据的备份是应用自己的事。

## 9. LX 应用与 Seat API（L1 落地，2026-11-22；平台 v1 收官步）

权威实现：`src/appreg.c`（登记）、`src/desktop.c` / `src/shell.c` / `src/store.c`（三启动器分发）、`src/process.c`（Seat ioctl）、`tools/sdk/lx/`（LX SDK）。

- **loader=lx 正式启用**：manifest `loader` 可登记值 = `native`（缺省）/ `lx`；注册表、打包（§8）、商店（§8.1）口径与 native 完全一致（同一 .apkg 格式、同一 pkg 全程、同样的 caps 仅登记不执法）。三个启动消费方按登记的 loader 分发：桌面图标（lx → `process_spawn_linux_path(entry, entry)`）、ush `run`（按应用名或 entry 路径查注册表，lx → `process_run_linux_path` 阻塞式、跳过原生 256 KiB 整读上限、退出码经串口行 `[APPREG] run-lx <name> rc=<rc> code=<code>` 报告；未命中或 native 保持原行为逐字不变）、商店 Run（lx → `process_spawn_linux_path`）。
- **LX SDK（tools/sdk/lx/）**：`alexos-lx-cc` 为冻结构建配方（musl-gcc `-static -O2`、SDK 头目录自动入 include 路径、余参透传）；`include/alexos-seat.h` 为 Seat API 冻结头；`examples/lxseat/` 为全程示例（验收 harness `qemu_l1_lx_test.py`）。lx 包只带单个自包含静态二进制——客机应用模型无逐应用动态链接器，此为形态约束不是临时限制。
- **Seat API 冻结（本节定版，与 §2–§8 的原生冻结相互独立、各自只增不改）**：LX 进程经 **memfd fd 上的 ioctl** 使用，号与结构永不变更，扩展只经新号：
  - `0xA100 PRESENT`：arg 指向 **64 字节**块 `{u32 w, h, stride, fmt; i32 x, y; char title[28]; pad[12]}`。fmt 须 1（XRGB8888）；16≤w≤1024、16≤h≤768、w*4≤stride≤16384、stride*h≤memfd 大小，违者 -EINVAL。开 WM 窗（内容 w×h + 24px 标题栏）并把 memfd 帧拷入、绑定呈现面；返回窗句柄 ≥0。每进程一个呈现面，再 PRESENT 先关旧窗。
  - `0xA101 REFRESH`：无 arg；把绑定 memfd 按 PRESENT 的 stride 重拷进窗口并显示；无绑定窗回 -EINVAL。
  - `0xA102 POLL`：arg 指向 **80 字节**出参块 `{u32 px, py, buttons, nkeys; 16 × {u16 code; u8 mods; u8 pressed}}`。自带输入泵（调用方在主循环轮询）；返回键事件数。v1 只投**按下**事件（pressed 恒 1），键码为内核 keycode 空间（`longos_keycode_t`，头文件 enum 逐值对版）；buttons 为 WM 鼠标按钮掩码（bit0=主键）；px/py 为屏幕坐标。**窗被 WM 关闭后 POLL/REFRESH 回 -EINVAL——正典的「窗口已消失」信号**。
  - 三者均要求 fd 为 memfd 且进程持有 WM 用户窗绑定；错误以 -errno 返回（EINVAL=22 规则/无窗，ENOMEM=12 画布分配失败）。
- **上架实例**：uutils coreutils 0.13.0（官方 musl 静态多合一二进制，13,681,760 B）以 lx 包 `uutils.apkg` 发布：包内文件名为 `uutils`（注册表 entry=/APPS/UUTILS/uutils）+ manifest（loader=lx），经 `run uutils <applet> [args]` 以 argv[1] 选 applet（L1 harness 以 echo 实测）。**多合一二进制的打包注记**：uutils 按 argv[0] basename 选 applet（大小写敏感、剥扩展名）——FAT 上的 8.3 名恒大写，若包内文件名为 `UUTILS.ELF`，它看到的是 `UUTILS`，既非多合一本名也非 applet，报 `unknown program 'UUTILS'` 退出；故包内文件必须用其多合一本名小写原名（无扩展名）。包体积 13.68 MB 在 pkg 16 MiB 上限内；其载入走文件背源逐页读（spawn 的 ≤8 MiB 整读缓冲仅用于无路径的内存源 ELF），此为实现注记、非口径限制。
