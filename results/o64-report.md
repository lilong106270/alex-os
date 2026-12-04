# A-7 fork/execve/wait4（里程碑 O60，编号 o64）验收报告

日期：2026-10-26　版本：Alex OS 6.9

## 验收结果：o64 7/7 PASS

正式验收（tools/qemu_o64_test.py，run10，修复后复跑）：

| 项 | 结果 | 证据 |
|---|---|---|
| MOUNTED | ✓ | 安卓盘挂载 |
| SH_STARTED | ✓ | mksh 经 linker64 起来 |
| EXT_ECHO | ✓ | `/system/bin/toybox echo A7-EXT-$((6*7))` → `A7-EXT-42`（fork+exec+wait 全链） |
| PIPE_TR | ✓ | `echo hello \| tr a-z A-Z` → `HELLO`（串口第 171 行） |
| EXIT_CODE | ✓ | false 后 `$?` = 1（A7-RC-1） |
| RUN_RC0 | ✓ | lxrun 退出码 0 |
| NO_TRIPLE | ✓ | 无三重故障 |

证据文件：results/o64-run10.log、results/o64-serial.log。清理调试打印＋补 getrusage 后复跑 o64 与回归子集（o38/o48/o59/o60/o61/o62/o63/o54）的结果见文末「回归」一节。

## 交付内容

- **fork/vfork/clone（无 CLONE_VM）**：用户半页表深拷贝（`lx_copy_table`）＋进程状态克隆＋以父 syscall 帧（rax=0）建子线程；PARENT_SETTID 直写父空间、CHILD_SETTID 写子空间、CLEARTID 登记 `lx_tid_addr`；clone3 仍 ENOSYS（调用方自动回退 clone）。
- **execve(59)**：预检→整文件 PMM staging→FD_CLOEXEC 扫关→de-thread→释放旧帧→`load_elf_src`→`sched_set_cr3` 原子切 CR3→重建初始栈/帧；镜像换了、pid 不变、fd（非 cloexec）保留。
- **wait4(61)**：真父子关系（`lx_ppid/lx_wstatus/lx_zombie`）＋zombie 保留到回收；SIGCHLD 投递；exit_group(231)/exit(60)/默认终止/故障击杀/外部终止五处挂 `lx_child_exited`；父先死→孤儿表由 shell_poll 的 `process_reap_detached` 回收。getppid(110) 返回真值。
- **rt_sigsuspend(130) 真实现**：mksh 靠它等 SIGCHLD；掩码恢复延迟到信号投递之后（见根因 4）。
- **FD_CLOEXEC 全链**：ep 加 `cx` 位；open/pipe2 按 O_CLOEXEC 置位、dup 清除、dup3/F_DUPFD_CLOEXEC 置位、fcntl F_GETFD/F_SETFD 真语义。
- **管道真阻塞语义**：任意 fd 按 kind 处理（dup2 到 0/1 也行）；阻塞读/写协作等待、可被信号打断（-EINTR）；写无读者 → SIGPIPE + -EPIPE；非阻塞空读 -EAGAIN，不再裸漏内部码。
- **getrusage(98)**：零填充 144B 返回 0（无用量统计，mksh 每次回收后调用）。
- **MAX_PROC_FRAMES 512→2048**（深拷贝登记上限）。

## 五个根因（逐个实证钉死）

1. **mksh 拒 exec**：vfs 给普通文件 0644，mksh 查 exec 位拒绝。→ FAT/exFAT 无权限位，普通文件一律 0755（只读 0555）。
2. **fork 深拷贝私有化内核映射（核心）**：旧拷贝把 pml4 槽 0 的内核恒等映射子树也整棵复制，其中 4K 叶含 NVMe 队列等设备/DMA 页——子进程 execve 读盘时轮询的是私有陈旧副本，设备写真页、完成永不可见，永久楔死。→ **U 位规则**：无 PG_U 的条目原样共享不递归，有 U 才拷贝。教训：fork 拷贝只碰用户页，内核子树一律共享。
3. **exit_group 漏钩子**：早期一份多段补丁因后续断言失败整份未落盘，231 号的 zombie 钩子被静默丢弃，toybox 走 exit_group 退出永不 zombie。→ 已补齐（grep 计数验证）。教训：多段补丁必须逐段落盘＋事后逐锚点验证。
4. **rt_sigsuspend 掩码恢复顺序（活锁）**：旧实现醒来后在 syscall 内先恢复旧掩码再返回，包装器投递时 SIGCHLD 已被旧掩码（mksh 在 suspend 外屏蔽 SIGCHLD）挡住 → pend 永不清、handler 永不跑、mksh 每秒数万次空转 sigsuspend。→ 延迟恢复：醒来只置旗，包装器在 suspend 掩码下投递，rt_sigreturn 负责恢复；非投递出口统一恢复。另外实测确认：mksh 在 SIGCHLD handler 内调 waitpid 收尸（主流程从不直接 wait4）。
5. **并发 exec 读坏页**：管道两子进程同时 exec，第二个的 libc 页内容错误（BoringSSL FIPS 自检失败后以 0x7F 退出）。判定存储栈不可重入：设备读＝提交＋轮询共享完成队列，两读者互吞完成、拷出陈旧缓冲。→ **fs.c 递归睡眠互斥**：全部数据路径入口串行化（`*_impl`＋同名公开包装）；并发普通文件读同样受益。
   另：管道 fd 的 `fd>=3` 门（lx read/write 只认 fd≥3）使 dup2 到 0/1 的管道报 EBADF，已随管道语义一并修复。

## 诚实边界

