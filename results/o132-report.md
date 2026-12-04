# o132：rt_* 三处 size 不校验小项 — 收官报告（2026-11-04）

## 结论

补完。o131 同族复核记名的三处宽松点全部收紧：
rt_sigaction(13)、rt_sigprocmask(14)、rt_sigsuspend(130)
现都要求 sigsetsize==8（否则 EINVAL），与真系统一致。
验收：probe167 9 项全过；回归 probe164 0 FAIL、o87 8/8、
6b 12/12。

## 真语义核对（宿主实验）

- rt_sigaction：size=8 通过、16 回 EINVAL。
- rt_sigprocmask：size=8 通过、16 回 EINVAL（o131 已测，
  本步复核一致）。
- rt_sigsuspend：挂起信号存在时 size=16 立即回 EINVAL
  （size 先于阻塞检查），size=8 回 EINTR。
- 两家 libc 包装（strace）：sigaction、sigprocmask 都传 8；
  musl 与 glibc 同为 _NSIG/8 口径。故收紧不误伤任何
  libc 调用方；客机自有探针与 LTP 调用方也都传 8。

## 改动（src/process.c，tools/patch_o132.py）

各 case 最前加 size 检查（先于指针解引用；sigsuspend
的先查 size 再阻塞即内核顺序）：
- 13：`f->r10 != 8 → EINVAL`（第 4 参数）。
- 14：`f->r10 != 8 → EINVAL`（第 4 参数）。
- 130：`f->rsi != 8 → EINVAL`（第 2 参数）。
不动：rt_sigpending(127)、rt_sigtimedwait(128)（已正确）。

## 本步自纠：sigsuspend 的 size 寄存器

首版补丁把 130 的 size 写成了 rdx（第 3 参数），而
sigsuspend 只有两个参数、size 在 rsi。首轮探针的
control 项因此回 EINVAL（rdx 里是调用方残留的垃圾值）、
handler 未跑；badsize 项则是"错因过关"（同样被垃圾值
挡下）。调试打印定罪后改成 rsi，重跑 9 项全过。
教训：双参数调用的 size 在第 2 参数，不可按四参数
调用的惯性写 rdx；探针的"通过"须核对是通过了真检查
还是被无关条件挡下。

## 验收：probe167（tools/probe167.c＋qemu_o132_test.py）

9 项全过：sigaction 坏 size 回 EINVAL／好 size 成功、
sigprocmask 坏 size 回 EINVAL／好 size 成功、
sigsuspend 坏 size 回 EINVAL（挂起信号在场，立即回，
不进等待）／好 size 回 EINTR 且 handler 确实跑过、
邻居 sigpending 坏 size 回 EINVAL／好 size 成功、
sigtimedwait 坏 size 回 EINVAL。p167 已加入造盘探针钩子。

## 残留（不在本步）

- 文件/memfd 背景 fresh PROT_NONE 旧编码（o128 记名）。
- 位图 first-fit 窄窗次要异常（todo pending，单独排期）。
