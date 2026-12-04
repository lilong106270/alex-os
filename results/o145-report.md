# o145 — P9 第二步：mount namespace（bind 表）（2026-11-06）

盘点＋设计在 ~/workspace/.scratch-o61/o145-inventory.md。

## 约束与裁定

VFS 是单一全局卷，没有第二块设备或第二文件系统可挂。
本约束下唯一能做真的是 **bind mount**：卷内路径绑定到
guest 视图的另一路径，读写落同一后端（真共享、非拷贝、
非假面板）。机制：每 namespace 一张 bind 表，在路径
解析唯一漏斗 resolve_into 里、lx_root 前缀之前做最长
前缀替换。dst 存 guest 坐标、src 存挂载时解出的卷
坐标（无链式套娃，单趟命中）。

## 实现（src/process.c，与 o144 同构的对象池模式）

- `lx_mnt_t { ref, n, dst[16][128], src[16][128] }`，
  池 16，0 号初始表（空）钉住；proc_t 加 lx_mnt；
  fork 共享、clone/clone3 NEWNS 拷贝、unshare(NEWNS)
  脱离拷贝；两处僵尸释放尾同步 put。legacy clone 与
  unshare 的 NEWNS 由 EINVAL 转已实现。
- mount(165)：MS_BIND（+MS_REC，前缀模型天然递归）
  校验源/目标存在且目录性一致，同 dst 叠挂（最新赢
  同长匹配、umount 弹栈）；传播标志
  （private/slave/shared/unbindable）成功 no-op（本
  模型挂载天生私有，与容器运行时的 make-rprivate
  等价）；fstype=proc 成功 no-op（合成 /proc 本就
  服务每个 ns）；tmpfs 等无后端者 EINVAL 不假装。
- umount2(166)：按 dst 弹最新一条；未挂载 EINVAL。
- pivot_root(155)：new_root 须为已存目录、put_old
  须在其下（EINVAL，同 Linux）；生效＝lx_root 切到
  新根卷路径、bind 表清空（旧坐标在新根无意义，容器
  流程在 pivot 后重挂）、cwd 置 "/"。
- /proc/mounts 改按读者 ns 合成：基线两行＋逐条 bind
  行（src dst ext2 rw,bind）。

## 验收

探针 p173（tools/probe173.c，22 项）：宿主基线核心
语义 15 项全过（bind/隔离/pivot 在特权宿主上受容器
环境限制的项不作数）。**客机 22/22 PASS**：bind 读、
反向写穿透（同一后端）、fork 共享、unshare 后 umount
子视图消失而父无损、clone NEWNS 拷贝＋子自有 bind
父不可见、传播/proc/tmpfs/umount 政策面、/proc/mounts
列表、pivot 后新根可读且旧根路径真 ENOENT、父根
不受 pivot 影响。
回归：mousetab 3/3、o87 8/8、o126 ok=30 fail=0、
o129 FAILS: 0、o144 FAILS: 0、p6b6a 18/18——
resolve_into 挂钩未伤任何既有路径。
干净构建 5,245,952 B，sha256
`0e6a3daa74c1148c...`（收官后以盘上 build 为准）。

## 边界（明记）

- 前缀模型固有：bind 目标内的绝对符号链接按视图
  再解析，与 Linux dentry 语义有别；已开 fd 存卷
  路径、不受 umount/pivot 影响（与 Linux 的 fd 钉
  对象一致）。
- mount/pivot 不查 CAP_SYS_ADMIN（o120 权限长尾，
  同 o144 口径）。

## 下一步（o146）

IPC namespace：SysV shm/sem/msg 全局表加 ns 标记与
查找过滤（自包含、低风险），补齐易做的三件套
（UTS/mount/IPC）。其后 o147 容器试点：静态根文件
系统＋unshare 三件套＋bind＋pivot＋exec 的最小容器
启动路径。PID/NET/USER ns 与 cgroup 转差距清单
附评估（PID 需全域 pid 映射层；NET 需第二套协议栈
实例；USER 依赖 o120 凭据执法；均非试点前置）。
