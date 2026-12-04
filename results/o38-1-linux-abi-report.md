# O38-1 Linux 程序兼容：ABI 打通（2026-10-23）

## 结论

**真 Linux ABI 静态二进制在 Alex OS 上跑通：QEMU 验收 7/7**（tools/qemu_o38a_test.py，最终二进制复跑确认）。

测试程序 `user/lxhello.c` 用 Linux 工具链目标（`--target=x86_64-unknown-linux-gnu`）编译为
ET_EXEC 静态 ELF（1224 字节），全程只用 Linux 语义：`syscall` 指令、Linux 调用号
（write=1/open=2/close=3/exit=60)、Linux 初始栈（argc/argv/envp/auxv)。
它完成了：write(1) 打印 `HELLO FROM LINUX` → open("LXOUT.TXT", O_WRONLY|O_CREAT|O_TRUNC)
→ write 文件内容 `LINUX COMPAT OK` → close → exit(0)。证据双通道：串口日志
（`[LX] exit code=00000000`、`[LX] run rc=00000000 code=00000000`)＋关机后宿主机
在数据盘镜像里读到 `LINUX COMPAT OK`。

## 实现

- **src/lx.c**：`syscall` 入口。swapgs＋KERNEL_GS_BASE 每-CPU 刮擦区换栈，手工拼出与
  int 0x80 完全同构的 22 字 frame，调 lx_dispatch 后 iretq 返回（GDT 用户代码段在
  数据段之前，与 sysret 相邻规则相反，故不用 sysret)。STAR/LSTAR/SFMASK(清 IF)/
  EFER.SCE 在每 CPU 启动时武装（BSP 于 kernel.c、AP 于 smp.c ap_entry），串口留痕
  `[LX] syscall interface armed`。用户态 GS_BASE 恒 0、原生进程从不执行 swapgs，
  对既有 ABI 零干扰。
- **src/process.c**：proc_t 加 Linux 人格字段；load_elf_src 加 Linux 分支（段范围、
  AT_PHDR 定位、brk 初值）；build_stack_linux 在窗口栈顶页直接构造 Linux 初始栈
  （argv 字符串区、AT_RANDOM 16 字节、auxv: PHDR/PHENT/PHNUM/PAGESZ/HWCAP/CLKTCK/
  ENTRY/UID/EUID/GID/EGID/SECURE/RANDOM/NULL)；lx_dispatch 首批调用：read/write/
  open/openat/close/brk(查询）/uname/exit/exit_group，其余返回 -ENOSYS 并串口点名。
  fd 复用 proc 既有 ep 表（EP_TTY/EP_VFS/EP_KBD)，flags 数值与 Linux O_* 恰好一致段
  (0x643 掩码）直接沿用。shell 新命令 `lxhello`。

## 两记实证（调试过程）

1. **地址窗口冲突**：首版把测试二进制链在经典 0x400000，入口第一条指令取指就 #PF。
  根因：内核低地址恒等映射（slot 0）以监管页存在于每进程页表拷贝中，0x400000 正压
  在其上。阶段一解法：Linux 人格进程与原生进程同居用户窗口 [0x400000000000, +256MiB)，
  测试二进制链于窗口内 0x400000400000(ABI 不变）。**任意现成 0x400000 二进制要进来，
  需内核迁高半区＋进程独立低地址空间，是 O38 后续独立阶段，不在本步范围。**
2. 链接基址一位写串（0x400040000000 实为窗口外 +1GiB）被装载器 -6 如实拒绝——
  校验在干活，调试打印定位后修正。

## 诚实边界（阶段一）

- 仅静态、无 libc 的原始 syscall 程序；musl 静态程序是 O38-2（arch_prctl/FS、
  真 brk 增长、mmap、set_tid_address、robust_list 等）。
- brk 只支持查询，增长直接按 Linux 失败语义返回现值。
- 用户指针校验是窗口范围检查而非逐页 copy_from_user 语义，坏指针健壮性留待 O38-2。
- AT_RANDOM 由入口地址异或生成（弱随机，仅占位）。
- 动态链接、任意 0x400000 预编译二进制、GUI 程序均不在本步。
