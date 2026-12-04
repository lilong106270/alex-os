# o146 — P9 里程碑：容器试点（2026-11-06）

盘点改题记录在 ~/workspace/.scratch-o61/o146-inventory.md：
原拟 IPC namespace，经全树实证盘点改题——**SysV IPC 在
本内核根本不存在**（shmget/semget/msgget 整组 ENOSYS，
POSIX mqueue 与 shm_open 亦无实现），无对象可隔离；
且试点工作负载不依赖它。unshare(NEWIPC) 保持 EINVAL，
SysV IPC 整组转差距清单（P9 服务补全项）。

## 试点本体

用 o144（UTS ns）＋o145（mount ns）的新内核路径拼一次
真实容器启动，全程走客机内真实 syscall，无脚本造假：

- 根文件系统 /ctr（测试盘预置）：/init（独立静态 musl
  二进制）、/etc/ctr-id、/.old。
- 启动器 p174（宿主视图）：fork → 子 unshare
  (NEWUTS|NEWNS) → sethostname("box1") → /ctr 自 bind
  → pivot_root(/ctr, /ctr/.old) → execve("/init")。
- /init 在容器视图内自检；父进程在宿主视图验收。

## 验收（qemu_o146_test.py，探针 p174＋p174init）

容器内 4/4：主机名 == box1；根文件系统身份文件读对；
宿主根的 /p172 打不开（ENOENT，隔离成立）；标记文件
写入成功。
宿主侧 3/3：init 退出码 0；标记内容 "from-box1" 落到
卷上 /ctr/marker；宿主主机名仍为 alexos（容器改名
不污染宿主）。
回归锚：同构建 o145 验收重跑 FAILS: 0。本步无内核
改动（新代码只有测试盘根文件系统与两个探针）。

## 诚实的边界

- 无 PID namespace：容器 init 不是 PID 1（差距清单：
  PID ns 需全域 pid 映射层，代价最高的一件）。
- 无 NET namespace：容器与宿主共享网络（差距清单：
  需第二套协议栈实例）。
- 无 USER namespace 与 cgroup（差距清单：USER 依赖
  o120 凭据执法；cgroup 待资源计数地基）。
- 容器运行时本体（镜像格式/拉取/生命周期管理）不在
  本步范围：本次证明的是内核隔离原语可以拼出一个
  真容器，不是交付了一个 docker。
