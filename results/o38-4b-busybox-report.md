# O38-4b — 真 busybox-static（glibc）在 Alex OS 上跑通

日期：2026-10-24。验收：QEMU o38e **7/7**；回归抽查 o38c 11/11、o38d 8/8、o12 5/5。

## 目标物
Ubuntu `busybox-static 1:1.36.1-6ubuntu3.1`（apt-get download 官方包解出），
ELF：ET_EXEC、入口 0x410870、4 个 PT_LOAD 末端 0x60D108（落在 O38-4a 的
低地址带内）、文件 2,124,608 B。宿主机先验：`./busybox echo`、`uname -s`
输出正常后才进客机。

## 交付
- `SELFIMG_CAP` 1MiB → 4MiB（src/selfimg.h；verify_buf / ESP_FAT_SECS 均由
  它推导）；EFI 涨到 3,059,712 B。
- build.py 把 `user/BUSYBOX` 生成内嵌头；shell `lxsetup` 同时写 /BUSYBOX。
- lx_dispatch 按 busybox 实测日志补齐：rseq(334) 校验+清零、prlimit64(302)
  固定表、readlinkat(267)/readlink(89) 仅认 /proc/self/exe（新增 proc 字段
  lx_exe，spawn 时记录）、setuid(105)/setgid(106) 接受。
- 路径装载提速：process_run_linux_path 先整文件缓冲（≤8MiB，16KiB 分块
  vfs_read）再走内存装载——逐页 vfs 读让 2MiB 二进制装载以分钟计，缓冲后
  o38e 全程（3 个 Linux 进程连跑）约 3 分钟。

## 本轮两个真 bug（都是我写错，证据链完整）
1. **prlimit64 第 4 参寄存器错位**：Linux syscall 第 4 参在 r10，我误读
   f->rcx——rcx 在 syscall 入口装的是返回地址（0x464DC4）。结果把 rlimit
   值写进了 busybox 自己的代码页，进程回用户态执行被改写的指令流后空指针
   缺页。定因链：fault rip 恰等于返回地址 + 反汇编该地址正是 prlimit64
   桩（mov $0x12e,%eax; syscall 的下一条）。教训：**新 syscall 的参数一律
   按 rdi/rsi/rdx/r10/r8/r9 对照，rcx 永远是返回地址**；readlinkat 的
   bufsz 同病同修。
2. v1 的 exit 127 是 applet 名大小写：argv[0]="BUSYBOX" 与 busybox 内置
   小写名不匹配，属使用方式问题，归一化为小写调用。

另修测试侧：o38c 因 lxsetup 新增 2MiB 写盘变慢、lxrun 按键排队导致其
ARGC 等待误报——改为等 BUSYBOX 写完再取标记，恢复 11/11；o38e 等待窗口
按实测放宽。o38a–o38e 已并入 regress_o36.sh。

## 验收实况（o38e，同 boot 三连跑）
`lxsetup`（MUSL2+BUSYBOX 落盘）→ `lxrun busybox echo ALEXBB` 输出 ALEXBB、
exit 0 → `lxrun busybox uname` 输出 "Linux"、exit 0 → `lxrun MUSL2.ELF`
MUSL DONE。全程**零未实现调用、零 fault**。

## 诚实边界
- 只验了 echo/uname 两个 applet；ls/cat 等要走 getdents64（尚未实现，
  fs 层已有按索引列目录可接），后续按需补。
- busybox 的 setuid/setgid 是单机单用户语义下的接受返回，不做真实权限切换。
- 动态链接 Linux 程序仍拒（PT_INTERP)；窗口/低址/PIE 三模式不变。
