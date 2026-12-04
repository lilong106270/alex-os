# o104 报告 — LTP 基线修复轮（P5 第二步）

日期：2026-11-01 晚 – 2026-11-02 10:26（CST）
基线：o103 的 LTP 子集成绩（303 个真实测试：PASS 166 / FAIL 29 / BROK 103 / CONF 5 / HANG 1）

## 结果总览

**全量复跑（同一 303 名单，4+1 批分批全新开机）：PASS 234（77.2%）、FAIL 0、BROK 51、CONF 12、HANG 6。已裁定通过率 PASS/(PASS+FAIL) = 100%（基线 84.7%）。** 76 个测试改善、6 个类别回退（全部是未裁定类内部迁移，见残留）。回归链 21 项（o81–o102）全绿。数据：`~/workspace/.scratch-o61/o104-final-tally.json`。

## 修复清单（七簇）

1. **块别名 / MAP_SHARED 写回完整性**：lx_shm 只存裸 vfd 不持引用，close 后槽位被回收、flush 按号写进无关文件（LTP checkpoint 魔数 "LTPM" 覆写首块取证）。fd_t 加 zombie+pins 引用计数，注册处 pin、fork 子进程不继承注册表。
2. **kill02 fork 毒化**：孤儿僵尸登记表溢出丢弃 + 回收谓词漏 state 0。登记表扩 64、fork 失败先 sweep 再重试、clone 入口 sweep。
3. **fcntl 记录锁真实现**（约 200 行）：POSIX/OFD 双键、split 合并、F_GETLK 最小 start 回写、SETLKW 等待图 EDEADLK 环检；顺带修全局管道池 4→32（C5 假死锁真身是探针不查 pipe() 返回值 + 池太小）。
4. **凭据家族**：setreuid/setresuid 等 + proc_t 真实 ruid/euid/suid 与 rgid/egid/sgid，/proc/<pid>/status 印真值。附带纠正 syscall 表 104/107 对调。边界：只记账，文件权限检查尚未咨询凭据。
5. **mmap11 全机停机**：MSR syscall 入口往用户栈 push 寄存器——musl 分离线程 `__unmapself` 先 munmap 自己脚下的栈再 exit，入口第一条 push 写未映射页 → #PF→#DF 整机静默（QEMU `-d int` 定罪）。入口改为绝不写用户栈：nr 暂存 CR2、RIP 暂存 DR0、r11 不破坏。
6. **BROK/FAIL 簇逐个定罪**（本簇最大）：
   - **孤儿僵尸槽泄漏**：父已死的子进程退出时只登记不置 zombie 标志，回收永不触发——整批 94 测 pass 仅 3（全是 fork EAGAIN）。置标志统一收尾 + wait4/kill 入口机会式 sweep；MAXPROCS 16→32、MAXT 32→64。
   - **mprotect 真实现**：懒保留权限表 + VMA 覆盖表（maxp 按 fd 访问模式）、PROT_NONE 软件标记位保留 phys、按请求 prot 建 PTE（原恒 RW）；/dev/zero 可 mmap；nanosleep 参数 EINVAL 校验；vfs 表满回 EMFILE（原 ENOSPC）；/proc/mounts 合成；/proc/stat 状态字与 utime/stime 接真实计数（原硬编码 'R'/0 曾让两个测试自旋死等）；wait 状态补 core 转储位（kill11）。
   - **fcntl 邻域全家桶**：F_SETOWN/GETOWN/SETSIG/SETOWN_EX/GETOWN_EX（号值以宿主编译探针定版）、文件租约 F_SETLEASE/GETLEASE、FASYNC 管道异步通知、rt_sigtimedwait、siginfo si_pid、kill(1) 吸收、/proc/config.gz（三个等待内核特性的测试转诚实 CONF）。
7. **收官追加修复（回归链逼出，复跑之后）**：
   - **munmap 覆盖判定改页表兜底**：原判定只认 64 条 VMA 表，表满后 Go 堆区合法 munmap 被误报 ENOMEM；Go 运行时对 munmap 失败故意往 0xF1 地址写崩自己（反汇编实证 `movl $0xf1,0xf1`），表象是假段错误、o90 连挂。判定改为 VMA+保留+共享三表 + PTE present/标记位兜底。o90 复跑 6/6。
   - **懒保留表 64→512**：mprotect 真实现会 split 保留条目吃槽位，多线程 glibc 程序（rustc 每线程 64MB arena+8MB 栈+LLVM 预留）耗尽 64 槽后大 mmap 全 ENOMEM（"memory allocation of 4 bytes failed"；PMM 仪器化证明物理内存从未失败）。o91 复跑 6/6。

## 残留（写入差距清单）

- **fcntl17/17_64**：三方锁链死锁未检出 EDEADLK（FAIL→BROK 类迁移，本质未变）。等待图为每 tid 单边记录，复杂链未触发。
- **waitpid06/07/08/09/11/12**：tst_checkpoint 对端 10 秒未达（futex 轮询实现理应可见 wake，未定罪）。
- **kill10**：si_pid 修后能跑完但子项有败（23 进程树规模/时序）。
- **fcntl31**：全量批内曾现 /proc/<ppid> 瞬时 ENOENT（父进程槽回收竞态），solo 复跑 PASS——重负载下偶发，留意。
- **性能类**（正确性无碍、时限内跑不完；共同根源是 fork 全量深拷贝无 CoW）：fcntl14/14_64、munmap04、mmap18、pipe02、fork09、kill11（其文件内 16/16 子项 TPASS，被 60s 看门狗掐断）、waitpid09。
- **设备夹具类**（约 18 个 BROK，需挂草稿块设备）：rename 家族、mmap16、stat04、rmdir02、unlink09/10、mkdir03、open12/14、chmod06/09、chown04、creat06/07/09、access04、fsync01/04、getdents01/02、link08、mkdir09、pipe02 等——**转 P7**（差距第①/②座山之间补一项测试基建）。
- **功能缺口**：fcntl07 的 mkfifo/mknod ENOSYS；symlink03 的坏地址探测被我方过宽容的 mmap 绕过。

## 纪律与证据

- 全程断点续跑：四次云 VM 换代（02:10、04:10、06:20 前后等）均凭检查点/标记续跑，无整轮重来。
- 临时仪器化（[CAP]/[PDBG]/[MDBG]/[OOM]）已全部剥除，最终内核构建 2026-11-02 09:56，回归链与锚点批（mprotect01–04、mmap01、munmap01–03）均在此内核上验证。
- AGENTS.md 已补六条本轮教训（syscall 入口不写用户栈、孤儿必置 zombie、常量以宿主探针为准、双分发器同号、/proc 合成字段接真实计数、覆盖判定不只查小表、批次结果看原文）。
