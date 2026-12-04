# o126 — P7 挂账清扫第 3 项：clone3

2026-11-04 收官。clone3（435）从固定 ENOSYS 变为真实现：
glibc 2.34+ 的 pthread_create 与 posix_spawn 本就首选
clone3、此前一直靠回退到 clone(56) 才能跑，现在直达。

## 实现（src/process.c）

- **线程支抽成共用件**：clone(56) 的 CLONE_THREAD 分支
  抽成 lx_clone_thread(flags, stack_top, ptid, ctid, tls)，
  clone 与 clone3 共用，行为逐行不变（o90 的槽位先占、
  掩码继承、SETTLS/SETTID/CLEARTID 语义原样）。
- **case 435 本体**：按内核 copy_clone_args_from_user 的
  口径校验——size＜64 EINVAL、size＞4096 E2BIG、超出
  88 字节结构体的尾部必须全零（非零 E2BIG）；args 字段
  按 clone_args 布局读（flags/pidfd/child_tid/parent_tid/
  exit_signal/stack/stack_size/tls/set_tid/set_tid_size/
  cgroup）。exit_signal 并入 flags 低字节；stack 是**低
  端基址**，子栈顶＝stack＋stack_size（二者必须成对，
  缺一 EINVAL——与 clone 的根本区别）。
- **分发**：带 CLONE_THREAD 走 lx_clone_thread，其余走
  lx_fork_impl（与 clone 同一判据，o90 定版）。
- **顺带补齐 fork 支两件**：CLONE_CLEAR_SIGHAND（子进程
  信号处置复位 SIG_DFL，glibc posix_spawn 必需）与
  CLONE_PARENT（lx_ppid 指向调用者的父进程），clone 与
  clone3 同时受益。
- **v1 边界（明确拒绝，不假装）**：命名空间类标志
  （NEWNS/NEWUTS/NEWIPC/NEWUSER/NEWPID/NEWNET/NEWCGROUP）、
  CLONE_INTO_CGROUP、set_tid——一律 EINVAL；CLONE_PIDFD
  回 EINVAL（pidfd 尚不存在，探针以 info 行记录 rc=-1
  errno=22）。VFORK 仍按既有口径以深拷贝 fork 服务。

## 验收（probe156，/p156，裸 syscall＋汇编子入口）

- 校验面 9 项全过：size 56/8192、exit_signal 65、
  stack 与 stack_size 不成对、96 字节结构体零尾接受／
  非零尾拒绝。
- fork 形态：子进程管道回写＋退出码 42；PARENT_SETTID／
  CHILD_SETTID 双向核对；CLEAR_SIGHAND 复位与无标志继承
  对照；CLONE_PARENT 的 ppid 指向与 ECHILD 语义。
- spawn 形态（glibc posix_spawn 的参数形状：VM|VFORK|
  CLEAR_SIGHAND＋自备 64KB 栈）：子在自己的栈上跑入口
  函数、回写管道、退出 0 可回收——栈顶换算正确性的硬证。
- 线程形态（pthread 的参数形状：THREAD|VM|FS|FILES|
  SIGHAND|SETTLS|双 SETTID|CLEARTID，1MB mmap 栈）：
  子线程 %fs:0 读回 TLS 块自指针、共享计数 10000、
  ctid 清零＋futex 唤醒的 join 协议成立。
- **合计 30/30 PASS**。第一跑 27 ok 后挂死，定案为探针
  自身的 join 竞态（先等 ctid 非零再等清零——快子线程
  先跑完把 ctid 清回 0，主线程永等「非零」）：改为读一
  次现值再按值 futex 等，内核无改动。宿主基线先行跑过
  （沙箱宿主内核在 size 尾检与 CLONE_PARENT 两处行为与
  真内核不符，已按内核源码口径定版，不随宿主）。
- 回归：o87 8/8；**6b（GTK hello）12/12——glibc 的
  pthread_create 现在真实走 clone3 建线程，全程无恙。**
