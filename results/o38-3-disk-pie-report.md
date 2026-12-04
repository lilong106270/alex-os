# O38-3 Linux 程序兼容：磁盘装载＋多参 argv/envp＋静态 PIE（2026-10-24）

## 结论

**静态 PIE 格式的 musl 程序从磁盘装载、带参数运行成功：QEMU 验收 o38c 11/11
（首跑通过）**，回归抽查 o38a 7/7、o38b 7/7 无回退。

流程：shell `lxsetup` 把内嵌的静态 PIE 二进制（musl-gcc `-static-pie` 默认格式，
56,440 字节）写入数据盘 `/MUSL2.ELF`；`lxrun MUSL2.ELF hello world` 从盘按路径
装载运行。程序自重定位后打印并验真：`MUSL2 argc=3`、`ARGV1=hello`、`ARGV2=world`、
`ENVPATH=/usr/bin`（getenv)、200 KB mmap malloc、写出 `LMUSL2.TXT`
（盘镜像验真 `MUSL2 FILE pie-malloc-ok argc=3`)、exit 0。全程零未实现调用。

## 本步新增

- **装载器 ET_DYN 支持（Linux 人格）**：静态 PIE 以装载偏移
  bias = USER_BASE+0x400000 映射（段 vaddr 统一加 bias，拷贝偏移量与 bias 无关、
  AT_PHDR/brk/入口自动跟随）。原生人格仍只收 ET_EXEC。
- **build_stack_linux v2**:Linux 初始栈支持多达 10 个 argv token（空格切分，
  argv[0] 为命令行所写路径）＋固定 4 项 envp（PATH/HOME/TERM/USER）；
  布局：字符串区 [TOP-1024, TOP-128)、AT_RANDOM 于 TOP-128、向量区
  [TOP-1536, TOP-1024)，rsp 16 对齐。
- **process_run_linux_path**:elf_src 路径模式＋Linux 人格 spawn+wait 一体。
- **shell 命令**：`lxsetup`（内嵌 PIE 写入数据盘）、`lxrun <path> [args…]`
  （相对路径自动补 / 前缀，串口回执 runpath rc/code)。

## 诚实边界（本步后仍在）

- **经典 0x400000 的 ET_EXEC 预编译二进制（busybox-static 等）仍不能跑**：
  绝对地址写死在程序里，装载器无法搬迁；需要内核高半区＋进程独立低地址
  空间的独立阶段（O38-4 候选，属内核地址布局工程）。
- 动态链接（PT_INTERP）仍明确拒绝；PIE 的自重定位只处理其自带相对重定位，
  共享库不在范围。
- argv 上限 10 个、单个 ≤63 字节；envp 为固定 4 项（尚不可由调用方定制）。
- lxsetup 的载荷目前仍以内嵌形式随内核分发（写盘只是验证路径装载）；
  经安装器/USB/商店投递任意 .ELF 文件是分发渠道问题，不是装载能力问题。
