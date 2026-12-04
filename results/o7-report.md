# LongOS 4.19 — O7 轮报告（环境变量随 spawn 继承）

日期：2026-10-21 晚。用户令"继续"（取 O6 收尾菜单第一项）。

## 做了什么

**入口 ABI 扩展**：进程入口原为 rdi=argc、rsi=argv（寄存器式 SysV
风格）。本轮加第三个：**rdx=envp**。老程序不读 rdx，完全兼容。

**内核**（process.c）：
- build_argv 改为 build_stack：初始栈自顶向下依次放 env 字符串、
  arg 字符串、argv 指针数组、envp 指针数组（各以 NULL 结尾），
  rsp 指向最低的 envp 数组。env 输入为一条以 '\n' 分隔的 K=V 文本
  （上限 16 条、每条 127 字节）。
- process_spawn_env() 为新入口，process_spawn 转发 env=NULL，
  内核内部调用方（run/spawn、软件商店）零改动。
- 新 syscall **34 spawn3** = spawn2（路径/参数/rcx 打包 std fd）＋
  r8 传 env 块指针。case 31 与 34 的共同主体抽成
  spawn_with_fds()。教训复现：env 拷贝缓冲最初放在 dispatch 的
  case 里，帧体积顶爆 __chkstk（同 O5），挪进 helper 的独立帧解决。

**ush**（user/sh.c）：
- 启动外部命令改走 spawn3：build_env() 把变量表全部拼成 K=V 块
  （ush 的变量本来就是 shell 全局的——`env` 内置看到的就是同一张
  表，没有单独的 export 标记，本轮沿用这个模型），并经 var_get
  回退补上 PWD（子进程总能看到当前目录）。
- _start 增签名 (argc, argv, envp)：启动先把 envp 逐条导入变量表
  （在 USHRC 执行之前），被别的 shell 拉起时天然继承。
- 管道/重定向/后台的每个 stage 都走同一条 spawn3，env 一致生效。

**演示程序**：user/envtest.c（打印 "envtest: N vars" 与每行
"ENV K=V"）；mkbin 新增写 /ENVTEST.ELF。

## 验收

tools/qemu_o7_test.py **PASS（9/9）**：FOO/BAR 在子进程 envp 中、
PWD=/ 正确、unset FOO 后子进程只剩 BAR、env 与输出重定向组合
（/ENVTEST.ELF > 文件再 cat）正常、退出 ush 后内核 storagetest 过。
全量回归：官方/install/power/O2/O3/O5（15 项）/O6/宿主机 4/4/
探针 23/23 零 False 全绿；O4 在修复其测试脚本的十六进制正则后
连过两轮（见下）。
介质已刷新（EFI 325,120 字节）；diff 103 文件 9,827 行。

## 本轮修掉的两个测试基建真 bug（非内核）

- **十六进制正则大小写**：串口 hex 输出是大写（0x9FF），而
  qemu_o4_test.sh 的心跳解析只认小写 [0-9a-f]，把 0x9FF 截成 9、
  0xB3D 截成 0——O4 的 "S hearts" 间歇失败全是这个（心跳实际
  一直在涨）。O6 的统计解析上轮已中过一次。本轮把 o4 的两处
  正则统一改 [0-9a-fA-F]。
- **O6 的 online 检查零等待**：start_vm 的 READY 匹配先命中
  "[NVMe STORAGE] READY"，随后立刻 grep SMP 汇总行；宿主忙时
  AP 拉起要数秒，检查注定失败。改成 wait_grep 等 90 秒。

## 诚实的边界

- **嵌套 ush 没能端到端验**：ush 本体 19,800 字节，而 vfs 是
  整文件暂存模型、单文件上限 16,384 字节——ush 根本无法作为
  文件被 spawn（mkbin 写 SH.ELF 必然失败，已撤下）。导入半侧
  （ush 读 rdx envp）与传出半侧（envtest 打印同一 ABI）分别
  验证；要真正跑嵌套 shell，先得抬 vfs 文件上限（整文件暂存
  模型要改成分块/流式，是独立一轮的量级）。
- env 上限：16 条变量、每条 K=V ≤127 字节（ush 变量本身上限
  16 个/值 63 字节，在界内）；env 块总长 ≤1024 字节。
- 变量语义：ush 无 export 区分，所有变量都传子进程（与 `env`
  内置的可见集合一致）；`export NAME=value` 仍只是赋值别名。
- 内核内部 spawn（商店装应用、WM 图标启动）不带 env——那些
  程序的 envp 是只含 NULL 的空数组，rdx 指向它，行为定义良好。
