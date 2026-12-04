# o131：signalfd 口径差异小项 — 收官报告（2026-11-04）

## 结论

修完。客机曾把 signalfd(282) 与 signalfd4(289) 当成同一个
调用、统一要求 rdx==8；真语义是 282 的 rdx 为 flags（无
sizemask），289 的 rdx 为 sizemask（必须等于 8）。已拆分
两路；289 的检查不动，282 改按 flags 校验并落实
SFD_CLOEXEC/SFD_NONBLOCK。验收：probe166 11 项全过；
回归 probe164 0 FAIL、o87 8/8、6b 12/12。

## 真语义核对（宿主实验，不凭记忆）

- signalfd4(289)：宿主实测 size=8 通过，4/16/128 一律
  EINVAL；glibc 与 musl 的 signalfd() 包装经 strace 确认
  都调 289 且 size=8（尽管两家 sigset_t 都是 128 字节，
  包装传的是 _NSIG/8，不是 sizeof）。故 289 的 rdx==8
  检查本来就是对的，不动。
- signalfd(282)：真签名是 (fd, mask, flags)，无 sizemask；
  内核 do_signalfd 只允许 SFD_CLOEXEC|SFD_NONBLOCK。
  旧代码的后果是双向错：signalfd(fd, mask, 0) 在客机
  上 EINVAL（真系统成功），flags=8（非法 flags）在客机
  上成功（真系统 EINVAL）。
- 宿主原始 282 调用全 EINVAL：这是本沙箱的过滤假象
  （与已记名的 clone3 尾检、403/404 等宿主偏差同类），
  不是内核语义——glibc 包装根本不走 282，所以无人察觉。
  282 的语义取内核源码口径，报告里记下这一宿主偏差，
  不以它为准。

## 改动（src/process.c，tools/patch_o131.py）

case 282/289 开头拆分：289 保持 `rdx != 8 → EINVAL`，
flags 取 r10；282 取 rdx 为 flags 并校验
`flags & ~(SFD_CLOEXEC|SFD_NONBLOCK) → EINVAL`；创建时
按 flags 置 nb/cx（更新已有 fd 时 flags 照旧忽略，与内核
一致）。掩码读、更新、创建、读路径（128 字节 siginfo
投递）均不动。

## 同族复核（记名，不改）

- rt_sigpending(127)：`rsi != 8 → EINVAL`，正确。
- rt_sigtimedwait(128)：`r10 != 8 → EINVAL`，正确。
- rt_sigaction(13)、rt_sigprocmask(14)、rt_sigsuspend(130)：
  完全不校验 size 参数（宽松方向；真系统要求 8，宿主
  实测 rt_sigprocmask size=16 → EINVAL）。libc 调用方
  都传 8，暂无 observed 破坏，留后续小项，不在本步
  顺手收紧。

## 验收：probe166（tools/probe166.c＋qemu_o131_test.py）

11 项全过：282 flags=0 建 fd、282 CLOEXEC 建 fd 且
fcntl F_GETFD 读回 1、282 flags=8 回 EINVAL、289
size=8 建 fd、289 size=16/4 回 EINVAL、282 更新同 fd、
289 更新坏 size 回 EINVAL、阻塞 SIGUSR1 后 signalfd
投递读回 128 字节且 signo=SIGUSR1。
附带：probe164 的 signalfd 调用已按真语义改成
flags=0（旧的 rdx=8 调用在新实现下会 EINVAL），重跑
0 FAIL；p166 已加入造盘探针钩子。

## 残留（不在本步）

- 文件/memfd 背景 fresh PROT_NONE 旧编码（o128 记名）。
- rt_* 三处 size 不校验（本报告同族复核节）。
- 位图 first-fit 窄窗次要异常（todo pending，单独排期）。
