# O38-2 Linux 程序兼容：musl-libc 静态程序（2026-10-24）

## 结论

**真 musl-libc 静态程序在 Alex OS 上全程跑通：QEMU 验收 o38b 7/7**，回归抽查
o38a 7/7、o36f 6/6（原生 ABI 与 O38-1 均无回退）。

测试程序 `user/lxmusl.c` 是普通 C 代码（stdio/stdlib/string)，经 musl 工具链
构建为真 musl 静态二进制（48 KB 级、ET_EXEC、链入 Alex OS 用户窗口基址）。
它在 Alex OS 上完成：musl 运行时自举（TLS 初始化、__libc_start_main)→
printf("MUSL HELLO 42") → malloc(1000)（brk 路）＋ malloc(300000)（mmap 路）→
fopen("LMUSL.TXT")/fprintf/fclose → free → puts("MUSL DONE") → exit 0。
盘镜像验真：文件内容 `MUSL FILE brk-ok musl-malloc-ok`。全程零
`[LX] unimplemented syscall`——本步补齐的调用集完整覆盖了 musl 1.2.4 这条路径。

## 本步新增（lx_dispatch, src/process.c）

- **arch_prctl(158)**: ARCH_SET_FS/GET_FS（FS_BASE 存 proc、每次 syscall 入口恢复；
  GS 归 syscall 入口机制占用，回 -EINVAL)。
- **set_tid_address(218)**（退出时按 Linux 语义清零 clear_child_tid)、
  **set_robust_list(273)** 接受、**prctl(157)/fcntl(72)** 接受。
- **brk(12）真增长**：8 MiB 上限内按页补零帧映射；失败按 Linux 语义返回现值。
- **mmap(9）匿名映射**：窗口内 bump 分配（MAP_FIXED 按址）；munmap/mprotect/
  madvise 接受（不回收，进程退出统一释放）。
- **writev(20)/readv(19)**：iovec 逐段校验与分发（musl stdio 的实际写路径）。
- **fstat(5)/newfstatat(262）最小实现**:144 字节 x86-64 struct stat（字符设备/
  普通文件 mode、nlink、blksize)。
- **ioctl(16)**:TCGETS 回 -ENOTTY（musl 据此关行缓冲、走整块缓冲，退出时刷出）、
  TIOCGWINSZ 给 24×80。
- **getrandom(318)** 走 rng_bytes;getpid/gettid/getppid/uid/gid 族；
  sched_yield 暂为 no-op 接受。
- 装载器对带 PT_INTERP 的动态二进制明确拒绝并串口点名（不再静默失败）。

## 工具链实证（Ubuntu musl 的两个坑）

1. Ubuntu 的 `musl-gcc -static` 实际链接 Scrt1（静态 PIE 运行时），且其 crt1.o
   是 rcrt 风格、引用 `_DYNAMIC`——普通 `-static` 产物并非朴素 ET_EXEC。
   解法：musl-gcc 只编译、ld.lld 手工以 crt1.o 链接，并由 `user/lxdyn.c` 提供
   一个空的 `_DYNAMIC`（单个 DT_NULL)：在链接基址装载时偏移为零、无重定位可走，
   运行时查空表后正常进入 __libc_start_main。产物先在 Linux 宿主机上实跑验证
   （输出、文件、退出码全对）才进 QEMU。
2. 构建期间 VM 换代丢失 clang/lld/qemu，按既有脚本 reinstall-toolchain.sh
   恢复；musl-tools 在新 VM 上单独补装（apt 锁冲突按 PID 处理、清华源）。

## 诚实边界

- FS 只做到"每 syscall 入口恢复本进程值"：两个 Linux 进程在同一 CPU 上纯用户态
  交错使用 TLS 的窗口尚未由调度器保存/恢复 FS（单 Linux 进程及与原生进程混跑
  不受影响）。硬化点已明确：thread_t 加 fs_base、切换路径 wrmsr。
- 仅"为窗口基址链接"的静态 musl 二进制；任意现成 0x400000 二进制仍需内核
  高半区＋独立低地址空间（独立阶段）。
- mmap bump 不回收、brk 上限 8 MiB、proc 帧表上限 512 页/进程（合计约 2 MiB
  映射＋镜像/栈）——busybox 级程序的更大内存足迹是 O38-3 的题目之一。
- 下一阶段 O38-3 候选：从磁盘装载 Linux 二进制（人格识别＋多参数 argv/envp)，
  并挑战发行版现成静态二进制（如 busybox-static, glibc 系）。
