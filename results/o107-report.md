# o107 — memfd 页帧 backing＋MAP_SHARED 跨进程同帧（P6a 第二步，O102）

日期：2026-11-02。验收：tools/qemu_o107_test.py，**6/6 PASS**（第二跑；
首跑抓到 fork 语义缺口，修复后过）。探针 tools/probe134.c（musl 静态，
宿主基线 P134-OK）。回归：o106 6/6 即时复跑；全量回归链 21 项
（run-chain.sh，检查点目录 .scratch-o61/o107-chain-state）随后跟进。

## 问题

o106 让 memfd 能经 SCM_RIGHTS 传递，但 memfd 本体还是 P1 的 kmalloc
字节缓冲：mmap 无论 SHARED/PRIVATE 一律 copy-in 私有副本，写不回、
更不跨进程——Wayland 的 shm 池（合成器直接读客户端写进共享页的
像素）无从谈起。

## 改动（src/process.c）

1. **存储换底**：lxmfd_t 增加 frames/nframes（PMM 页帧数组）。
   mfd_read_at/mfd_write_at 改为跨帧分段拷贝；mfd_grow 保留旧名、
   实现换成 mfd_ensure（按需配帧、新帧清零）；fallocate/ftruncate
   调用点不动。帧**只属于槽位**，不进任何进程的帧登记表——这是
   后面一切共享语义的地基（munmap/进程退出只释放登记帧，永远抽
   不走别人还在映射的页）。释放走 mfd_free_storage（引用归零，
   ep close 与 lx_mfd_unref 共用）。
2. **MAP_SHARED 新路**：mmap 对 memfd＋MAP_SHARED 不再 copy-in，
   直接把槽位帧用 map_user_prot 装进调用方页表，并登记到新设的
   每进程表 lx_mshm（va/len/slot/off，8 条）。超 size 的页映射一
   张全局零页（Linux 应为 SIGBUS，文档化 v1 近似；Wayland 池总是
   先 ftruncate 定尺寸，不触此路）。MAP_PRIVATE 保持 copy-in
   （数据源改为帧）。
3. **fork 共享继承**（首跑抓到的真缺口）：本内核 fork 是页表深
   拷贝——父写子能见（拷贝继承内容）、子写父不见，共享名存实亡。
   lx_copy_table 增加 VA 追踪，叶子页若命中父进程 lx_mshm 记录
   且 PTE 物理地址与槽位帧核对一致，则**原样共享 PTE**、不拷贝；
   子进程继承 lx_mshm 记录（孙代同理）。物理核对保证陈旧记录
   绝不会把无关私有页误判共享。
4. **munmap 对称**：共享页 munmap 只解映射、绝不释放帧；记录在
   帧循环之后才退役（循环本身要查记录）。exec 时记录随旧镜像
   清零；进程槽回收时 lx_nmshm 复位。

## 验收（probe134，三段）

1. 父 mmap SHARED 写图样＋pwrite 第二页 → fork 子进程经继承映射
   双页验读、经映射回写 → 父在自己映射里验回写。**同帧双向**。
2. Wayland 实景：memfd 经 socketpair SCM_RIGHTS 传给另一进程，
   对方 mmap SHARED 验读并回写，发送方在自家映射里见字。
3. MAP_PRIVATE 隔离：私有映射写不回 memfd（pread 基线不变）。

首跑失败点精确定位在第 1 段子→父方向（子进程退出码 0、父验失败），
即 fork 深拷贝问题，串口留痕 "P134 parent sees child FAIL"。

## 残留

- 槽位仍 8 个、单 memfd 上限 16MB（Wayland 池绰绰有余，按需再扩）。
- lx_mshm 每进程 8 条；超限时 mmap 仍成功但 fork 退回深拷贝语义
  （记录缺失），Wayland 单池场景不触。
- 文件 MAP_SHARED 的 fork 语义仍是 o90 的 flush 模型（已知分歧，
  非本步范围）。

回归链复核（2026-11-02 16:30）：run-chain.sh 21/21 全绿（.scratch-o61/o107-chain-state），o107 正式收官。
