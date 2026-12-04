# O67 — P1 第三步：memfd_create＋renameat＋/proc/self/status（编号 o73，2026-10-27 收官）

## 结论

**o73 定版 15/15**（两轮全过；同构建回归 o72 10/10、o64 7/7）。

## 落地内容

### memfd_create（319）＋EP_MEMFD
- 新端点类型 EP_MEMFD=15，后备表 lx_mfds[8]：槽即文件描述（dup/fork 经
  refs 共享，与 eventfd 同款回收）。缓冲按需倍增、上限 16MiB。
- 全套接入：read/write、pread64/pwrite64（不扰动偏移）、readv/writev、
  lseek（SEEK_SET/CUR/END，负结果 EINVAL）、fstat（真实 size）、
  ftruncate 真截断、poll 就绪（可读＝pos<size，可写＝恒真）。
- mmap：从槽缓冲拷贝入页（与 VFS 文件同策略，MAP_SHARED 按私有提供，
  诚实边界见下）。
- 封印：F_GET_SEALS/F_ADD_SEALS（1034/1033）；未给 MFD_ALLOW_SEALING 时
  seals 恒 F_SEAL_SEAL、ADD 回 EPERM；F_SEAL_WRITE 真拦写（回 EPERM）、
  F_SEAL_SHRINK/GROW 在 ftruncate/扩容处校验。MFD_CLOEXEC 映射到 ep cx。

### renameat（264）/renameat2（316）
- 新增 lx_at_resolve：绝对路径与 AT_FDCWD 走 cwd 解析，VFS 目录 fd 以其
  存储路径为基目录拼接后归一化；其他 fd 类型回 ENOTDIR。
- renameat2 仅认 flags=0 与 RENAME_NOREPLACE（目标存在回 EEXIST）；
  EXCHANGE/WHITEOUT 回 EINVAL。
- 自查纠正：第一稿把 arg3/arg4 误读为 r8/r9——syscall ABI 第 3/4/5 参
  是 rdx/r10/r8，已按 ABI 修正（新目录 fd=rdx、新路径=r10、flags=r8）。

### /proc/self/status 合成（EP_SYNTH id 4）
- synth_content 新增 status：Name（lx_path 基名）、State、Pid、PPid、
  Uid/Gid、VmSize（brk 跨度近似）、Threads、SigPnd/SigBlk（真掩码）、
  SigCgt（由 lx_sighand 推导）。/proc/self/status 与 /proc/<pid>/status
  双路可达；/proc/<pid> 目录 getdents 清单同步加 status 条目。
- 探针校验 status 中 Pid 与 getpid() 一致。

## 探针 tools/mfdprobe.c（musl 静态，进 GLIBC 档盘面）
15 项检查全过：MFD-CREATE/READBACK/TRUNC/SEEK/MMAP/SEALS/SEAL、
RENAME/RENAME2-NOREPLACE、STATUS、PROBE-DONE、RUN_RC0、NO_TRIPLE。

## 诚实边界
- memfd mmap 是拷贝入（写映射不回写缓冲），与全内核文件 mmap 策略一致；
  真共享页留待 P6a 图形前置（Wayland wl_shm 需要）时统一解决。
- memfd 槽位 8 个、单 fd 上限 16MiB；/proc/self/fd 下不显示 memfd 名
  （readlink 未做）；F_SEAL_FUTURE_WRITE 只记账不拦截。
- renameat 的 dirfd 仅支持 VFS 目录 fd；跨目录改名受 fs_rename 既有能力约束。

## 下一步
P1 余项：select/pselect6、fallocate、inotify/signalfd 基础、
低地址双进程 ET_EXEC 同存活互扰 bug。P1 收官时拍 demo-p1.mp4。
