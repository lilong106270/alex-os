# O69 — P1 第五步：fallocate＋signalfd 基础（编号 o75，2026-10-27 收官）

## 结论

**o75 定版 12/12**（两轮全过；同构建回归 o73 15/15、o74 12/12）。

## fallocate（285）

- 仅认 mode 0 与 FALLOC_FL_KEEP_SIZE(1)；PUNCH_HOLE/COLLAPSE_RANGE/
  INSERT_RANGE/ZERO_RANGE/UNSHARE 一律回 EOPNOTSUPP(-95)，不装作支持。
- EP_VFS：mode 0 把文件扩到 off+len——自现尺寸起连续补零写入
  （8KB 块，单次上限 256MiB）；实测扩容后 fstat 尺寸正确、尾部读回 0、
  原有数据完好。KEEP_SIZE 只“预留”即成功（FAT 在本层无独立于尺寸的
  分配状态，写时自然落簇）。
- EP_MEMFD：扩容走 mfd_grow（零填充），KEEP_SIZE 只涨容量不涨尺寸；
  F_SEAL_GROW 封印时回 EPERM。
- 目录回 EISDIR，负 off/len 回 EINVAL，其他端点回 EOPNOTSUPP。

## signalfd（282）/signalfd4（289）＋EP_SIGNALFD

- 新端点 EP_SIGNALFD=16，后备表 lx_sfds[4]（槽含掩码，refs 与
  eventfd 同款在 dup/fork/close 时维护）。
- signalfd(-1, mask) 建；对已有 signalfd 再调 signalfd(fd, mask) 更新
  掩码并返回原 fd（Linux 语义）；signalfd4 认 SFD_NONBLOCK/SFD_CLOEXEC。
- read：可消费信号＝lx_sigpend ∩ signalfd 掩码 ∩ 进程阻塞掩码
  （Linux 规则：未阻塞的信号归投递路径，不在此消费）。命中则摘下最低
  位挂起信号，返回 128 字节 signalfd_siginfo（ssi_signo 正确，
  ssi_code=SI_USER；发送者 pid 本信号模型不追踪，填 0）。
- 无可消费信号：NONBLOCK 回 EAGAIN；阻塞型按全家惯例等至 ~30 秒上限，
  期间被非消费信号打断回 EINTR。poll/select 就绪＝存在可消费信号。

## 探针 tools/fdprobe.c（musl 静态，进 GLIBC 档盘面）
12 项：FA-VFS（扩容＋数据完好＋补零）、FA-KEEP、FA-MODE（EOPNOTSUPP）、
FA-MFD、SFD-READ（raise 后读到 signo=SIGUSR1）、SFD-UPD、SFD-EAGAIN、
DONE/RC0/NO_TRIPLE。

## 诚实边界
- signalfd 不排队：同一信号多次挂起只消费一次（本内核挂起是位图，
  非 Linux 的 sigqueue 队列）；ssi_pid/ssi_uid 不精确（0）。
- fallocate 无真正的“已分配未写”簇预留；VFS 的 ZERO_RANGE 未做。

## 下一步
P1 余项：inotify 基础、低地址双进程 ET_EXEC 同存活互扰 bug（P1 最后一件硬骨头）。
P1 收官拍 demo-p1.mp4。