- execve 不处理 envp（沿用硬编码 lx_env）；命令行参数按空格再拆分，含空格的参数会变形（既有限制）。
- vfork 按 fork 服务（不共享地址空间，语义更强，mksh/toybox 均可跑）。
- wait4 的 WUNTRACED 等选项忽略；rusage 恒清零（getrusage 同）。
- vfs_dup_fd 的文件偏移是复制不共享（与 Linux 的共享偏移有偏差，v1 接受）。
- 进程帧登记超 2048 的部分只分配不登记，退出时泄漏（大进程边界）。
- fs 互斥是粗粒度全局串行（正确性优先，性能让位）；install.c 直调 FAT/exFAT 底层不在互斥内（安装是一次性 ush 命令、无并发 lx I/O）。

## 回归

清理后全量复跑（2026-10-26 11:32–11:47）：

- o64（[FK] 剥离＋getrusage 后）**7/7 PASS**（rc=0）
- o38 5/5、o48 4/4、o59 4/4、o60 6/6、o61 6/6、o62 4/4、o63 7/7 全绿
- o54 首跑 19/20：唯一失败 GEPH_START，但同跑 CLIENT_UP/CLIENT_STAYS_UP 均为 True（客户端实际起来了，早期检查窗口未赶上）；单跑复验 **20/20 PASS**，判时序假阴性（与 o54 既往模式一致）

## 追记（2026-10-26，A-8 回归抽查时发现）

根因 5 的结论需要修正：fs 互斥**缩小但未根除**该竞态。互斥后四跑记录：run10 ✓、清理后复跑 ✓、A-8 抽查首跑 ✗（PIPE_TR 仍以 FIPS 形式失败、两个子进程均 0x7F）、同构建原样复跑 ✓——约 1/4 的低频复现。残留竞态另有其源（嫌疑方向：fs 覆盖之外的数据路径，如 PMM 帧分配/页表操作的交错、loader 的非 fs 段、或 vfs 的 io_tmp 回退路径被偶发触发），待专项压力复现（管道循环多跑）后钉死。列为已知残留缺陷，不影响 o64 验收结论本身（7/7 已在含互斥的构建上多次取得）。

## 追记 2（2026-10-26 晚，竞态猎杀收官——追记 1 的定性作废）

专项猎杀（o66 系列 51 轮）结论：**追记 1 怀疑的"fs 之外数据路径"不存在；所谓"并发 exec 读坏页"从头到尾不是页面损坏。** 决定性的反证是全地址空间哈希转储（PGDUMP）：失败孩子退出时，其 toybox/linker64/libc/libcrypto 全部映射页与健康孩子**逐页哈希相同**。原根因 5 的"陈旧缓冲"定性（据 FIPS 表象推断）不成立——fs 互斥当年只是扰动了时序、压低了坏率。真正的残留竞态是三个互相独立的缺陷，全部已修：

1. **上下文切换不保存 FPU/SSE（主犯，即 FIPS 127 的本体）**：中断帧只有整数寄存器，线程切换从不 fxsave/fxrstor。两 bionic 进程并发加载时，一方正用 XMM 算 libcrypto 的 FIPS 完整性 HMAC（已在宿主逐字节复现该构造：HMAC-SHA256(key=rodata 64B, len‖text‖len‖rodata)，与客机 Expected 完全一致），被切走后寄存器被兄弟踩烂，切回算出错误摘要 → 自检失败 abort。顺序执行永不犯、延迟 3 秒错峰永不犯、兄弟是纯整数代码（mapcheck/musl）时永不犯——全部与此机理吻合。→ sched.c 切换漏斗加每线程 512B FXSAVE 区（新线程用开机 fninit 模板），切换时存出/恢复。
2. **SIGCHLD 误断阻塞读**：wait4 当年已排除 SIGCHLD 的 EINTR，但管道读/写与键盘读四处阻塞循环仍用未排除的挂起掩码——父进程阻塞读管道时，长子退出置 SIGCHLD → 读被假 EINTR 打断 → 父关读端 → 次子写管道吃 SIGPIPE。此前被 FIPS 的响声盖住，从未单独定性。→ 四处谓词统一排除 bit16，与 wait4 对齐。
3. **帧登记溢出泄漏**：MAX_PROC_FRAMES=2048，而完整 bionic 进程约 6000 帧；超出部分静默不登记、退出不回收——pipestress 连跑约 11 轮后 PMM 耗尽，链接器报 "couldn't zero fill / Out of memory"。→ 上限提至 8192 并加一次性溢出告警（再超限会响亮报错而非客机内 OOM）。

附带纠正：**syscall 297 号误占**——O47 自家测试把 timerfd_settime 写成 297（真号 286），内核顺手加了别名；297 实为 rt_tgsigqueueinfo，bionic abort() 靠它自发 SIGABRT，被别名吞成 -EBADF（这也是 127 而非 134 的来源）。已拆别名、297 归信号组（与 tgkill 同寄存器布局）、lxepoll 测试改回 286。

验收（仪器全拆后的干净构建）：**o66 pipestress 满轮 40：ok=40 bad=0 fips=0 wedge=0**；o64 7/7；抽查 o48 4/4、o59 4/4、o60 6/6、o65 6/6、o54 20/20。猎杀仪器（[RACE]/[SCDUMP]/[XSTATE]/[PGDUMP]/帧所有权监视/sc_ring/fs rangefail 探针）已全部拆除并 grep 验证为零；pipestress/o66 系列探针保留。

剩余边界：帧登记仍是定长数组（8192）——ART 量级的进程再大仍会触顶，根治需页表遍历式 teardown，留待 A-9 前评估；rt_tgsigqueueinfo 的 siginfo 载荷不传递（仅信号本身，abort 够用）；SIGURG/SIGWINCH 等默认忽略信号的 EINTR 语义未逐一对齐（内核从不自发 raise 它们）。
